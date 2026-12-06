#include <CrossDays/CrossDaysGameRuntime.hpp>

#if !defined(KOTONOHA_DISTRIBUTION_BUILD)

#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/debug/DebugOverlay.hpp>
#include <Kotonoha/media/MediaDecoder.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <map>
#include <set>

namespace CrossDays {
namespace {

class TranslationListener final : public Kotonoha::Scene {
public:
  TranslationListener(Kotonoha::Engine &engine, std::function<void()> refresh)
      : Scene(engine), refresh_(std::move(refresh)) {}
  void translationChanged(const std::string &, const std::string &,
                          const std::string &) override {
    refresh_();
  }
private:
  std::function<void()> refresh_;
};

std::map<int, std::string>
ScriptPaths(const Kotonoha::AssetProvider &assets,
            const CrossDaysLocalization &localization) {
  std::map<int, std::string> paths;
  for (const auto &id : assets.list("Script")) {
    const auto key = CrossDaysLocalization::NormalizeScriptKey(id);
    if (key.size() < 4 || key.compare(key.size() - 4, 4, ".ors") != 0)
      continue;
    if (!assets.contains(id, Kotonoha::AssetSource::Original))
      continue;
    const int route = localization.ResolveEffectiveNodeId(id);
    const auto inserted = paths.emplace(route, id);
    if (!inserted.second &&
        CrossDaysLocalization::NormalizeScriptKey(inserted.first->second) != key)
      throw std::runtime_error("Cross Days translation node ID collision");
  }
  return paths;
}

bool ReadScript(const Kotonoha::AssetProvider &assets, const std::string &id,
                OrsScript &script) {
  try {
    const auto bytes = assets.read(id, Kotonoha::AssetSource::Original);
    OrsParseError error;
    if (CrossDaysOrsParser::ParseCp932Bytes(bytes.data(), bytes.size(),
                                          &script, &error))
      return true;
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Cannot parse ORS %s: %s",
                id.c_str(), error.message.c_str());
  } catch (const std::exception &error) {
    SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "Cannot read ORS %s: %s",
                id.c_str(), error.what());
  }
  return false;
}

void AddUnique(std::vector<std::string> &texts, const std::string &text) {
  if (!text.empty() && std::find(texts.begin(), texts.end(), text) == texts.end())
    texts.push_back(text);
}

std::vector<std::string> SourceTexts(const OrsScript &script, int route) {
  std::vector<std::string> texts;
  for (const auto &source : CrossDaysLocalization::ExtractSources(script, route))
    AddUnique(texts, source.canonicalJapanese);
  return texts;
}

void IncludeExistingKeys(const CrossDaysLocalization &localization, int route,
                         std::vector<std::string> &texts) {
  const auto &sections = localization.Dictionary().getSections();
  const auto found = sections.find(route < 0 ? "nodo" : std::to_string(route));
  if (found == sections.end())
    return;
  for (const auto &[key, value] : found->second)
    AddUnique(texts, key);
}

int NumericSection(const std::string &section) {
  int route = -1;
  const auto parsed =
      std::from_chars(section.data(), section.data() + section.size(), route);
  return parsed.ec == std::errc{} &&
                 parsed.ptr == section.data() + section.size() && route >= 0
             ? route
             : -1;
}

// SubtitleScene replaces previous cues: use the most recent started cue,
// including equal-time replacement, and never resurrect an expired old cue.
const BoundDialogueCue *ActiveDialogue(const CrossDaysScenePlayer &player) {
  const BoundDialogueCue *active = nullptr;
  const double position = player.PositionSeconds();
  for (const auto &cue : player.Subtitles().BoundCues()) {
    if (cue.startSeconds <= position &&
        (!active || cue.startSeconds >= active->startSeconds))
      active = &cue;
  }
  return active && position < active->endSeconds ? active : nullptr;
}

const OrsEvent *VoiceDialogue(const OrsEvent &voice, const OrsScript &script) {
  const OrsEvent *best = nullptr;
  double bestOverlap = 0.0;
  double bestDistance = 0.75;
  if (!voice.hasStartTick)
    return nullptr;
  const double start = CrossDaysOrsParser::TickToSeconds(voice.startTick);
  const double end = voice.hasEndTick
                         ? CrossDaysOrsParser::TickToSeconds(voice.endTick)
                         : start;
  for (const auto &line : script.events) {
    if (line.kind != OrsCommandKind::PrintText || !line.hasStartTick ||
        !line.hasEndTick)
      continue;
    const double lineStart = CrossDaysOrsParser::TickToSeconds(line.startTick);
    const double lineEnd = CrossDaysOrsParser::TickToSeconds(line.endTick);
    const double overlap =
        std::max(0.0, std::min(end, lineEnd) - std::max(start, lineStart));
    const double distance = std::abs(lineStart - start);
    if (overlap > bestOverlap ||
        (overlap == bestOverlap && distance <= bestDistance)) {
      best = &line;
      bestOverlap = overlap;
      bestDistance = distance;
    }
  }
  return best;
}

} // namespace

void CrossDaysGameRuntime::InitializeDebugContent() {
  if (!engine_)
    return;
  localization_.BindDebugDictionary(engine_->GetTranslation());
  debugTranslationListener_ = std::make_unique<TranslationListener>(
      *engine_, [this] { RefreshDebugTranslation(); });
  AddGlobalScene(debugTranslationListener_.get());
  RefreshDebugTranslation();
}

void CrossDaysGameRuntime::RefreshDebugTranslation() {
  if (!scenePlayer_)
    return;
  scenePlayer_->SetLocalization(&localization_);
  if (!scenePlayer_->IsLoaded())
    return;
  scenePlayer_->Subtitles().setPosition(scenePlayer_->PositionSeconds());
  const auto &state = scenePlayer_->NarrativeState();
  const auto &choice = state.activeChoice;
  if (choiceOverlay_.active && choice.active &&
      choiceOverlay_.eventOrdinal == choice.eventOrdinal &&
      choiceOverlay_.sceneLoadGeneration == scenePlayer_->SceneLoadGeneration()) {
    for (std::size_t i = 0; i < choiceOverlay_.slots.size() &&
                            i < choice.displayOptions.size(); ++i)
      choiceOverlay_.slots[i].text = choice.displayOptions[i];
  }
}

int CrossDaysGameRuntime::translationRoute() const {
  return scenePlayer_ && scenePlayer_->IsLoaded()
             ? scenePlayer_->NarrativeState().nodeId
             : -1;
}

std::vector<int> CrossDaysGameRuntime::translationRoutes() const {
  std::set<int> routes;
  if (assets_)
    for (const auto &[id, path] : ScriptPaths(*assets_, localization_))
      routes.insert(id);
  for (const auto &[section, entries] : localization_.Dictionary().getSections()) {
    const int route = NumericSection(section);
    if (route >= 0)
      routes.insert(route);
  }
  if (translationRoute() >= 0)
    routes.insert(translationRoute());
  return {routes.begin(), routes.end()};
}

std::vector<std::string> CrossDaysGameRuntime::translationTexts(int route) const {
  std::vector<std::string> texts;
  if (route >= 0 && route == translationRoute()) {
    texts = SourceTexts(scenePlayer_->Script(), route);
  } else if (assets_ && route >= 0) {
    const auto paths = ScriptPaths(*assets_, localization_);
    const auto found = paths.find(route);
    OrsScript script;
    if (found != paths.end() && ReadScript(*assets_, found->second, script))
      texts = SourceTexts(script, route);
  }
  IncludeExistingKeys(localization_, route, texts);
  return texts;
}

Kotonoha::Translation::SourceTexts
CrossDaysGameRuntime::translationSources() const {
  Kotonoha::Translation::SourceTexts sources;
  if (assets_) {
    for (const auto &[route, path] : ScriptPaths(*assets_, localization_)) {
      OrsScript script;
      if (ReadScript(*assets_, path, script)) {
        auto texts = SourceTexts(script, route);
        if (!texts.empty())
          sources.emplace(route, std::move(texts));
      }
    }
  }
  // Preserve previously authored contextual and provisional keys during export.
  for (const auto &[section, entries] : localization_.Dictionary().getSections()) {
    const int route = NumericSection(section);
    if (route >= 0)
      IncludeExistingKeys(localization_, route, sources[route]);
  }
  if (translationRoute() >= 0)
    for (const auto &key : SourceTexts(scenePlayer_->Script(), translationRoute()))
      AddUnique(sources[translationRoute()], key);
  return sources;
}

std::vector<std::string> CrossDaysGameRuntime::activeTranslationKeys() const {
  std::vector<std::string> keys;
  if (!scenePlayer_ || !scenePlayer_->IsLoaded())
    return keys;
  if (const auto *cue = ActiveDialogue(*scenePlayer_)) {
    AddUnique(keys, cue->canonicalJapaneseText);
    AddUnique(keys, CrossDaysLocalization::ContextKey(cue->eventOrdinal,
                                                     LocalizationSlot::Text));
  }
  const auto &choice = scenePlayer_->NarrativeState().activeChoice;
  if (choice.active && !scenePlayer_->HasRecordedChoiceDecision()) {
    for (std::size_t i = 0; i < choice.canonicalJapaneseOptions.size() && i < 2;
         ++i) {
      AddUnique(keys, choice.canonicalJapaneseOptions[i]);
      AddUnique(keys, CrossDaysLocalization::ContextKey(
                          choice.eventOrdinal, i == 0 ? LocalizationSlot::Choice0
                                                      : LocalizationSlot::Choice1));
    }
  }
  return keys;
}

std::string CrossDaysGameRuntime::dialogueText() const {
  if (!scenePlayer_ || !scenePlayer_->IsLoaded())
    return {};
  const auto *cue = ActiveDialogue(*scenePlayer_);
  return cue ? localization_.Resolve(translationRoute(), cue->eventOrdinal,
                                     LocalizationSlot::Text,
                                     cue->canonicalJapaneseText).text
             : std::string{};
}

std::string CrossDaysGameRuntime::dialogueSpeaker() const {
  if (!scenePlayer_ || !scenePlayer_->IsLoaded())
    return {};
  const auto *cue = ActiveDialogue(*scenePlayer_);
  if (!cue)
    return {};
  return cue->canonicalJapaneseSpeaker.empty() ? cue->canonicalSpeakerId
                                               : cue->canonicalJapaneseSpeaker;
}

std::vector<Kotonoha::DebugAudioAsset> CrossDaysGameRuntime::debugSceneAudio() {
  std::vector<Kotonoha::DebugAudioAsset> audio;
  if (!scenePlayer_ || !scenePlayer_->IsLoaded())
    return audio;
  const auto &script = scenePlayer_->Script();
  for (const auto &voice : script.events) {
    if (voice.kind != OrsCommandKind::PlayVoice)
      continue;
    const auto id = scenePlayer_->ResolveMediaAssetId(
        voice.resourcePath, {".OGG", ".ogg", ".WAV", ".wav"});
    if (id.empty())
      continue;
    Kotonoha::DebugAudioAsset asset{id, voice.voiceShortCode, {}};
    if (const auto *line = VoiceDialogue(voice, script)) {
      if (!line->speaker.empty())
        asset.character = line->speaker;
      asset.text = CrossDaysOrsParser::DecodeOrsLineBreaks(line->text);
    }
    const auto found = std::find_if(audio.begin(), audio.end(),
        [&](const auto &item) { return item.id == asset.id; });
    if (found == audio.end())
      audio.push_back(std::move(asset));
    else if (found->text.empty() && !asset.text.empty())
      *found = std::move(asset);
  }
  return audio;
}

std::optional<Kotonoha::AudioClip>
CrossDaysGameRuntime::debugOriginalAudio(const std::string &id) {
  if (!assets_ || !assets_->contains(id, Kotonoha::AssetSource::Original))
    return std::nullopt;
  return Kotonoha::MediaDecoder::decodeAudio(
      assets_->read(id, Kotonoha::AssetSource::Original));
}

void CrossDaysGameRuntime::debugOverlayAssetChanged(const std::string &) {
  if (scenePlayer_)
    scenePlayer_->CancelPendingPrefetches();
  if (engine_)
    engine_->GetDebug().invalidateSelectedNodeAssets();
  // The applet already re-indexes the engine provider before this callback.
  // Never interrupt an active voice or modify the authored timeline.
}

} // namespace CrossDays
#endif

