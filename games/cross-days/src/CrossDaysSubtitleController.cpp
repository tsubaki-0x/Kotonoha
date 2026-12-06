#include <CrossDays/CrossDaysSubtitleController.hpp>

#include <Kotonoha/core/Engine.hpp>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <unordered_map>

namespace CrossDays {
namespace {

std::string FormatAssTimestamp(double seconds) {
  const auto cs = static_cast<long long>(std::llround(std::max(0.0, seconds) * 100.0));
  std::ostringstream out;
  out << (cs / 360000) << ':' << std::setfill('0') << std::setw(2)
      << ((cs / 6000) % 60) << ':' << std::setw(2) << ((cs / 100) % 60) << '.'
      << std::setw(2) << (cs % 100);
  return out.str();
}

std::string EscapeAssLiteral(const std::string &text) {
  std::string out;
  out.reserve(text.size() + 8u);
  for (char ch : text) {
    if (ch == '\r')
      continue;
    if (ch == '\n') {
      out += "\\N";
    } else {
      if (ch == '{' || ch == '}' || ch == '\\')
        out += '\\';
      out += ch;
    }
  }
  return out;
}

} // namespace

CrossDaysSubtitleController::CrossDaysSubtitleController(
    Kotonoha::Engine &engine, int width, int height)
    : Kotonoha::SubtitleScene(engine, width, height), engine_(&engine) {}

void CrossDaysSubtitleController::BindScript(
    const OrsScript &script, int nodeId,
    const CrossDaysSpeakerRegistry &speakers,
    const CrossDaysLocalization *localization, float fontSize) {
  nodeId_ = nodeId;
  localization_ = localization;
  fontSize_ = fontSize;
  boundCues_.clear();
  fades_.clear();

  // Map PlayVoice short codes by exact startTick to assist speaker resolution
  // for voice-only or unattributed lines.
  std::unordered_map<Kotonoha_SceneTick, std::string> voiceCodeByStartTick;
  for (const auto &ev : script.events) {
    if (ev.kind == OrsCommandKind::PlayVoice && ev.hasStartTick &&
        !ev.voiceShortCode.empty()) {
      voiceCodeByStartTick.emplace(ev.startTick, ev.voiceShortCode);
    } else if (ev.kind == OrsCommandKind::BlackFade ||
               ev.kind == OrsCommandKind::WhiteFade) {
      if (ev.hasStartTick && ev.hasEndTick && ev.endTick > ev.startTick) {
        FadeInterval fi;
        fi.kind = (ev.kind == OrsCommandKind::BlackFade)
                      ? FadeInterval::Kind::Black
                      : FadeInterval::Kind::White;
        fi.direction = (ev.modeTag == "IN") ? FadeInterval::Direction::In
                                            : FadeInterval::Direction::Out;
        fi.startSeconds = CrossDaysOrsParser::TickToSeconds(ev.startTick);
        fi.endSeconds = CrossDaysOrsParser::TickToSeconds(ev.endTick);
        fades_.push_back(fi);
      }
    }
  }

  for (const auto &ev : script.events) {
    if (ev.kind != OrsCommandKind::PrintText)
      continue;
    if (!ev.hasStartTick || !ev.hasEndTick || ev.endTick <= ev.startTick)
      continue;

    std::string voiceCode;
    if (const auto vit = voiceCodeByStartTick.find(ev.startTick);
        vit != voiceCodeByStartTick.end()) {
      voiceCode = vit->second;
    }

    const SpeakerResolution resolved = speakers.Resolve(ev.speaker, voiceCode);
    BoundDialogueCue cue;
    cue.eventOrdinal = ev.ordinal;
    cue.startSeconds = CrossDaysOrsParser::TickToSeconds(ev.startTick);
    cue.endSeconds = CrossDaysOrsParser::TickToSeconds(ev.endTick);
    cue.canonicalSpeakerId = resolved.profile.canonicalId;
    cue.canonicalAssStyle = resolved.profile.assStyleName;
    cue.canonicalJapaneseSpeaker = ev.speaker;
    cue.canonicalJapaneseText =
        CrossDaysOrsParser::DecodeOrsLineBreaks(ev.text);
    boundCues_.push_back(std::move(cue));
  }

  RefreshLocalizedCues();
  setPosition(0.0);
}

void CrossDaysSubtitleController::SetLocalization(
    const CrossDaysLocalization *localization) {
  localization_ = localization;
  if (!boundCues_.empty())
    RefreshLocalizedCues();
}

std::vector<Kotonoha::SubtitleCue>
CrossDaysSubtitleController::BuildLocalizedCues(
    const std::vector<BoundDialogueCue> &boundCues, int nodeId,
    const CrossDaysLocalization *localization) {
  std::vector<Kotonoha::SubtitleCue> cues;
  cues.reserve(boundCues.size());
  for (const auto &src : boundCues) {
    std::string displayText = src.canonicalJapaneseText;
    if (localization != nullptr && localization->HasNarrativeTranslation()) {
      const auto res = localization->Resolve(
          nodeId, src.eventOrdinal, LocalizationSlot::Text,
          src.canonicalJapaneseText);
      displayText = res.text;
    }
    // assText = false guarantees SubtitleScene escapes '{', '}', '\' and turns
    // '\n' into "\N" cleanly without permitting ASS tag injection.
    // speaker is locked to canonicalAssStyle, completely independent of
    // translated display names.
    cues.push_back({src.startSeconds, src.endSeconds, std::move(displayText),
                    src.canonicalAssStyle, false});
  }
  return cues;
}

void CrossDaysSubtitleController::SetChoiceAvoidanceMarginV(int marginV) {
  const int clamped = std::clamp(marginV, 0, 320);
  if (choiceAvoidanceMarginV_ == clamped)
    return;
  choiceAvoidanceMarginV_ = clamped;
  if (!boundCues_.empty())
    RefreshLocalizedCues();
}

void CrossDaysSubtitleController::RefreshLocalizedCues() {
  activeCues_ = BuildLocalizedCues(boundCues_, nodeId_, localization_);
  if (activeCues_.empty()) {
    clear();
    return;
  }
  setCues(activeCues_, fontSize_);
  if (choiceAvoidanceMarginV_ > 0) {
    // Rebuild the in-memory ASS track using the exact styles.ass header while
    // overriding ONLY the Dialogue MarginV field so libass wraps cleanly inside
    // MarginL/MarginR and keeps glyphs/outline/shadow well above y=680 choices.
    auto timedCues = activeCues_;
    std::stable_sort(
        timedCues.begin(), timedCues.end(),
        [](const auto &a, const auto &b) { return a.start < b.start; });
    for (std::size_t i = 1u; i < timedCues.size(); ++i) {
      timedCues[i - 1u].end =
          std::min(timedCues[i - 1u].end, timedCues[i].start);
    }
    const auto sz = logicalSize();
    std::ostringstream ass;
    const auto styleOpt =
        engine_ ? engine_->GetSubtitleStyle() : std::optional<Kotonoha::AssStyle>{};
    if (styleOpt) {
      ass << styleOpt->header;
    } else {
      ass << "[Script Info]\nScriptType: v4.00+\nPlayResX: " << sz.x
          << "\nPlayResY: " << sz.y << "\nWrapStyle: 0\n"
          << "[V4+ Styles]\n"
          << "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, "
             "OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, "
             "ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, "
             "Alignment, MarginL, MarginR, MarginV, Encoding\n"
          << "Style: Default,Noto Sans JP," << fontSize_
          << ",&H00FFF5F8,&H00FFFFFF,&H00201A2E,"
             "&H96000000,0,0,0,0,100,100,0,0,1,2.6,1.2,2,60,60,42,1\n";
    }
    ass << "[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, "
           "MarginV, Effect, Text\n";
    for (const auto &cue : timedCues) {
      if (cue.end <= cue.start)
        continue;
      std::string styleName = "Default";
      if (styleOpt) {
        const auto &names = styleOpt->names;
        if (std::find(names.begin(), names.end(), cue.speaker) != names.end())
          styleName = cue.speaker;
        else if (!names.empty() &&
                 std::find(names.begin(), names.end(), styleName) == names.end())
          styleName = names.front();
      }
      ass << "Dialogue: 0," << FormatAssTimestamp(cue.start) << ','
          << FormatAssTimestamp(cue.end) << ',' << styleName << ",,0,0,"
          << choiceAvoidanceMarginV_ << ",," << EscapeAssLiteral(cue.text)
          << '\n';
    }
    loadAss(ass.str());
  }
}

void CrossDaysSubtitleController::ClearScript() {
  nodeId_ = -1;
  choiceAvoidanceMarginV_ = 0;
  boundCues_.clear();
  fades_.clear();
  activeCues_.clear();
  clear();
}

void CrossDaysSubtitleController::translationChanged(
    const std::string &original, const std::string &previous,
    const std::string &translated) {
  if (boundCues_.empty())
    return;
  if (localization_ != nullptr) {
    // Re-resolve all dialogue lines from canonical sources via active
    // CrossDaysLocalization, preserving canonical ASS speaker styles.
    RefreshLocalizedCues();
    return;
  }
  // Live edit fallback when no CrossDaysLocalization is bound: update matching
  // dialogue text ONLY — NEVER overwrite cue.speaker (canonical ASS style).
  bool changed = false;
  for (auto &cue : activeCues_) {
    if (cue.text == original || cue.text == previous) {
      cue.text = translated;
      changed = true;
    }
  }
  if (changed)
    setCues(activeCues_, fontSize_);
}

float CrossDaysSubtitleController::EvaluateFadeOverlay(
    double seconds, FadeInterval::Kind *outKind) const {
  for (const auto &f : fades_) {
    if (seconds >= f.startSeconds && seconds < f.endSeconds &&
        f.endSeconds > f.startSeconds) {
      if (outKind != nullptr)
        *outKind = f.kind;
      const double t =
          std::clamp((seconds - f.startSeconds) / (f.endSeconds - f.startSeconds),
                     0.0, 1.0);
      // Direction::In fades from opaque to transparent; Out fades to opaque.
      return static_cast<float>(
          f.direction == FadeInterval::Direction::In ? (1.0 - t) : t);
    }
  }
  return 0.0f;
}

void CrossDaysSubtitleController::RenderWithFadeOverlay(
    Kotonoha::RendererRef renderer, float scale, bool drawSubtitlesAboveFade) {
  FadeInterval::Kind kind = FadeInterval::Kind::Black;
  const float alpha = EvaluateFadeOverlay(getPosition(), &kind);

  const auto drawFade = [&]() {
    if (alpha <= 0.0f)
      return;
    const auto sz = logicalSize();
    const SDL_FRect rect{0.0f, 0.0f, static_cast<float>(sz.x),
                         static_cast<float>(sz.y)};
    const Uint8 c = (kind == FadeInterval::Kind::White) ? 255u : 0u;
    const Uint8 a =
        static_cast<Uint8>(std::clamp(std::lround(alpha * 255.0f), 0l, 255l));
    SDL_SetRenderDrawBlendMode(&renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(&renderer, c, c, c, a);
    SDL_RenderFillRect(&renderer, &rect);
  };

  if (drawSubtitlesAboveFade) {
    drawFade();
    render(renderer, scale);
  } else {
    render(renderer, scale);
    drawFade();
  }
}

} // namespace CrossDays
