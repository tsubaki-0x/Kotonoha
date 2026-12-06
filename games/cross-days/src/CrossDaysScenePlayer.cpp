#include <CrossDays/CrossDaysScenePlayer.hpp>

#include <Kotonoha/core/Log.hpp>

#include <algorithm>
#include <cmath>
#include <exception>
#include <utility>

namespace CrossDays {
namespace {

constexpr std::size_t kMaxCachedPreparedInputs = 4u;
constexpr double kPrefetchLookaheadSeconds = 2.0;

bool IsMaleVoiceShortCode(std::string_view code) noexcept {
  // Known male speaker short codes in Cross Days (used for _GetMenVoice_0).
  return code == "yuu" || code == "mak" || code == "tai" || code == "tit" ||
         code == "mat" || code == "tou" || code == "ism" || code == "ita" ||
         code == "2da" || code == "jcp" || code == "ota" || code == "otb" ||
         code == "ypa" || code == "daa" || code == "dab" || code == "dac" ||
         code == "pri" || code == "tan";
}

std::string NormalizeSlashes(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char ch : s)
    out.push_back(ch == '\\' ? '/' : ch);
  while (!out.empty() && out.front() == '/')
    out.erase(out.begin());
  return out;
}

bool EqualsNoCase(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0u; i < a.size(); ++i) {
    char ca = a[i];
    char cb = b[i];
    if (ca >= 'A' && ca <= 'Z')
      ca = static_cast<char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z')
      cb = static_cast<char>(cb - 'A' + 'a');
    if (ca != cb)
      return false;
  }
  return true;
}

bool EndsWithNoCase(std::string_view text, std::string_view suffix) noexcept {
  if (text.size() < suffix.size())
    return false;
  return EqualsNoCase(text.substr(text.size() - suffix.size()), suffix);
}

// CrossDays.exe FUN_0041f540 creates one timed sprite per fade.
// FUN_0041cb80 interpolates integer 8-bit alpha at the 24 Hz story tick;
// vtable 0x46d608+0x2c -> FUN_004275b0 retires it at tick >= end.
// Unlike a generic held transition, an OUT cannot mask later scene content.
bool FadeColorAtTick(const OrsEvent &ev, Kotonoha_SceneTick tick,
                     SDL_Color &color) noexcept {
  if ((ev.kind != OrsCommandKind::BlackFade &&
       ev.kind != OrsCommandKind::WhiteFade) ||
      !ev.hasStartTick || !ev.hasEndTick || ev.endTick <= ev.startTick ||
      tick < ev.startTick || tick >= ev.endTick)
    return false;
  const auto ramp = static_cast<Uint8>(
      (static_cast<std::uint64_t>(tick - ev.startTick) * 255u) /
      (ev.endTick - ev.startTick));
  const Uint8 c = ev.kind == OrsCommandKind::WhiteFade ? 255u : 0u;
  color = {c, c, c, static_cast<Uint8>(ev.modeTag == "IN" ? 255u - ramp : ramp)};
  return color.a != 0;
}

Kotonoha_SceneTick StoryTickAtPosition(double seconds) noexcept {
  return static_cast<Kotonoha_SceneTick>(
      std::llround(std::floor(seconds * 24.0 + 1e-9)));
}

bool IsVisualTrigger(OrsCommandKind kind) noexcept {
  return kind == OrsCommandKind::CreateBG ||
         kind == OrsCommandKind::PlayMovie ||
         kind == OrsCommandKind::BlackFade ||
         kind == OrsCommandKind::WhiteFade;
}

// CreateBG: vtable 0x46d570+0x2c -> FUN_00423a90.
// PlayMovie: vtable 0x46d6a0+0x2c -> FUN_00426ae0.
// Both retire the individual object at currentTick >= endTick.
bool TimedVisualActiveAtTick(const OrsEvent &ev,
                             Kotonoha_SceneTick tick) noexcept {
  return (ev.kind == OrsCommandKind::CreateBG ||
          ev.kind == OrsCommandKind::PlayMovie) &&
         ev.hasStartTick && ev.hasEndTick &&
         ev.startTick <= tick && tick < ev.endTick;
}

} // namespace

CrossDaysScenePlayer::CrossDaysScenePlayer(
    Kotonoha::Engine &engine, std::shared_ptr<Kotonoha::AssetProvider> assets,
    const CrossDaysSpeakerRegistry &speakers,
    const CrossDaysLocalization *localization,
    CrossDaysPersistenceBoundary *persistence)
    : engine_(engine), assets_(std::move(assets)), speakers_(speakers),
      localization_(localization), persistence_(persistence),
      subtitles_(engine, 1280, 720) {}

CrossDaysScenePlayer::~CrossDaysScenePlayer() {
  CancelPendingPrefetches();
  StopStandaloneVoice();
  Stop(false);
}

void CrossDaysScenePlayer::CancelPendingPrefetches() {
  std::shared_ptr<std::atomic_bool> oldFlag;
  {
    std::lock_guard<std::mutex> lock(prefetch_.mutex);
    oldFlag = prefetch_.cancelFlag;
    if (oldFlag) {
      oldFlag->store(true, std::memory_order_relaxed);
      ++prefetch_.canceledCount;
    }
  }
  if (prefetch_.worker.joinable()) {
    prefetch_.worker.join();
  }
  {
    std::lock_guard<std::mutex> lock(prefetch_.mutex);
    prefetch_.cancelFlag.reset();
    prefetch_.preparedMedia.clear();
    prefetch_.prefetchedScriptPath.clear();
    prefetch_.prefetchedScript = {};
    prefetch_.hasPrefetchedScript = false;
  }
  lastScheduledPrefetchKey_.clear();
}

void CrossDaysScenePlayer::StartAsyncMediaPrefetch(
    std::vector<std::pair<std::string, bool>> items,
    std::string optionalNextScript) {
  if (!assets_)
    return;
  if (items.empty() && optionalNextScript.empty())
    return;

  // Cancel any prior worker cleanly before spawning a single bounded worker.
  if (prefetch_.worker.joinable()) {
    {
      std::lock_guard<std::mutex> lock(prefetch_.mutex);
      if (prefetch_.cancelFlag) {
        prefetch_.cancelFlag->store(true, std::memory_order_relaxed);
        ++prefetch_.canceledCount;
      }
    }
    prefetch_.worker.join();
  }

  auto cancelFlag = std::make_shared<std::atomic_bool>(false);
  {
    std::lock_guard<std::mutex> lock(prefetch_.mutex);
    prefetch_.cancelFlag = cancelFlag;
  }

  auto assets = assets_;
  prefetch_.worker = std::thread(
      [this, assets = std::move(assets), cancelFlag = std::move(cancelFlag),
       items = std::move(items),
       nextScript = std::move(optionalNextScript)]() mutable {
        // 1. Optional next ORS script read & parse (CPU/I/O only).
        if (!nextScript.empty() && !cancelFlag->load(std::memory_order_relaxed)) {
          try {
            if (assets->contains(nextScript)) {
              const auto raw = assets->read(nextScript);
              OrsScript parsed;
              OrsParseError perr;
              if (!cancelFlag->load(std::memory_order_relaxed) &&
                  CrossDaysOrsParser::ParseCp932Bytes(raw.data(), raw.size(),
                                                      &parsed, &perr)) {
                // Also pre-warm opening movie of next scene if present.
                for (const auto &ev : parsed.events) {
                  if (ev.kind == OrsCommandKind::PlayMovie && ev.hasStartTick &&
                      CrossDaysOrsParser::TickToSeconds(ev.startTick) <= 1.0) {
                    const std::string mv = ResolveMediaAssetId(
                        ev.resourcePath, {".WMV", ".wmv", ".MP4", ".mp4"});
                    if (!mv.empty()) {
                      items.emplace_back(mv, false);
                    }
                    break;
                  }
                }
                std::lock_guard<std::mutex> lock(prefetch_.mutex);
                if (!cancelFlag->load(std::memory_order_relaxed)) {
                  prefetch_.prefetchedScriptPath = nextScript;
                  prefetch_.prefetchedScript = std::move(parsed);
                  prefetch_.hasPrefetchedScript = true;
                }
              }
            }
          } catch (const std::exception &) {
            // Prefetch failures are strictly non-fatal; main load reports errors.
          }
        }

        // 2. Bounded CPU/I/O-only MediaPlayer::prepareInput() items.
        for (const auto &[assetId, audioOnly] : items) {
          if (cancelFlag->load(std::memory_order_relaxed))
            break;
          {
            std::lock_guard<std::mutex> lock(prefetch_.mutex);
            if (prefetch_.preparedMedia.count(assetId) > 0u ||
                prefetch_.preparedMedia.size() >= kMaxCachedPreparedInputs) {
              continue;
            }
          }
          try {
            auto prepared = Kotonoha::MediaPlayer::prepareInput(
                *assets, assetId, audioOnly, cancelFlag);
            if (!prepared || cancelFlag->load(std::memory_order_relaxed))
              continue;
            std::lock_guard<std::mutex> lock(prefetch_.mutex);
            if (!cancelFlag->load(std::memory_order_relaxed) &&
                prefetch_.preparedMedia.size() < kMaxCachedPreparedInputs) {
              prefetch_.preparedMedia[assetId] = std::move(prepared);
            }
          } catch (const std::exception &) {
            // Non-fatal prefetch miss; main thread falls back to open().
          }
        }
      });
}

void CrossDaysScenePlayer::PrefetchNextSceneAsync(
    std::string_view scriptLogicalPath) {
  if (!assets_ || scriptLogicalPath.empty())
    return;
  const std::string resolved =
      ResolveMediaAssetId(scriptLogicalPath, {".ORS", ".ors"});
  if (resolved.empty())
    return;
  {
    std::lock_guard<std::mutex> lock(prefetch_.mutex);
    if (prefetch_.hasPrefetchedScript &&
        EqualsNoCase(prefetch_.prefetchedScriptPath, resolved)) {
      return;
    }
  }
  StartAsyncMediaPrefetch({}, resolved);
}

std::unique_ptr<Kotonoha::MediaPlayer::PreparedInput>
CrossDaysScenePlayer::TakePreparedMedia(const std::string &assetId) {
  std::lock_guard<std::mutex> lock(prefetch_.mutex);
  const auto it = prefetch_.preparedMedia.find(assetId);
  if (it == prefetch_.preparedMedia.end())
    return nullptr;
  auto out = std::move(it->second);
  prefetch_.preparedMedia.erase(it);
  ++prefetchedMediaHits_;
  return out;
}

void CrossDaysScenePlayer::ScheduleUpcomingMediaPrefetch() {
  if (!assets_ || !loaded_ || IsPaused())
    return;
  std::vector<std::pair<std::string, bool>> toPrepare;
  std::string key;

  // 1. Pre-warm BGM _LOOP track while _INT is playing.
  if (bgm_.playingIntro && !bgm_.loopAssetId.empty()) {
    std::lock_guard<std::mutex> lock(prefetch_.mutex);
    if (prefetch_.preparedMedia.count(bgm_.loopAssetId) == 0u) {
      toPrepare.emplace_back(bgm_.loopAssetId, true);
      key += "bgm:" + bgm_.loopAssetId + ";";
    }
  }

  // 2. Pre-warm upcoming PlayMovie within kPrefetchLookaheadSeconds.
  for (std::size_t i = 0u; i < script_.events.size(); ++i) {
    if (eventTriggered_[i])
      continue;
    const auto &ev = script_.events[i];
    if (ev.kind != OrsCommandKind::PlayMovie || !ev.hasStartTick)
      continue;
    const double startSec = CrossDaysOrsParser::TickToSeconds(ev.startTick);
    if (startSec > positionSeconds_ &&
        startSec <= positionSeconds_ + kPrefetchLookaheadSeconds) {
      const std::string mv =
          ResolveMediaAssetId(ev.resourcePath, {".WMV", ".wmv", ".MP4", ".mp4"});
      if (!mv.empty()) {
        std::lock_guard<std::mutex> lock(prefetch_.mutex);
        if (prefetch_.preparedMedia.count(mv) == 0u) {
          toPrepare.emplace_back(mv, false);
          key += "mv:" + mv + ";";
        }
      }
      break;
    }
  }

  if (!toPrepare.empty() && key != lastScheduledPrefetchKey_) {
    lastScheduledPrefetchKey_ = key;
    StartAsyncMediaPrefetch(std::move(toPrepare), {});
  }
}

std::string CrossDaysScenePlayer::ResolveMediaAssetId(
    std::string_view rawPath,
    const std::vector<std::string> &extensions) const {
  if (!assets_ || rawPath.empty())
    return {};
  const std::string base = NormalizeSlashes(rawPath);
  if (assets_->contains(base))
    return base;
  for (const auto &ext : extensions) {
    if (!EndsWithNoCase(base, ext)) {
      const std::string candidate = base + ext;
      if (assets_->contains(candidate))
        return candidate;
    }
  }
  // BGM assets live under "BGM/" logical root when referenced without "BGM/"
  // prefix (e.g. "CD_BGM/CDBGM01" -> "BGM/CD_BGM/CDBGM01_INT.OGG").
  if (base.rfind("BGM/", 0u) != 0u && base.rfind("bgm/", 0u) != 0u) {
    const std::string withBgm = "BGM/" + base;
    if (assets_->contains(withBgm))
      return withBgm;
    for (const auto &ext : extensions) {
      const std::string candidate = withBgm + ext;
      if (assets_->contains(candidate))
        return candidate;
    }
  }
  return {};
}

bool CrossDaysScenePlayer::LoadSceneFromProvider(
    std::string_view scriptLogicalPath, std::string *errorOut,
    bool preserveBgm) {
  if (errorOut != nullptr)
    errorOut->clear();
  if (!assets_) {
    if (errorOut != nullptr)
      *errorOut = "AssetProvider is null";
    return false;
  }
  const std::string resolved =
      ResolveMediaAssetId(scriptLogicalPath, {".ORS", ".ors"});
  if (resolved.empty()) {
    if (errorOut != nullptr)
      *errorOut = "ORS scene not found in provider: " +
                  std::string(scriptLogicalPath);
    return false;
  }

  // Consume prefetched script if already parsed on background worker!
  OrsScript parsed;
  bool usedPrefetch = false;
  {
    std::lock_guard<std::mutex> lock(prefetch_.mutex);
    if (prefetch_.hasPrefetchedScript &&
        EqualsNoCase(prefetch_.prefetchedScriptPath, resolved)) {
      parsed = std::move(prefetch_.prefetchedScript);
      prefetch_.hasPrefetchedScript = false;
      prefetch_.prefetchedScriptPath.clear();
      usedPrefetch = true;
    }
  }

  if (!usedPrefetch) {
    std::vector<Uint8> raw;
    try {
      raw = assets_->read(resolved);
    } catch (const std::exception &ex) {
      if (errorOut != nullptr)
        *errorOut = std::string("Failed to read ORS scene: ") + ex.what();
      return false;
    }

    OrsParseError parseErr;
    if (!CrossDaysOrsParser::ParseCp932Bytes(raw.data(), raw.size(), &parsed,
                                             &parseErr)) {
      if (errorOut != nullptr)
        *errorOut = "ORS parse error at line " +
                    std::to_string(parseErr.lineNumber) + ": " +
                    parseErr.message;
      return false;
    }
  }

  return LoadParsedScript(resolved, std::move(parsed), errorOut, preserveBgm);
}

bool CrossDaysScenePlayer::PrepareSceneFromProvider(
    std::string_view scriptLogicalPath, PreparedScene *prepared,
    std::string *errorOut) const {
  if (errorOut != nullptr)
    errorOut->clear();
  if (prepared == nullptr) {
    if (errorOut != nullptr)
      *errorOut = "PreparedScene output is null";
    return false;
  }
  if (!assets_) {
    if (errorOut != nullptr)
      *errorOut = "AssetProvider is null";
    return false;
  }
  const std::string resolved =
      ResolveMediaAssetId(scriptLogicalPath, {".ORS", ".ors"});
  if (resolved.empty()) {
    if (errorOut != nullptr)
      *errorOut = "ORS scene not found in provider: " +
                  std::string(scriptLogicalPath);
    return false;
  }

  std::vector<Uint8> raw;
  try {
    raw = assets_->read(resolved);
  } catch (const std::exception &ex) {
    if (errorOut != nullptr)
      *errorOut = std::string("Failed to read ORS scene: ") + ex.what();
    return false;
  }

  OrsScript parsed;
  OrsParseError parseErr;
  if (!CrossDaysOrsParser::ParseCp932Bytes(raw.data(), raw.size(), &parsed,
                                           &parseErr)) {
    if (errorOut != nullptr)
      *errorOut = "ORS parse error at line " +
                  std::to_string(parseErr.lineNumber) + ": " +
                  parseErr.message;
    return false;
  }

  prepared->resolvedPath = resolved;
  prepared->script = std::move(parsed);
  return true;
}

bool CrossDaysScenePlayer::CommitPreparedScene(PreparedScene prepared,
                                                std::string *errorOut,
                                                bool preserveBgm) {
  if (prepared.resolvedPath.empty()) {
    if (errorOut != nullptr)
      *errorOut = "Prepared ORS scene has no resolved asset path";
    return false;
  }
  return LoadParsedScript(std::move(prepared.resolvedPath),
                          std::move(prepared.script), errorOut, preserveBgm);
}

bool CrossDaysScenePlayer::LoadParsedScript(std::string scriptLogicalPath,
                                            OrsScript script,
                                            std::string *errorOut,
                                            bool preserveBgm) {
  if (errorOut != nullptr)
    errorOut->clear();

  // Keep already-prepared media for this newly loaded scene if any, but cancel
  // any obsolete background worker cleanly.
  if (prefetch_.worker.joinable()) {
    {
      std::lock_guard<std::mutex> lock(prefetch_.mutex);
      if (prefetch_.cancelFlag) {
        prefetch_.cancelFlag->store(true, std::memory_order_relaxed);
      }
    }
    prefetch_.worker.join();
  }
  lastScheduledPrefetchKey_.clear();

  // A6-R6-P0.3: On forward [Next] transitions (preserveBgm == true), capture
  // the outgoing scene's last visual layer (BG and/or paused final video frame)
  // before Stop() so direct-cut [Next] boundaries NEVER flash black while the
  // incoming scene decodes its first frame (matching CrossDays.exe +0x138/+0x148).
  VisualSlots savedHandoff;
  if (preserveBgm) {
    auto &source = HasDrawableVisual(visualSlots_) ? visualSlots_
                                                   : nextBoundaryVisuals_;
    for (auto it = source.begin(); it != source.end();) {
      if (!it->second.Drawable()) {
        ++it;
        continue;
      }
      if (it->second.movie)
        it->second.movie->setPaused(true);
      savedHandoff.insert(source.extract(it++));
    }
  }

  Stop(preserveBgm);
  ResetAudioCorrectionEpoch();

  if (preserveBgm) {
    handoffVisuals_ = std::move(savedHandoff);
  }

  // When BGM persists across a forward [Next] transition, clear the previous
  // scene's end-tick boundary until the new scene's [PlayBgm] updates it
  // (matches CrossDays.exe FUN_00418330 + FUN_00423000).
  if (preserveBgm && bgm_.player && bgm_.player->isOpen()) {
    bgm_.hasEndLimit = false;
    bgm_.endSeconds = 0.0;
  }

  script_ = std::move(script);
  // 0x41f669/0x41f82b increment shared BGS%d counter before creation,
  // initial parent+0x3b4=0 (0x422433). Use authored order also for seeks
  // and catch-up skipping expired constructors: deterministic port policy,
  // not a claim about original partial-reconstruction counter values.
  visualKeysByEvent_.assign(script_.events.size(), {});
  std::size_t visualSerial = 0;
  for (std::size_t i = 0; i < script_.events.size(); ++i) {
    const auto kind = script_.events[i].kind;
    if (kind == OrsCommandKind::CreateBG || kind == OrsCommandKind::PlayMovie)
      visualKeysByEvent_[i] = "BGS" + std::to_string(++visualSerial);
  }
  ++sceneLoadGeneration_;
  state_.Reset();
  state_.scriptLogicalPath = std::move(scriptLogicalPath);
  state_.nodeId =
      localization_
          ? localization_->ResolveEffectiveNodeId(state_.scriptLogicalPath)
          : CrossDaysLocalization::DeriveDeterministicNodeId(
                state_.scriptLogicalPath);
  transition_ = {};
  executedCounts_.clear();
  unimplementedCounts_.clear();
  eventTriggered_.assign(script_.events.size(), false);
  positionSeconds_ = 0.0;
  maxSubtitleDriftSeconds_ = 0.0;
  pauseHoldMask_ = 0u;
  somActive_ = false;
  somSuspendedByPause_ = false;
  somIntensity_ = 0;
  somPwm_ = 0u;
  somEndSeconds_ = 0.0;
  endRollActive_ = false;
  skipBlockedByEndRoll_ = false;
  endRollEndSeconds_ = 0.0;
  choiceTimedOut_ = false;
  choiceDecided_ = false;
  recordedChoiceIndex_ = -1;
  peakConcurrentVoices_ = 0u;
  peakConcurrentSeChannels_ = 0u;

  // Determine exact scene duration from ORS ticks. Narrative fades are
  // evaluated directly from their authored half-open tick intervals.
  Kotonoha_SceneTick maxTick = 0u;
  for (const auto &ev : script_.events) {
    if (ev.hasStartTick)
      maxTick = std::max(maxTick, ev.startTick);
    if (ev.hasEndTick)
      maxTick = std::max(maxTick, ev.endTick);

    if (ev.kind == OrsCommandKind::SkipFRAME && ev.hasStartTick) {
      state_.skipFrameTick = ev.startTick;
      state_.hasSkipFrame = true;
    }
  }
  state_.sceneEndTick = maxTick;
  durationSeconds_ = CrossDaysOrsParser::TickToSeconds(maxTick);

  // Bind subtitles cleanly via CrossDaysSubtitleController (SubtitleScene +
  // libass + styles.ass, zero FONTDATA.DAT dependency).
  subtitles_.BindScript(script_, state_.nodeId, speakers_, localization_, 46.0f);
  subtitles_.setPosition(0.0);

  loaded_ = true;
  if (persistence_ != nullptr)
    persistence_->OnSceneStarted(state_.scriptLogicalPath);
  return true;
}

void CrossDaysScenePlayer::ResetAudioCorrectionEpoch() {
  retiredAudioCorrections_ = 0;
  if (bgm_.player)
    (void)bgm_.player->takeRetiredAudioCorrections();
  bgm_.correctionBaseline =
      bgm_.player ? bgm_.player->audioCorrections() : 0;
}

void CrossDaysScenePlayer::DrainCountedAudioPlayer(
    Kotonoha::MediaPlayer &player, int *baseline) {
  // The generic player joins its producer BEFORE publishing the final
  // retired count. A drain consumes it once, even if update() auto-closed
  // and a subsequent explicit stop/reopen also reaches this helper.
  const int retired = player.takeRetiredAudioCorrections();
  if (retired != 0 || !player.isOpen()) {
    retiredAudioCorrections_ += std::max(0, retired - (baseline ? *baseline : 0));
    // A preserved BGM baseline belongs only to the session just retired.
    if (baseline)
      *baseline = 0;
  }
}

void CrossDaysScenePlayer::StopCountedAudioPlayer(
    Kotonoha::MediaPlayer &player, int *baseline) {
  player.stop();
  DrainCountedAudioPlayer(player, baseline);
}

void CrossDaysScenePlayer::UpdateCountedAudioPlayer(
    Kotonoha::MediaPlayer &player, Kotonoha::RendererRef renderer,
    double position, int *baseline) {
  player.update(renderer, position);
  DrainCountedAudioPlayer(player, baseline);
}

void CrossDaysScenePlayer::StopSceneAudio(bool preserveBgm) {
  for (auto &slot : activeVoices_) {
    if (slot.player)
      StopCountedAudioPlayer(*slot.player);
  }
  activeVoices_.clear();

  for (auto &[ch, slot] : seSlots_) {
    if (slot.player)
      StopCountedAudioPlayer(*slot.player);
  }
  seSlots_.clear();

  if (!preserveBgm) {
    if (bgm_.player) {
      StopCountedAudioPlayer(*bgm_.player, &bgm_.correctionBaseline);
      bgm_.player.reset();
    }
    bgm_ = {};
  }
}

void CrossDaysScenePlayer::Stop(bool preserveBgm) {
  if (!preserveBgm) {
    CancelPendingPrefetches();
  }
  StopVisuals(visualSlots_);
  StopVisuals(handoffVisuals_);
  StopVisuals(nextBoundaryVisuals_);
  renderedVisualKeys_.clear();
  abcMouth_.Reset();
  StopSceneAudio(preserveBgm);
  subtitles_.ClearScript();
  loaded_ = false;
  pauseHoldMask_ = 0u;
  somActive_ = false;
  somSuspendedByPause_ = false;
  somIntensity_ = 0;
  somPwm_ = 0u;
  somEndSeconds_ = 0.0;
  endRollActive_ = false;
  skipBlockedByEndRoll_ = false;
  endRollEndSeconds_ = 0.0;
  choiceTimedOut_ = false;
  positionSeconds_ = 0.0;
  durationSeconds_ = 0.0;
}

bool CrossDaysScenePlayer::PlayStandaloneVoice(std::string_view assetLogicalPath,
                                               Kotonoha::RendererRef renderer) {
  if (!assets_ || assetLogicalPath.empty())
    return false;
  const std::string resolved =
      ResolveMediaAssetId(assetLogicalPath, {".OGG", ".ogg", ".WAV", ".wav"});
  if (resolved.empty())
    return false;
  try {
    if (!standaloneVoicePlayer_) {
      standaloneVoicePlayer_ =
          std::make_unique<Kotonoha::MediaPlayer>(engine_.GetAudio());
    }
    standaloneVoicePlayer_->stop();
    standaloneVoicePlayer_->open(*assets_, resolved, true, "voice");
    standaloneVoicePlayer_->setPaused(false);
    standaloneVoicePlayer_->update(renderer);
    return true;
  } catch (const std::exception &) {
    return false;
  }
}

void CrossDaysScenePlayer::StopStandaloneVoice() {
  if (standaloneVoicePlayer_) {
    standaloneVoicePlayer_->stop();
    standaloneVoicePlayer_.reset();
  }
}

std::string CrossDaysScenePlayer::FindVoiceAssetForPrintTextOrdinal(
    std::size_t eventOrdinal) const {
  // Find nearest PlayVoice event matching the PrintText startTick (within 0.5s)
  // so BackLog can replay the spoken line cleanly.
  double printSec = -1.0;
  for (const auto &ev : script_.events) {
    if (ev.ordinal == eventOrdinal && ev.kind == OrsCommandKind::PrintText &&
        ev.hasStartTick) {
      printSec = CrossDaysOrsParser::TickToSeconds(ev.startTick);
      break;
    }
  }
  if (printSec < 0.0)
    return {};
  double bestDist = 0.75;
  std::string bestAsset;
  for (const auto &ev : script_.events) {
    if (ev.kind != OrsCommandKind::PlayVoice || !ev.hasStartTick)
      continue;
    const double vSec = CrossDaysOrsParser::TickToSeconds(ev.startTick);
    const double d = std::abs(vSec - printSec);
    if (d <= bestDist) {
      bestDist = d;
      bestAsset = ev.resourcePath;
    }
  }
  return bestAsset;
}

std::uint8_t CrossDaysScenePlayer::MapMoveSomIntensityToPwm(
    int intensity) noexcept {
  // Exact REF-EXE-JP-585K FUN_0041df50 lookup table.
  switch (intensity) {
  case 1:
    return 0x33u;
  case 2:
    return 0x66u;
  case 3:
    return 0x99u;
  case 4:
    return 0xCCu;
  case 5:
    return 0xFFu;
  default:
    return 0x00u;
  }
}

bool CrossDaysScenePlayer::IsSkipAllowedNow() const noexcept {
  // Exact SystemMenu speed-control composite: host+0xc0 (0x412610) must be
  // false AND host+0x70 (0x411fd0) true. host+0xc0 reads main+0x430 (EndRoll),
  // requires main+0x12c non-null, and returns true when the current script's
  // host+0x18 read query is false. Port skipBlockedByEndRoll_ is exactly
  // endRollActive_ && !currentSceneAlreadyRead_. host+0x70 separately allows
  // Skip=All or a read current script. SetSELECT is NOT a mouse speed-button
  // gate in SystemMenu.dll FUN_1000c9c0, but MouseWheel's 0x411e10 path has its
  // own +0x19c gate; keyboard speed uses the same modal gate in 0x414f40.
  if (!loaded_ || IsFinished())
    return false;
  if (skipBlockedByEndRoll_)
    return false;
  if (skipReadOnly_ && !currentSceneAlreadyRead_)
    return false;
  return true;
}

bool CrossDaysScenePlayer::IsSkipCommandAllowedNow() const noexcept {
  // Exact SystemMenu.dll FUN_1000c9c0(3) returns true unconditionally.
  // CrossDays.exe FUN_00414140 only rejects an already-active modal action;
  // FUN_00417a80 case 3 contains no read-state or EndRoll-latch gate. The
  // unread EndRoll latch (+0x430) is separate from the normal Skip command.
  // SuperSkip's separate Replay/modal message gates are enforced by caller.
  if (!loaded_ || IsFinished())
    return false;
  if (state_.activeChoice.active)
    return false;
  return true;
}

bool CrossDaysScenePlayer::RequestSkip(Kotonoha::RendererRef renderer,
                                      bool backDoublePressArmed) {
  if (!IsSkipCommandAllowedNow())
    return false;
  // Exact CrossDays.exe FUN_00417a80 case 3 / action 2:
  //   - If SkipFRAME differs from the scene end and is >= currentTick,
  //     and the Back double-press flag is clear, seek to
  //     SkipFRAME - DAT_0048c9cc (24 ticks = one second).
  //   - If Back's 72-tick arm is set, take the scene-end branch even when
  //     SkipFRAME is still ahead (retail host+0x3c8 check at 0x417a80:100-101).
  //   - Otherwise seek to the scene-end baseline.
  // The retail path does NOT stop at an earlier SetSELECT or EndRoll. It
  // performs one choice-controller poll at the destination before draining
  // due ORS events, so a crossed prompt activates and blocks [Next] commit.
  double targetSec = durationSeconds_;
  const auto currentTick = StoryTickAtPosition(positionSeconds_);
  const auto sceneEndTick = StoryTickAtPosition(durationSeconds_);
  if (!backDoublePressArmed && state_.hasSkipFrame && state_.skipFrameTick > 0u &&
      state_.skipFrameTick != sceneEndTick &&
      state_.skipFrameTick >= currentTick) {
    const auto targetTick = state_.skipFrameTick > 24u
                                ? state_.skipFrameTick - 24u
                                : 0u;
    targetSec = CrossDaysOrsParser::TickToSeconds(targetTick);
  }
  // Retail 0x417a80 adjusts the narrative clock, then returns through the
  // ordinary 0x414b20 -> 0x419850 -> 0x4209c0 frame path. That dispatcher
  // consumes every crossed authored command in cursor order. An explicit
  // Seek would mark crossed one-shots as consumed while reconstructing only
  // media still live at the destination, dropping PrintText/MoveSom/PlaySE
  // and other intervening commands. Advance to the same safe boundary so all
  // due events execute exactly once. The black transition already holds the
  // player paused; allow the story clock to advance without releasing that
  // pause so video/audio remain frozen while authored commands are dispatched.
  if (targetSec + 1e-9 < positionSeconds_) {
    // The retail SkipFRAME-24 target can be behind the current tick when the
    // user presses Skip within its final 24-tick window. Reconstruct active
    // media at that earlier authored point without replaying prior one-shots.
    Seek(renderer, targetSec);
    return true;
  }
  const double rate = std::max(playbackRate_, 1e-9);
  const double wallSeconds = (targetSec - positionSeconds_) / rate;
  // FUN_00411f80 always runs the control dispatcher (0x419830 -> 0x421520),
  // but with Back armed passes param=0 and therefore omits both the media
  // dispatcher (0x419850 -> 0x4209c0) and media/update tail (0x419dd0 ->
  // 0x41f1d0). Keep the clock/control pass while leaving media events pending.
  (void)Advance(renderer, wallSeconds, true, true, false, false,
                kNoSuperSkipChoiceOverride, !backDoublePressArmed,
                !backDoublePressArmed, backDoublePressArmed);
  return true;
}

CrossDaysScenePlayer::SuperSkipResult
CrossDaysScenePlayer::RequestSuperSkip(
    Kotonoha::RendererRef renderer, int automaticChoiceDecision) {
  if (!loaded_ || !IsSkipCommandAllowedNow())
    return SuperSkipResult::SceneEnd;

  const auto currentTick = StoryTickAtPosition(positionSeconds_);
  const auto sceneEndTick = StoryTickAtPosition(durationSeconds_);
  // FUN_00417a80 case 6: unlike normal Skip/case 3, the future-SkipFRAME arm
  // does not call FUN_00411f80. It sets the clock to SkipFRAME-24, notifies the
  // host vfunc +0xdc(0), switches the FSM back to state 4, and returns. The
  // ordinary per-frame choice/event dispatch resumes on the next update.
  if (state_.hasSkipFrame && state_.skipFrameTick != sceneEndTick &&
      currentTick <= state_.skipFrameTick) {
    const auto targetTick = state_.skipFrameTick > 24u
                                ? state_.skipFrameTick - 24u
                                : 0u;
    const double targetSec = CrossDaysOrsParser::TickToSeconds(targetTick);
    if (targetSec < positionSeconds_ - 1e-9) {
      // The retail media reset/reposition path is equivalent to an explicit
      // seek when SkipFRAME-24 falls behind the current frame.
      Seek(renderer, targetSec);
    } else {
      positionSeconds_ = targetSec;
      state_.currentTick = targetTick;
      state_.currentSeconds = targetSec;
      subtitles_.setPosition(targetSec);
      EraseFirstDueVoice(targetTick);
      UpdateMediaAtCurrentPosition(renderer, false);
    }
    return SuperSkipResult::FutureSkipFrame;
  }

  // Case 6 fallback: reset to the scene-end baseline, optionally commit the
  // retail AUTO random choice BEFORE the immediate ORS dispatch, then let the
  // ordinary [Next] control event observe decision-valid (+0x3b8).
  const double rate = std::max(playbackRate_, 1e-9);
  const double wallSeconds =
      std::max(0.0, durationSeconds_ - positionSeconds_) / rate;
  (void)Advance(renderer, wallSeconds, true, true, false, false,
                automaticChoiceDecision);
  return SuperSkipResult::SceneEnd;
}

int CrossDaysScenePlayer::NextSuperSkipChoiceOptionCount() const {
  const auto sceneEndTick = StoryTickAtPosition(durationSeconds_);
  for (std::size_t i = 0u; i < script_.events.size(); ++i) {
    const auto &ev = script_.events[i];
    if (eventTriggered_[i] || ev.kind != OrsCommandKind::SetSELECT ||
        !ev.hasStartTick || ev.startTick > sceneEndTick)
      continue;
    int count = 0;
    for (const auto &option : ev.choices) {
      std::string trimmed = option;
      while (!trimmed.empty() &&
             (trimmed.front() == ' ' || trimmed.front() == '\t'))
        trimmed.erase(trimmed.begin());
      while (!trimmed.empty() &&
             (trimmed.back() == ' ' || trimmed.back() == '\t'))
        trimmed.pop_back();
      if (!trimmed.empty() && trimmed != "NULL" && trimmed != "null")
        ++count;
    }
    return count;
  }
  return 0;
}

void CrossDaysScenePlayer::SyncPauseState() {
  const bool pausedNow = IsPaused();
  const bool audioPaused = pausedNow || speedAudioMuted_;
  for (auto &[key, slot] : visualSlots_)
    if (slot.movie)
      slot.movie->setPaused(pausedNow);
  if (bgm_.player)
    bgm_.player->setPaused(audioPaused);
  for (auto &slot : activeVoices_) {
    if (slot.player)
      slot.player->setPaused(audioPaused);
  }
  for (auto &[ch, slot] : seSlots_) {
    if (slot.player)
      slot.player->setPaused(audioPaused);
  }
  // Exact CrossDays.exe FUN_00411cb0:32-33 & FUN_00411d30:35-36:
  // Pause suspends active SomCon motor while preserving active flag & pattern
  // so Resume restarts it cleanly (software-only state, ZERO physical USB I/O).
  somSuspendedByPause_ = (somActive_ && pausedNow);
}

void CrossDaysScenePlayer::SyncPlaybackRate() {
  const double audioRate = std::min(playbackRate_, 2.0);
  for (auto &[key, slot] : visualSlots_)
    if (slot.movie)
      slot.movie->setPlaybackRate(playbackRate_);
  if (bgm_.player)
    bgm_.player->setPlaybackRate(audioRate);
  for (auto &slot : activeVoices_) {
    if (slot.player)
      slot.player->setPlaybackRate(audioRate);
  }
  for (auto &[ch, slot] : seSlots_) {
    if (slot.player)
      slot.player->setPlaybackRate(audioRate);
  }
}

void CrossDaysScenePlayer::AcquirePauseHold(PauseReason reason) {
  const std::uint8_t bit = static_cast<std::uint8_t>(reason);
  const bool wasPaused = IsPaused();
  pauseHoldMask_ |= bit;
  if (!wasPaused && IsPaused()) {
    SyncPauseState();
  }
}

void CrossDaysScenePlayer::ReleasePauseHold(PauseReason reason) {
  const std::uint8_t bit = static_cast<std::uint8_t>(reason);
  const bool wasPaused = IsPaused();
  pauseHoldMask_ &= static_cast<std::uint8_t>(~bit);
  if (wasPaused && !IsPaused()) {
    SyncPauseState();
  }
}

void CrossDaysScenePlayer::AcquireNestedPauseHold() {
  const bool wasPaused = IsPaused();
  ++nestedPauseRefCount_;
  if (!wasPaused && IsPaused()) {
    SyncPauseState();
  }
}

void CrossDaysScenePlayer::ReleaseNestedPauseHold() {
  if (nestedPauseRefCount_ == 0u)
    return;
  const bool wasPaused = IsPaused();
  --nestedPauseRefCount_;
  if (wasPaused && !IsPaused()) {
    SyncPauseState();
  }
}

void CrossDaysScenePlayer::ClearAllPauseHolds() {
  const bool wasPaused = IsPaused();
  pauseHoldMask_ = 0u;
  nestedPauseRefCount_ = 0u;
  if (wasPaused) {
    SyncPauseState();
  }
}

double CrossDaysScenePlayer::ActiveBgmBufferedAudioSeconds() const noexcept {
  if (!bgm_.player)
    return 0.0;
  return bgm_.player->bufferedAudioSeconds();
}

void CrossDaysScenePlayer::SetPaused(bool paused) {
  if (paused) {
    AcquirePauseHold(PauseReason::Manual);
  } else {
    ReleasePauseHold(PauseReason::Manual);
  }
}

void CrossDaysScenePlayer::SetPlaybackRate(double rate) {
  if (!std::isfinite(rate))
    return;
  // Exact CrossDays.exe 0x47c3f8 speed range (up to 24.0x) and FUN_004239a0
  // audio mute threshold (speed >= 4.0f mutes scene audio cleanly without
  // breaking A5-C continuity).
  const double clamped = std::clamp(rate, 0.25, 24.0);
  const bool newSpeedMute = (clamped >= kAudioMuteSpeedThreshold - 1e-6);
  if (std::abs(clamped - playbackRate_) < 1e-6 &&
      newSpeedMute == speedAudioMuted_) {
    return;
  }
  playbackRate_ = clamped;
  speedAudioMuted_ = newSpeedMute;
  SyncPlaybackRate();
  SyncPauseState();
}

void CrossDaysScenePlayer::SetLocalization(
    const CrossDaysLocalization *localization) {
  localization_ = localization;
  subtitles_.SetLocalization(localization_);
  if (state_.activeChoice.active) {
    state_.activeChoice.displayOptions.clear();
    for (std::size_t i = 0u;
         i < state_.activeChoice.canonicalJapaneseOptions.size(); ++i) {
      const auto slot =
          (i == 0u) ? LocalizationSlot::Choice0 : LocalizationSlot::Choice1;
      const auto &jp = state_.activeChoice.canonicalJapaneseOptions[i];
      if (localization_ && localization_->HasNarrativeTranslation()) {
        state_.activeChoice.displayOptions.push_back(
            localization_
                ->Resolve(state_.nodeId, state_.activeChoice.eventOrdinal, slot,
                          jp)
                .text);
      } else {
        state_.activeChoice.displayOptions.push_back(jp);
      }
    }
  }
}

void CrossDaysScenePlayer::RecordMediaError(const OrsEvent &ev,
                                            std::string_view path,
                                            std::string message) {
  state_.mediaErrors.push_back(
      {ev.ordinal, ev.startTick, ev.kind, std::string(path),
       std::move(message)});
}

std::string CrossDaysScenePlayer::VisualKey(const OrsEvent &ev) const {
  // TriggerEvent always receives the original script vector element; index
  // rather than ordinal also supports projected synthetic scripts.
  return visualKeysByEvent_.at(static_cast<std::size_t>(&ev - script_.events.data()));
}

void CrossDaysScenePlayer::StopVisuals(VisualSlots &slots) {
  for (auto &[key, slot] : slots)
    if (slot.movie)
      slot.movie->stop();
  slots.clear();
}

bool CrossDaysScenePlayer::HasDrawableVisual(const VisualSlots &slots) {
  return std::any_of(slots.begin(), slots.end(),
                     [](const auto &item) { return item.second.Drawable(); });
}

const CrossDaysAbcMouthController &CrossDaysScenePlayer::AbcMouth() const noexcept {
  for (auto it = visualSlots_.rbegin(); it != visualSlots_.rend(); ++it)
    if (it->second.background)
      return *it->second.background;
  return abcMouth_;
}

CrossDaysAbcMouthController &CrossDaysScenePlayer::AbcMouth() noexcept {
  for (auto it = visualSlots_.rbegin(); it != visualSlots_.rend(); ++it)
    if (it->second.background)
      return *it->second.background;
  return abcMouth_;
}

void CrossDaysScenePlayer::BindVisualVoice(const ActiveAudioSlot &voice) {
  if (!assets_ || voice.speakerCode.empty())
    return;
  for (auto &[key, slot] : visualSlots_)
    if (slot.background)
      (void)slot.background->BindVoice(*assets_, voice.speakerCode, voice.assetId,
                                      static_cast<std::int64_t>(voice.voiceStartTick));
}

void CrossDaysScenePlayer::TriggerBg(const OrsEvent &ev) {
  const std::string resolved =
      ResolveMediaAssetId(ev.resourcePath, {".PNG", ".png", ".BMP", ".bmp"});
  if (resolved.empty()) {
    RecordMediaError(ev, ev.resourcePath, "Background asset not found");
    return;
  }
  ActiveVisualSlot slot;
  slot.startTick = ev.startTick;
  slot.endTick = ev.endTick;
  slot.assetId = resolved;
  slot.background = std::make_unique<CrossDaysAbcMouthController>();
  // A6-R6-P0.4 (Exact CrossDays.exe FUN_0041f540 + FUN_004259d0):
  // Initialize ImageChar ABC mouth stem for this BG and bind any already-active
  // voices whose speaker has a complete {A,B,C} mouth triple on this BG.
  slot.background->SetActiveBackground(resolved);
  if (assets_) {
    for (const auto &v : activeVoices_) {
      if (!v.speakerCode.empty()) {
        const auto vStartTick = static_cast<std::int64_t>(v.voiceStartTick);
        (void)slot.background->BindVoice(*assets_, v.speakerCode, v.assetId, vStartTick);
      }
    }
  }
  visualSlots_.emplace(VisualKey(ev), std::move(slot));
  StopVisuals(handoffVisuals_);
  ++executedCounts_["CreateBG"];
}

void CrossDaysScenePlayer::TriggerMovie(const OrsEvent &ev,
                                        Kotonoha::RendererRef renderer) {
  const std::string resolved =
      ResolveMediaAssetId(ev.resourcePath, {".WMV", ".wmv", ".MP4", ".mp4"});
  if (resolved.empty()) {
    RecordMediaError(ev, ev.resourcePath, "Movie asset not found");
    return;
  }
  try {
    // Each original PlayMovie owns an independent timed decoder. An older
    // still-live movie can draw below an incoming movie with no frame yet.
    auto nextPlayer =
        std::make_unique<Kotonoha::MediaPlayer>(engine_.GetAudio());
    if (auto prepared = TakePreparedMedia(resolved)) {
      nextPlayer->adoptPreparedInput(std::move(prepared), "movie");
    } else {
      nextPlayer->open(*assets_, resolved, false, "movie");
    }
    nextPlayer->setBufferSeconds(2.0);
    nextPlayer->setPlaybackRate(playbackRate_);
    nextPlayer->setPaused(IsPaused());
    const double startSec = CrossDaysOrsParser::TickToSeconds(ev.startTick);
    const double localPos = std::max(0.0, positionSeconds_ - startSec);
    double effectivePos = localPos;
    nextPlayer->update(renderer, effectivePos);
    // A6-R6-P0.3: Some retail WMV streams encode frame 0 at PTS > 0.0 (e.g.
    // 0.033..0.083s). Bootstrap synchronously AND clamp future update() calls
    // to >= this slot's minimum position so MediaPlayer never triggers a backward
    // seek (s.texture.reset()) on the subsequent pos==0.0 update!
    if (!nextPlayer->hasVideoFrame() && effectivePos < 0.12) {
      effectivePos = 0.05;
      nextPlayer->update(renderer, effectivePos);
      if (!nextPlayer->hasVideoFrame()) {
        effectivePos = 0.12;
        nextPlayer->update(renderer, effectivePos);
      }
    }

    ActiveVisualSlot slot;
    slot.startTick = ev.startTick;
    slot.endTick = ev.endTick;
    slot.assetId = resolved;
    slot.minMoviePosition = effectivePos;
    slot.movie = std::move(nextPlayer);
    if (slot.movie->hasVideoFrame())
      StopVisuals(handoffVisuals_);
    visualSlots_.emplace(VisualKey(ev), std::move(slot));
    ++executedCounts_["PlayMovie"];
  } catch (const std::exception &ex) {
    RecordMediaError(ev, resolved,
                     std::string("PlayMovie open/decode error: ") + ex.what());
  }
}

void CrossDaysScenePlayer::TriggerBgm(const OrsEvent &ev,
                                      Kotonoha::RendererRef renderer,
                                      bool fromExplicitSeek) {
  const std::string raw = ev.resourcePath;
  if (raw.empty() || EqualsNoCase(raw, "NULL")) {
    if (bgm_.player)
      StopCountedAudioPlayer(*bgm_.player, &bgm_.correctionBaseline);
    bgm_ = {};
    ++executedCounts_["PlayBgm"];
    return;
  }

  // Matches REF-EXE-JP-585K FUN_0041f540 + FUN_00418330:
  // If identical BGM is already playing (e.g. across forward [Next] boundary),
  // preserve the exact playing instance & playhead without restart or seek,
  // updating ONLY the stop end-tick (FUN_00423000)!
  const bool hasEnd = ev.hasEndTick && ev.endTick > ev.startTick;
  const double endSec =
      hasEnd ? CrossDaysOrsParser::TickToSeconds(ev.endTick) : 0.0;
  if (EqualsNoCase(bgm_.logicalKey, raw) && bgm_.player &&
      bgm_.player->isOpen()) {
    bgm_.hasEndLimit = hasEnd;
    bgm_.endSeconds = endSec;
    ++executedCounts_["PlayBgm"];
    return;
  }

  // BGM tracks split into _INT.OGG + _LOOP.OGG (falling back to single .OGG).
  const std::string introId =
      ResolveMediaAssetId(raw + "_INT", {".OGG", ".ogg"});
  const std::string loopId =
      ResolveMediaAssetId(raw + "_LOOP", {".OGG", ".ogg"});
  const std::string singleId =
      (introId.empty() && loopId.empty())
          ? ResolveMediaAssetId(raw, {".OGG", ".ogg"})
          : std::string{};

  const std::string firstId =
      !introId.empty() ? introId : (!loopId.empty() ? loopId : singleId);
  if (firstId.empty()) {
    RecordMediaError(ev, raw, "BGM asset not found (_INT/_LOOP/.OGG)");
    return;
  }

  try {
    if (!bgm_.player)
      bgm_.player = std::make_unique<Kotonoha::MediaPlayer>(engine_.GetAudio());
    StopCountedAudioPlayer(*bgm_.player, &bgm_.correctionBaseline);
    if (auto prepared = TakePreparedMedia(firstId)) {
      bgm_.player->adoptPreparedInput(std::move(prepared), "bgm");
    } else {
      bgm_.player->open(*assets_, firstId, true, "bgm");
    }
    bgm_.player->setBufferSeconds(2.0);
    bgm_.player->setPlaybackRate(std::min(playbackRate_, 2.0));
    bgm_.player->setPaused(IsPaused() || speedAudioMuted_);
    bgm_.logicalKey = raw;
    bgm_.introAssetId = introId;
    bgm_.loopAssetId = !loopId.empty() ? loopId : singleId;
    bgm_.playingIntro = !introId.empty();
    bgm_.playingLoop = introId.empty();
    bgm_.startSeconds = CrossDaysOrsParser::TickToSeconds(ev.startTick);
    bgm_.hasEndLimit = hasEnd;
    bgm_.endSeconds = endSec;
    bgm_.seekOffsetSeconds = 0.0;
    bgm_.lastElapsedSeconds = 0.0;
    bgm_.instanceId = nextAudioInstanceId_++;

    // During normal playback: ALWAYS self-timed from 0.0 (zero backward seeks).
    // During explicit Seek(): record seekOffsetSeconds so subsequent updates
    // remain 100% self-timed from seekOffsetSeconds + player->elapsed()!
    if (fromExplicitSeek) {
      const double offset = std::max(0.0, positionSeconds_ - bgm_.startSeconds);
      if (offset > 0.05) {
        bgm_.seekOffsetSeconds = offset;
        UpdateCountedAudioPlayer(*bgm_.player, renderer, offset,
                                 &bgm_.correctionBaseline);
      } else {
        UpdateCountedAudioPlayer(*bgm_.player, renderer, bgm_.player->elapsed(),
                                 &bgm_.correctionBaseline);
      }
    } else {
      UpdateCountedAudioPlayer(*bgm_.player, renderer, bgm_.player->elapsed(),
                               &bgm_.correctionBaseline);
    }
    bgm_.lastElapsedSeconds = bgm_.seekOffsetSeconds + bgm_.player->elapsed();
    ++executedCounts_["PlayBgm"];
  } catch (const std::exception &ex) {
    if (bgm_.player)
      DrainCountedAudioPlayer(*bgm_.player, &bgm_.correctionBaseline);
    RecordMediaError(ev, firstId,
                     std::string("PlayBgm open/decode error: ") + ex.what());
  }
}

void CrossDaysScenePlayer::TriggerVoice(const OrsEvent &ev,
                                        Kotonoha::RendererRef renderer,
                                        bool fromExplicitSeek) {
  if (menVoiceMuted_ && IsMaleVoiceShortCode(ev.voiceShortCode)) {
    ++executedCounts_["PlayVoice"];
    return;
  }
  const double voiceStartSec = CrossDaysOrsParser::TickToSeconds(ev.startTick);
  const double voiceEndSec = CrossDaysOrsParser::TickToSeconds(ev.endTick);
  if (StoryTickAtPosition(positionSeconds_) >= ev.endTick) {
    // A voice not yet activated at its authored deadline cannot start PCM.
    // Includes zero-length events and catch-up/seek over an entire interval.
    ++executedCounts_["PlayVoice"];
    return;
  }
  const std::string resolved =
      ResolveMediaAssetId(ev.resourcePath, {".OGG", ".ogg", ".WAV", ".wav"});
  if (resolved.empty()) {
    RecordMediaError(ev, ev.resourcePath, "Voice asset not found");
    return;
  }
  ActiveAudioSlot slot;
  try {
    // Exact REF-EXE-JP-585K FUN_0041edd0 (this+0x34c linked list) +
    // FUN_004298d0/FUN_00429840 semantics: append a NEW concurrent voice slot
    // without terminating previously active overlapping voices!
    slot.eventOrdinal = ev.ordinal;
    slot.instanceId = nextAudioInstanceId_++;
    slot.startSeconds = voiceStartSec;
    slot.endSeconds = voiceEndSec;
    slot.voiceStartTick = ev.startTick;
    slot.voiceEndTick = ev.endTick;
    slot.assetId = resolved;
    slot.speakerCode = ev.voiceShortCode;
    slot.player = std::make_unique<Kotonoha::MediaPlayer>(engine_.GetAudio());
    if (auto prepared = TakePreparedMedia(resolved)) {
      slot.player->adoptPreparedInput(std::move(prepared), "voice");
    } else {
      slot.player->open(*assets_, resolved, true, "voice");
    }
    slot.player->setBufferSeconds(2.0);
    slot.player->setPlaybackRate(std::min(playbackRate_, 2.0));
    slot.player->setPaused(IsPaused() || speedAudioMuted_);

    if (fromExplicitSeek) {
      const double offset = std::max(0.0, positionSeconds_ - slot.startSeconds);
      if (offset > 0.05) {
        slot.seekOffsetSeconds = offset;
        UpdateCountedAudioPlayer(*slot.player, renderer, offset);
      } else {
        UpdateCountedAudioPlayer(*slot.player, renderer, slot.player->elapsed());
      }
    } else {
      UpdateCountedAudioPlayer(*slot.player, renderer, slot.player->elapsed());
    }
    slot.lastElapsedSeconds = slot.seekOffsetSeconds + slot.player->elapsed();

    activeVoices_.push_back(std::move(slot));
    peakConcurrentVoices_ =
        std::max(peakConcurrentVoices_, activeVoices_.size());
    // A6-R6-P0.4: Bind voice speaker & 24-Hz PCM activity envelope to active
    // ImageChar ABC mouth controller (exact FUN_0041edd0 + FUN_004259d0 +
    // FUN_00425590).
    BindVisualVoice(activeVoices_.back());
    ++executedCounts_["PlayVoice"];
  } catch (const std::exception &ex) {
    // An exception before ownership transfer must not drop the corrections
    // of a partially initialized stream. After transfer the slot is empty.
    if (slot.player)
      StopCountedAudioPlayer(*slot.player);
    RecordMediaError(ev, resolved,
                     std::string("PlayVoice open/decode error: ") + ex.what());
  }
}

void CrossDaysScenePlayer::EraseFirstDueVoice(Kotonoha_SceneTick tick) {
  // FUN_00429510 compares the authored absolute end tick; the common scene
  // offset cancels here. FUN_0041f420 scans list order, erases ONE due
  // object, and sends the speaker-null notification before FUN_0041edd0
  // starts/binds new voices (FUN_004209c0). Not a PCM EOF predicate.
  const auto due = std::find_if(activeVoices_.begin(), activeVoices_.end(),
      [tick](const ActiveAudioSlot &voice) { return tick >= voice.voiceEndTick; });
  if (due == activeVoices_.end())
    return;
  if (due->player)
    StopCountedAudioPlayer(*due->player);
  if (!due->speakerCode.empty())
    for (auto &[key, slot] : visualSlots_)
      if (slot.background)
        slot.background->UnbindVoice(due->speakerCode);
  activeVoices_.erase(due);
}

void CrossDaysScenePlayer::TriggerSe(const OrsEvent &ev,
                                     Kotonoha::RendererRef renderer,
                                     bool fromExplicitSeek) {
  const double seStartSec = CrossDaysOrsParser::TickToSeconds(ev.startTick);
  const double seEndSec = CrossDaysOrsParser::TickToSeconds(ev.endTick);
  if (speedAudioMuted_ && !fromExplicitSeek && seEndSec > seStartSec &&
      positionSeconds_ >= seEndSec + 1e-3) {
    ++executedCounts_["PlaySe"];
    return;
  }
  const std::string resolved =
      ResolveMediaAssetId(ev.resourcePath, {".OGG", ".ogg", ".WAV", ".wav"});
  if (resolved.empty()) {
    RecordMediaError(ev, ev.resourcePath, "SE asset not found");
    return;
  }
  const std::int64_t channelIdx = ev.hasNumericParam ? ev.numericParam : 0;
  try {
    auto &slot = seSlots_[channelIdx];
    if (!slot.player)
      slot.player = std::make_unique<Kotonoha::MediaPlayer>(engine_.GetAudio());
    // Exact FUN_0041e1d0 semantics: replaces prior SE on same channelIdx while
    // keeping up to 8 concurrent SE channels active simultaneously.
    StopCountedAudioPlayer(*slot.player);
    if (auto prepared = TakePreparedMedia(resolved)) {
      slot.player->adoptPreparedInput(std::move(prepared), "se");
    } else {
      slot.player->open(*assets_, resolved, true, "se");
    }
    slot.player->setBufferSeconds(2.0);
    slot.player->setPlaybackRate(std::min(playbackRate_, 2.0));
    slot.player->setPaused(IsPaused() || speedAudioMuted_);
    slot.eventOrdinal = ev.ordinal;
    slot.instanceId = nextAudioInstanceId_++;
    slot.startSeconds = CrossDaysOrsParser::TickToSeconds(ev.startTick);
    slot.endSeconds = CrossDaysOrsParser::TickToSeconds(ev.endTick);
    slot.voiceStartTick = ev.startTick;
    slot.voiceEndTick = ev.endTick;
    slot.assetId = resolved;
    slot.seekOffsetSeconds = 0.0;

    if (fromExplicitSeek) {
      const double offset = std::max(0.0, positionSeconds_ - slot.startSeconds);
      if (offset > 0.05) {
        slot.seekOffsetSeconds = offset;
        UpdateCountedAudioPlayer(*slot.player, renderer, offset);
      } else {
        UpdateCountedAudioPlayer(*slot.player, renderer, slot.player->elapsed());
      }
    } else {
      UpdateCountedAudioPlayer(*slot.player, renderer, slot.player->elapsed());
    }
    slot.lastElapsedSeconds = slot.seekOffsetSeconds + slot.player->elapsed();

    std::size_t liveSe = 0u;
    for (const auto &[k, s] : seSlots_) {
      if (s.player && s.player->isOpen() && !s.player->finished())
        ++liveSe;
    }
    peakConcurrentSeChannels_ = std::max(peakConcurrentSeChannels_, liveSe);
    ++executedCounts_["PlaySe"];
  } catch (const std::exception &ex) {
    RecordMediaError(ev, resolved,
                     std::string("PlaySe open/decode error: ") + ex.what());
  }
}

void CrossDaysScenePlayer::TriggerChoice(const OrsEvent &ev) {
  if (choicesSuppressed_) {
    // Exact CrossDays.exe FUN_00419b20 (host+0xb8 != 0): Replay suppresses choices!
    return;
  }
  choiceDecided_ = false;
  recordedChoiceIndex_ = -1;
  choiceTimedOut_ = false;
  ActiveChoicePrompt prompt;
  prompt.active = true;
  prompt.eventOrdinal = ev.ordinal;
  prompt.startTick = ev.startTick;
  prompt.endTick = ev.endTick;
  for (std::size_t i = 0u; i < ev.choices.size(); ++i) {
    // Exact CrossDays.exe FUN_00419b20: sentinel "NULL" (or empty) in arg2
    // denotes a 1-option centered SetSELECT (68 of 155 retail SetSELECT events)!
    std::string trimmed = ev.choices[i];
    while (!trimmed.empty() &&
           (trimmed.front() == ' ' || trimmed.front() == '\t'))
      trimmed.erase(trimmed.begin());
    while (!trimmed.empty() &&
           (trimmed.back() == ' ' || trimmed.back() == '\t'))
      trimmed.pop_back();
    if (trimmed.empty() || trimmed == "NULL" || trimmed == "null")
      continue;
    const std::string jp = CrossDaysOrsParser::DecodeOrsLineBreaks(ev.choices[i]);
    prompt.canonicalJapaneseOptions.push_back(jp);
    const auto slot =
        (i == 0u) ? LocalizationSlot::Choice0 : LocalizationSlot::Choice1;
    if (localization_ && localization_->HasNarrativeTranslation()) {
      prompt.displayOptions.push_back(
          localization_->Resolve(state_.nodeId, ev.ordinal, slot, jp).text);
    } else {
      prompt.displayOptions.push_back(jp);
    }
  }
  state_.activeChoice = std::move(prompt);
  ++executedCounts_["SetSELECT"];
}

void CrossDaysScenePlayer::TriggerEvent(const OrsEvent &ev,
                                        Kotonoha::RendererRef renderer,
                                        bool fromExplicitSeek) {
  switch (ev.kind) {
  case OrsCommandKind::CreateBG:
    if (TimedVisualActiveAtTick(ev, StoryTickAtPosition(positionSeconds_)))
      TriggerBg(ev);
    return;
  case OrsCommandKind::PlayMovie:
    if (TimedVisualActiveAtTick(ev, StoryTickAtPosition(positionSeconds_)))
      TriggerMovie(ev, renderer);
    return;
  case OrsCommandKind::PlayBgm:
    TriggerBgm(ev, renderer, fromExplicitSeek);
    return;
  case OrsCommandKind::PlayVoice:
    TriggerVoice(ev, renderer, fromExplicitSeek);
    return;
  case OrsCommandKind::PlaySe:
    TriggerSe(ev, renderer, fromExplicitSeek);
    return;
  case OrsCommandKind::PrintText:
    ++executedCounts_["PrintText"];
    if (printTextCallback_) {
      std::string displayText = CrossDaysOrsParser::DecodeOrsLineBreaks(ev.text);
      if (localization_ && localization_->HasNarrativeTranslation()) {
        displayText =
            localization_
                ->Resolve(state_.nodeId, ev.ordinal, LocalizationSlot::Text,
                          displayText)
                .text;
      }
      const auto sp = speakers_.Resolve(ev.speaker);
      printTextCallback_(state_.scriptLogicalPath, ev.ordinal,
                         sp.profile.canonicalId, displayText);
    }
    return;
  case OrsCommandKind::BlackFade:
    ++executedCounts_["BlackFade"];
    return;
  case OrsCommandKind::WhiteFade:
    ++executedCounts_["WhiteFade"];
    return;
  case OrsCommandKind::SkipFRAME:
    ++executedCounts_["SkipFRAME"];
    return;
  case OrsCommandKind::SetSELECT:
    TriggerChoice(ev);
    return;
  case OrsCommandKind::MoveSom: {
    ++executedCounts_["MoveSom"];
    const int intensity =
        ev.hasNumericParam ? static_cast<int>(ev.numericParam) : 0;
    const std::uint8_t pwm = MapMoveSomIntensityToPwm(intensity);
    if (ev.startTick == 0u && intensity <= 0) {
      somActive_ = false;
      somSuspendedByPause_ = false;
      somIntensity_ = 0;
      somPwm_ = 0u;
      somEndSeconds_ = 0.0;
    } else if (intensity > 0) {
      somIntensity_ = intensity;
      somPwm_ = pwm;
      somEndSeconds_ = ev.hasEndTick
                           ? CrossDaysOrsParser::TickToSeconds(ev.endTick)
                           : CrossDaysOrsParser::TickToSeconds(ev.startTick);
      somActive_ = (somEnabled_ && somHardwareConnected_);
      somSuspendedByPause_ = (somActive_ && IsPaused());
    }
    return;
  }
  case OrsCommandKind::EndRoll:
    ++executedCounts_["EndRoll"];
    endRollActive_ = true;
    endRollEndSeconds_ = ev.hasEndTick
                             ? CrossDaysOrsParser::TickToSeconds(ev.endTick)
                             : durationSeconds_;
    if (!currentSceneAlreadyRead_) {
      skipBlockedByEndRoll_ = true;
      // CrossDays.exe 0x4125c0: once the current script key at +0x118 is
      // nonempty (+0x12c is its MSVCP71 wstring size), query GlobalFlag[key]
      // through HostVtable66 +0x18 and force speed index 0 through +0x74 when
      // the key is unread/absent. An active ORS scene always has this key.
      if (!state_.scriptLogicalPath.empty() &&
          unreadEndRollSpeedResetCallback_) {
        unreadEndRollSpeedResetCallback_();
      }
    }
    return;
  case OrsCommandKind::Next:
    ++executedCounts_["Next"];
    endRollActive_ = false;
    skipBlockedByEndRoll_ = false;
    somActive_ = false;
    somSuspendedByPause_ = false;
    if (transition_.kind == SceneTransitionKind::None) {
      transition_.kind = SceneTransitionKind::NextScene;
      transition_.atTick = ev.startTick;
      transition_.detail = "Scene reached [Next] boundary";
      if (persistence_ != nullptr)
        persistence_->OnSceneCompleted(state_.scriptLogicalPath, transition_);
    }
    return;
  case OrsCommandKind::Exit:
    ++executedCounts_["Exit"];
    endRollActive_ = false;
    skipBlockedByEndRoll_ = false;
    somActive_ = false;
    somSuspendedByPause_ = false;
    if (transition_.kind == SceneTransitionKind::None) {
      transition_.kind = SceneTransitionKind::ExitToTitle;
      transition_.atTick = ev.startTick;
      transition_.detail = "Scene reached [Exit] termination";
      if (persistence_ != nullptr)
        persistence_->OnSceneCompleted(state_.scriptLogicalPath, transition_);
    }
    return;
  case OrsCommandKind::Unknown:
    state_.unimplementedCommands.push_back(
        {ev.ordinal, ev.lineNumber, ev.startTick, ev.kind, ev.rawCommand,
         "Unknown ORS command preserved without silent execution"});
    ++unimplementedCounts_[ev.rawCommand];
    return;
  }
}

void CrossDaysScenePlayer::ProcessEventsAtCurrentPosition(
    Kotonoha::RendererRef renderer, bool fromExplicitSeek,
    bool synchronizeChoices, bool dispatchMediaEvents,
    bool backDoublePressArmed) {
  const double eps = 1e-6;
  const auto tick = StoryTickAtPosition(positionSeconds_);
  // Retail FUN_00411f80 dispatches the control queue first (0x419830 ->
  // 0x421520), then the media queue (0x419850 -> 0x4209c0), and only then the
  // frame/media update tail (0x419dd0 -> 0x41f1d0). The control dispatcher
  // explicitly handles [Next]/[Exit] and the SetSELECT choice branch;
  // 0x4209c0's media dispatcher explicitly handles PrintText/PlayBgm/
  // PlayMovie/CreateBG/MoveSom/EndRoll. Preserve those separate passes when a
  // frame catches up across multiple authored ticks: a later control event
  // can run before an earlier media event in the same frame.
  const auto isControlEvent = [](OrsCommandKind kind) noexcept {
    switch (kind) {
    case OrsCommandKind::SetSELECT:
    case OrsCommandKind::Next:
    case OrsCommandKind::Exit:
      return true;
    default:
      return false;
    }
  };
  const int dispatchPassCount = dispatchMediaEvents ? 2 : 1;
  for (int dispatchPass = 0; dispatchPass < dispatchPassCount; ++dispatchPass) {
    const bool controlPass = dispatchPass == 0;
    for (std::size_t i = 0u; i < script_.events.size(); ++i) {
      if (eventTriggered_[i])
        continue;
      const auto &ev = script_.events[i];
      if (!ev.hasStartTick || isControlEvent(ev.kind) != controlPass)
        continue;
      if (ev.kind == OrsCommandKind::SkipFRAME) {
        // SkipFRAME is a FilmEngine marker (+0x22c), not a record in either
        // retail +0x324/+0x328 dispatcher queue. Observe its own tick for
        // telemetry without allowing its future target to park media events.
        if (tick >= ev.startTick) {
          eventTriggered_[i] = true;
          TriggerEvent(ev, renderer, fromExplicitSeek);
        }
        continue;
      }
      // Retail's 0x4209c0 media queue does not start voices inline. It first
      // drains its media records, then retires one due voice (0x41f420), then
      // runs the voice-start/update tail (0x41e1d0/0x41edd0). Defer PlayVoice
      // so an old same-speaker null notification cannot erase a fresh bind.
      if (ev.kind == OrsCommandKind::PlayVoice)
        continue;
      const double startSec = CrossDaysOrsParser::TickToSeconds(ev.startTick);
      // Never mark a visual as consumed a fraction before its authored tick.
      // Keep the existing seconds tolerance for nonvisual commands.
      const bool due = (IsVisualTrigger(ev.kind) ||
                        ev.kind == OrsCommandKind::PlayVoice)
                           ? tick >= ev.startTick
                           : positionSeconds_ + eps >= startSec;
      if (!due) {
        // Retail keeps independent +0x324 (control) and +0x328 (media)
        // cursors over the same authored record array. Each dispatcher stops
        // at its first future record instead of searching ahead for a later
        // timestamp that happens to be due. Skipping ahead here lets an
        // out-of-order ORS record overtake its queue head and changes visible
        // dialogue/control timing. The other pass still runs independently.
        break;
      }
      if (controlPass && backDoublePressArmed &&
          ev.kind == OrsCommandKind::Next &&
          !(state_.activeChoice.active && !choiceDecided_ &&
            ev.rawFields.size() == 1u)) {
        // Retail 0x421520 advances its control cursor over [Next], but only
        // selects NextScript when host+0x3c8 (Back arm) is clear. Consuming the
        // control event must not end the scene or reset the media cursor. The
        // earlier host+0x3b8 decision-valid check takes precedence: a one-field
        // [Next] encountered during an undecided SetSELECT exits 0x421520 before
        // the +0x324 increment, even when Back is armed.
        eventTriggered_[i] = true;
        continue;
      }
      // Retail 0x421520's one-parameter [Next] branch exits the control
      // dispatcher at 0x421acd when host+0x3b8 (choice decision-valid) is
      // clear. It does NOT increment control cursor +0x324. Keep this event
      // pending and stop only the control pass; the caller still invokes the
      // independent media dispatcher 0x4209c0 (+0x328), which may process due
      // PrintText/EndRoll/MoveSom/etc. Later control records stay pending too.
      if (controlPass && ev.kind == OrsCommandKind::Next &&
          state_.activeChoice.active && !choiceDecided_ &&
          ev.rawFields.size() == 1u) {
        break;
      }
      // Route completion must not precede the interactive choice decision.
      if (synchronizeChoices && state_.activeChoice.active && !choiceDecided_ &&
          ev.kind == OrsCommandKind::SetSELECT) {
        // The controller poll may already have activated this SetSELECT before
        // the control pass. Avoid retriggering the same prompt; unlike [Next],
        // this event does not use the +0x3b8 early-return path.
        eventTriggered_[i] = true;
        continue;
      }
      eventTriggered_[i] = true;
      TriggerEvent(ev, renderer, fromExplicitSeek);
    }
  }
}

void CrossDaysScenePlayer::ProcessVoiceEventsAtCurrentPosition(
    Kotonoha::RendererRef renderer, bool fromExplicitSeek) {
  const auto tick = StoryTickAtPosition(positionSeconds_);
  for (std::size_t i = 0u; i < script_.events.size(); ++i) {
    if (eventTriggered_[i])
      continue;
    const auto &ev = script_.events[i];
    if (ev.kind != OrsCommandKind::PlayVoice || !ev.hasStartTick ||
        tick < ev.startTick)
      continue;
    eventTriggered_[i] = true;
    TriggerVoice(ev, renderer, fromExplicitSeek);
  }
}

void CrossDaysScenePlayer::UpdateMediaAtCurrentPosition(
    Kotonoha::RendererRef renderer, bool expireChoice) {
  const auto tick = StoryTickAtPosition(positionSeconds_);
  const bool atNext = transition_.kind == SceneTransitionKind::NextScene;

  // 1. All sprites retire independently at their exclusive authored end.
  // Original movie draw at 0x426d6c skips a missing texture; an earlier
  // still-live movie continues decoding rather than being reopened or held
  // past its end. Only exact Next retains a separate outgoing compositor.
  renderedVisualKeys_.clear();
  for (auto it = visualSlots_.begin(); it != visualSlots_.end();) {
    auto &slot = it->second;
    if (tick >= slot.endTick) {
      if (atNext && slot.endTick == transition_.atTick && slot.Drawable()) {
        if (slot.movie)
          slot.movie->setPaused(true);
        nextBoundaryVisuals_.insert(visualSlots_.extract(it++));
      } else {
        if (slot.movie)
          slot.movie->stop();
        it = visualSlots_.erase(it);
      }
      continue;
    }
    if (slot.movie) {
      const double start = CrossDaysOrsParser::TickToSeconds(slot.startTick);
      const double end = CrossDaysOrsParser::TickToSeconds(slot.endTick);
      const double clampedLocal = std::clamp(
          positionSeconds_ - start, slot.minMoviePosition,
          std::max(slot.minMoviePosition, end - start));
      slot.movie->update(renderer, clampedLocal);
    }
    ++it;
  }
  if (HasDrawableVisual(visualSlots_))
    StopVisuals(handoffVisuals_);

  // 2. BGM runs SELF-TIMED (zero backward seeks across frame stalls or scene
  // boundaries!). Honors explicit mid-scene end-tick boundaries when a track
  // ends well before [Next] (e.g. 01-00-A02 sdbgm03 ending at 155.0s before
  // cdbgm16 starts at 159.625s).
  if (bgm_.player && bgm_.player->isOpen()) {
    const bool endsBeforeSceneNext =
        bgm_.hasEndLimit && (durationSeconds_ - bgm_.endSeconds > 0.25) &&
        (positionSeconds_ >= bgm_.endSeconds + 1e-3);
    if (endsBeforeSceneNext) {
      StopCountedAudioPlayer(*bgm_.player, &bgm_.correctionBaseline);
      bgm_ = {};
    } else {
      if (bgm_.seekOffsetSeconds > 0.0) {
        UpdateCountedAudioPlayer(*bgm_.player, renderer,
            bgm_.seekOffsetSeconds + bgm_.player->elapsed(),
            &bgm_.correctionBaseline);
      } else {
        UpdateCountedAudioPlayer(*bgm_.player, renderer,
            bgm_.player->elapsed(), &bgm_.correctionBaseline);
      }
      const double nowElapsed = bgm_.seekOffsetSeconds + bgm_.player->elapsed();
      if (nowElapsed + 0.05 < bgm_.lastElapsedSeconds) {
        ++unexpectedBackwardAudioRegressions_;
      }
      bgm_.lastElapsedSeconds = nowElapsed;

      // Seamless _INT -> _LOOP handoff (and looping _LOOP on finish) without
      // resetting bgm_.instanceId for same-track continuity.
      if (bgm_.player->finished() && !bgm_.loopAssetId.empty()) {
        try {
          StopCountedAudioPlayer(*bgm_.player, &bgm_.correctionBaseline);
          if (auto prepared = TakePreparedMedia(bgm_.loopAssetId)) {
            bgm_.player->adoptPreparedInput(std::move(prepared), "bgm");
          } else {
            bgm_.player->open(*assets_, bgm_.loopAssetId, true, "bgm");
          }
          bgm_.player->setBufferSeconds(2.0);
          bgm_.player->setPlaybackRate(std::min(playbackRate_, 2.0));
          bgm_.player->setPaused(IsPaused() || speedAudioMuted_);
          bgm_.playingIntro = false;
          bgm_.playingLoop = true;
          bgm_.startSeconds = positionSeconds_;
          bgm_.seekOffsetSeconds = 0.0;
          UpdateCountedAudioPlayer(*bgm_.player, renderer, bgm_.player->elapsed(),
                                   &bgm_.correctionBaseline);
          bgm_.lastElapsedSeconds = bgm_.player->elapsed();
        } catch (const std::exception &) {
          StopCountedAudioPlayer(*bgm_.player, &bgm_.correctionBaseline);
        }
      }
    }
  }

  // 3. PCM playback is self-timed, independent of the authored voice object.
  // EOF/decoder closure releases only PCM resources. Keep the logical slot
  // and ABC envelope until EraseFirstDueVoice sends the authored null.
  for (auto &slot : activeVoices_) {
    if (!slot.player)
      continue;
    if (!slot.player->isOpen()) {
      DrainCountedAudioPlayer(*slot.player);
      slot.player.reset();
      continue;
    }
    if (slot.seekOffsetSeconds > 0.0) {
      UpdateCountedAudioPlayer(*slot.player, renderer,
                              slot.seekOffsetSeconds + slot.player->elapsed());
    } else {
      UpdateCountedAudioPlayer(*slot.player, renderer, slot.player->elapsed());
    }
    if (!slot.player->isOpen()) {
      // update() can tear down a failed decoder; do not interpret its reset
      // media clock as a backwards correction or as an authored erasure.
      slot.player.reset();
      continue;
    }
    const double nowElapsed = slot.seekOffsetSeconds + slot.player->elapsed();
    if (nowElapsed + 0.05 < slot.lastElapsedSeconds) {
      ++unexpectedBackwardAudioRegressions_;
    }
    slot.lastElapsedSeconds = nowElapsed;
    if (slot.player->finished()) {
      StopCountedAudioPlayer(*slot.player);
      slot.player.reset();
    }
  }

  // 4. Concurrent SE slots run SELF-TIMED (up to 8 channels per FUN_0041e1d0),
  // but their authored endTick is an unconditional lifetime bound: retail
  // 0x4209c0 calls FUN_0041e280 every frame, which checks all eight slots via
  // FUN_00422f80 and stops/releases each due slot through FUN_0041e220.
  for (auto it = seSlots_.begin(); it != seSlots_.end();) {
    auto &slot = it->second;
    if (!slot.player || !slot.player->isOpen()) {
      if (slot.player)
        DrainCountedAudioPlayer(*slot.player);
      it = seSlots_.erase(it);
      continue;
    }
    if (tick >= slot.voiceEndTick) {
      StopCountedAudioPlayer(*slot.player);
      it = seSlots_.erase(it);
      continue;
    }
    if (slot.seekOffsetSeconds > 0.0) {
      UpdateCountedAudioPlayer(*slot.player, renderer,
                              slot.seekOffsetSeconds + slot.player->elapsed());
    } else {
      UpdateCountedAudioPlayer(*slot.player, renderer, slot.player->elapsed());
    }
    const double nowElapsed = slot.seekOffsetSeconds + slot.player->elapsed();
    if (nowElapsed + 0.05 < slot.lastElapsedSeconds) {
      ++unexpectedBackwardAudioRegressions_;
    }
    slot.lastElapsedSeconds = nowElapsed;
    if (slot.player->finished()) {
      StopCountedAudioPlayer(*slot.player);
      it = seSlots_.erase(it);
    } else {
      ++it;
    }
  }

  // 5. Optional standalone BackLog voice preview.
  if (standaloneVoicePlayer_ && standaloneVoicePlayer_->isOpen()) {
    standaloneVoicePlayer_->update(renderer);
    if (standaloneVoicePlayer_->finished()) {
      standaloneVoicePlayer_->stop();
    }
  }

  // Expire active choice prompt once scene passes SetSELECT endTick -> timeout!
  if (expireChoice && state_.activeChoice.active &&
      positionSeconds_ >=
          CrossDaysOrsParser::TickToSeconds(state_.activeChoice.endTick)) {
    state_.activeChoice.active = false;
    if (!choiceDecided_ && state_.activeChoice.selectedIndex < 0) {
      choiceTimedOut_ = true;
    }
  }

  // Expire EndRoll window at endRollEndSeconds_ (matches FUN_004209c0 +0x3bc).
  if (endRollActive_ && positionSeconds_ >= endRollEndSeconds_) {
    endRollActive_ = false;
    skipBlockedByEndRoll_ = false;
  }

  // Expire SomCon pulse at somEndSeconds_ (matches FUN_004140a0 _SomStop_0).
  if (somActive_ && positionSeconds_ >= somEndSeconds_) {
    somActive_ = false;
    somSuspendedByPause_ = false;
    somIntensity_ = 0;
    somPwm_ = 0u;
  }

  // Synchronize subtitles to exact master clock; fades use the integer tick.
  subtitles_.setPosition(positionSeconds_);

  state_.currentTick = tick;
  state_.currentSeconds = positionSeconds_;

  // A6-R6-P0.4: Advance original CrossDays.exe ImageChar ABC mouth state
  // machine (FUN_004247f0 + FUN_004240e0: 24-Hz tick, %3 phase, <12.0x gate).
  for (auto &[key, slot] : visualSlots_)
    if (slot.background)
      slot.background->Update(static_cast<std::int64_t>(tick), IsPaused(),
                              playbackRate_);

  // Release outgoing visual handoff if the incoming scene's fade is opaque.
  if (NarrativeFadeAlpha() >= 0.99f)
    StopVisuals(handoffVisuals_);

  const double subDrift =
      std::abs(subtitles_.getPosition() - positionSeconds_);
  maxSubtitleDriftSeconds_ = std::max(maxSubtitleDriftSeconds_, subDrift);
}

double CrossDaysScenePlayer::Advance(Kotonoha::RendererRef renderer,
                                   double deltaSeconds,
                                   bool synchronizeChoices,
                                   bool advanceWhilePaused,
                                   bool clampAtUpcomingChoice,
                                   bool suppressChoiceTimeout,
                                   int choiceDecisionOverride,
                                   bool dispatchMediaEvents,
                                   bool updateMediaObjects,
                                   bool backDoublePressArmed) {
  if (!loaded_ || (IsPaused() && !advanceWhilePaused) || IsFinished())
    return 0.0;
  if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0)
    return 0.0;

  const double initialPosition = positionSeconds_;
  const double initialRate = playbackRate_;
  double target = positionSeconds_ + deltaSeconds * playbackRate_;
  const bool managed = synchronizeChoices && !choicesSuppressed_;
  const bool alreadyActive = state_.activeChoice.active;
  double deadline = 0.0;
  if (managed && alreadyActive) {
    // FUN_00419b20: timeout when currentTick + 1 >= endTick.
    const auto end = state_.activeChoice.endTick;
    deadline = CrossDaysOrsParser::TickToSeconds(end > 0 ? end - 1 : 0);
    if (!suppressChoiceTimeout)
      target = std::min(target, std::max(positionSeconds_, deadline));
  } else if (managed && clampAtUpcomingChoice) {
    for (std::size_t i = 0; i < script_.events.size(); ++i) {
      const auto &ev = script_.events[i];
      if (!eventTriggered_[i] && ev.hasStartTick &&
          ev.kind == OrsCommandKind::SetSELECT) {
        const double start = CrossDaysOrsParser::TickToSeconds(ev.startTick);
        target = std::min(target, std::max(positionSeconds_, start));
      }
    }
  }
  positionSeconds_ = target;
  const auto currentTick = StoryTickAtPosition(positionSeconds_);
  // The narrative clock and subtitle position advance independently of the
  // optional retail media/update passes in FUN_00411f80(param=0).
  state_.currentTick = currentTick;
  state_.currentSeconds = positionSeconds_;
  subtitles_.setPosition(positionSeconds_);
  // Retail calls the choice controller before the ORS event dispatcher on
  // every frame (0x414b20 -> 0x419b20 -> 0x419850). For a timeline jump that
  // intentionally crosses a choice start, perform that one controller poll
  // first; the later ORS pass then consumes [Next] without committing while
  // the decision-valid flag is still clear. Activation and timeout remain
  // mutually exclusive in this invocation, preserving the retail poll grace.
  if (managed && !alreadyActive && !clampAtUpcomingChoice) {
    const auto tick = StoryTickAtPosition(positionSeconds_);
    for (std::size_t i = 0u; i < script_.events.size(); ++i) {
      const auto &ev = script_.events[i];
      if (!eventTriggered_[i] && ev.kind == OrsCommandKind::SetSELECT &&
          ev.hasStartTick && ev.startTick <= tick) {
        eventTriggered_[i] = true;
        TriggerChoice(ev);
        break;
      }
    }
  }
  if (choiceDecisionOverride != kNoSuperSkipChoiceOverride) {
    if (state_.activeChoice.active) {
      (void)RecordChoiceDecision(choiceDecisionOverride);
    } else if (choiceDecisionOverride == -1) {
      // AUTO's rand()%(count+1)-1 may legitimately return -1 even when the
      // choice UI was skipped/cleaned before dispatch. Preserve the valid
      // decision bit so a due [Next] can consume the default branch.
      choiceDecided_ = true;
      recordedChoiceIndex_ = -1;
      choiceTimedOut_ = false;
    }
  }
  ProcessEventsAtCurrentPosition(renderer, false, managed,
                                 dispatchMediaEvents, backDoublePressArmed);
  // Original activation and timeout are mutually exclusive branches of one
  // invocation. Keep a newly activated prompt alive for the runtime, even
  // after a long/accelerated frame, and finalize before a later Next/Exit.
  if (managed && alreadyActive && !suppressChoiceTimeout &&
      positionSeconds_ + 1e-9 >= deadline) {
    state_.activeChoice.active = false;
    if (!choiceDecided_ && state_.activeChoice.selectedIndex < 0)
      choiceTimedOut_ = true;
  }
  if (updateMediaObjects) {
    // Retail 0x419dd0 -> 0x41f1d0 runs after the media queue, not before it.
    EraseFirstDueVoice(currentTick);
    if (dispatchMediaEvents)
      ProcessVoiceEventsAtCurrentPosition(renderer, false);
    UpdateMediaAtCurrentPosition(renderer, !managed);
    ScheduleUpcomingMediaPrefetch();
  }
  return std::clamp((target - initialPosition) / initialRate, 0.0,
                    deltaSeconds);
}

void CrossDaysScenePlayer::Seek(Kotonoha::RendererRef renderer,
                                double targetSeconds) {
  if (!loaded_ || !std::isfinite(targetSeconds))
    return;
  targetSeconds = std::clamp(targetSeconds, 0.0, std::max(durationSeconds_, 0.0));

  // Cancel obsolete prefetches before resetting scene playback state.
  CancelPendingPrefetches();

  // Reset per-scene transient media & triggers cleanly, then replay active
  // intervals covering targetSeconds deterministically.
  StopVisuals(visualSlots_);
  StopVisuals(handoffVisuals_);
  StopVisuals(nextBoundaryVisuals_);
  renderedVisualKeys_.clear();
  abcMouth_.Reset();
  StopSceneAudio(false);
  ResetAudioCorrectionEpoch();
  // Exact CrossDays.exe FUN_00412e10 / FUN_00416fa0: manual seek/rewind stops
  // any active SomCon pulse before replaying overlapping events at target.
  somActive_ = false;
  somSuspendedByPause_ = false;
  somIntensity_ = 0;
  somPwm_ = 0u;
  somEndSeconds_ = 0.0;
  state_.activeChoice = {};
  ++sceneLoadGeneration_;
  choiceDecided_ = false;
  recordedChoiceIndex_ = -1;
  choiceTimedOut_ = false;
  transition_ = {};
  eventTriggered_.assign(script_.events.size(), false);
  positionSeconds_ = targetSeconds;

  const double eps = 1e-6;
  const auto tick = StoryTickAtPosition(targetSeconds);
  for (std::size_t i = 0u; i < script_.events.size(); ++i) {
    const auto &ev = script_.events[i];
    if (!ev.hasStartTick)
      continue;
    const double startSec = CrossDaysOrsParser::TickToSeconds(ev.startTick);
    const double endSec =
        ev.hasEndTick ? CrossDaysOrsParser::TickToSeconds(ev.endTick)
                      : startSec;
    if ((IsVisualTrigger(ev.kind) || ev.kind == OrsCommandKind::PlayVoice)
                                 ? tick < ev.startTick
                                 : startSec > targetSeconds + eps)
      continue;
    eventTriggered_[i] = true;

    const bool overlaps = ev.kind == OrsCommandKind::PlayVoice
                              ? tick < ev.endTick
                              : targetSeconds < endSec + eps;
    if (ev.kind == OrsCommandKind::CreateBG ||
        ev.kind == OrsCommandKind::PlayBgm ||
        ev.kind == OrsCommandKind::Next || ev.kind == OrsCommandKind::Exit ||
        overlaps) {
      TriggerEvent(ev, renderer, true);
    }
  }

  UpdateMediaAtCurrentPosition(renderer);
  for (auto &[key, slot] : visualSlots_) {
    if (!slot.background)
      continue;
    slot.background->ResetEvaluationTick(static_cast<std::int64_t>(state_.currentTick));
    slot.background->Update(static_cast<std::int64_t>(state_.currentTick),
                            IsPaused(), playbackRate_);
  }
}

bool CrossDaysScenePlayer::RecordChoiceDecision(int choiceIndex) {
  if (!loaded_ || choiceDecided_)
    return false;
  const int n = static_cast<int>(state_.activeChoice.displayOptions.size());
  if (choiceIndex < -1 || choiceIndex >= n)
    return false;
  // Exact CrossDays.exe FUN_0041e350 + FUN_00419ad0: record decision (-1, 0, 1),
  // cancel speculative prefetch, and let the scene continue cleanly to [Next]!
  CancelPendingPrefetches();
  choiceDecided_ = true;
  recordedChoiceIndex_ = choiceIndex;
  state_.activeChoice.selectedIndex = choiceIndex;
  state_.activeChoice.active = false;
  return true;
}

bool CrossDaysScenePlayer::SelectChoice(int choiceIndex) {
  if (!loaded_ || !state_.activeChoice.active)
    return false;
  if (choiceIndex < 0 ||
      static_cast<std::size_t>(choiceIndex) >=
          state_.activeChoice.displayOptions.size()) {
    return false;
  }
  // Choice changes the upcoming route branch: cancel any speculative prefetch!
  CancelPendingPrefetches();

  state_.activeChoice.selectedIndex = choiceIndex;
  state_.activeChoice.active = false;
  transition_.kind = SceneTransitionKind::ChoiceSelected;
  transition_.atTick = state_.currentTick;
  transition_.selectedChoiceIndex = choiceIndex;
  transition_.selectedChoiceText =
      state_.activeChoice.displayOptions[static_cast<std::size_t>(choiceIndex)];
  transition_.detail = "User/QA selected SetSELECT option " +
                       std::to_string(choiceIndex) +
                       " (KTRF route transition deferred)";
  if (persistence_ != nullptr)
    persistence_->OnSceneCompleted(state_.scriptLogicalPath, transition_);
  return true;
}

float CrossDaysScenePlayer::NarrativeFadeAlpha() const noexcept {
  if (!loaded_)
    return 0.0f;
  float uncovered = 1.0f;
  for (const auto &ev : script_.events) {
    SDL_Color color{};
    if (FadeColorAtTick(ev, state_.currentTick, color))
      uncovered *= 1.0f - color.a / 255.0f;
  }
  return 1.0f - uncovered;
}

void CrossDaysScenePlayer::RenderNarrativeFades(
    Kotonoha::RendererRef renderer) const {
  if (!loaded_)
    return;
  SDL_Rect viewport{};
  SDL_GetRenderViewport(&renderer, &viewport);
  const SDL_FRect area{0, 0, static_cast<float>(viewport.w),
                       static_cast<float>(viewport.h)};
  SDL_BlendMode previous{};
  SDL_Color previousColor{};
  SDL_GetRenderDrawBlendMode(&renderer, &previous);
  SDL_GetRenderDrawColor(&renderer, &previousColor.r, &previousColor.g,
                         &previousColor.b, &previousColor.a);
  SDL_SetRenderDrawBlendMode(&renderer, SDL_BLENDMODE_BLEND);
  for (const auto &ev : script_.events) {
    SDL_Color color{};
    if (FadeColorAtTick(ev, state_.currentTick, color)) {
      SDL_SetRenderDrawColor(&renderer, color.r, color.g, color.b, color.a);
      SDL_RenderFillRect(&renderer, &area);
    }
  }
  SDL_SetRenderDrawColor(&renderer, previousColor.r, previousColor.g,
                         previousColor.b, previousColor.a);
  SDL_SetRenderDrawBlendMode(&renderer, previous);
}

void CrossDaysScenePlayer::Render(Kotonoha::RendererRef renderer, float scale) {
  const SDL_FRect full{0.0f, 0.0f, 1280.0f, 720.0f};
  SDL_SetRenderDrawBlendMode(&renderer, SDL_BLENDMODE_NONE);
  SDL_SetRenderDrawColor(&renderer, 0, 0, 0, 255);
  SDL_RenderClear(&renderer);

  bool hasBg = false;
  bool hasVideoFrame = false;
  bool hasHandoffVisual = false;

  // Original 0x41cec0 traverses the name tree, queues priority +0xb8;
  // 0x40b670 inserts equal keys after earlier entries, 0x40aeb0 draws
  // in ascending priority order. BG and movie share priority 1000, so
  // the BGS%d lexical map is their actual order (not latest-ORS-wins).
  renderedVisualKeys_.clear();
  const auto draw = [&](VisualSlots &slots, bool handoff) {
    for (auto &[key, slot] : slots) {
      bool drawn = false;
      if (slot.background && assets_) {
        try {
          slot.background->RenderBackground(renderer, *assets_, slot.assetId,
                                            full, engine_.GetUpscaler());
          drawn = true;
          if (!handoff)
            hasBg = true;
        } catch (const std::exception &) {
          // An unavailable texture must not erase another live sprite.
        }
      } else if (slot.movie && slot.movie->hasVideoFrame()) {
        slot.movie->render(renderer, full, &engine_.GetUpscaler(), false);
        drawn = true;
        if (!handoff)
          hasVideoFrame = true;
      }
      if (drawn) {
        if (handoff)
          hasHandoffVisual = true;
        else
          renderedVisualKeys_.push_back(key);
      }
    }
  };
  draw(visualSlots_, false);

  // A6-R7 outgoing scene fallback, never an expired mid-scene sprite.
  if (!hasBg && !hasVideoFrame) {
    draw(HasDrawableVisual(nextBoundaryVisuals_) ? nextBoundaryVisuals_
                                                : handoffVisuals_, true);
  }

  // 3. Original timed BlackFade/WhiteFade sprites, above gameplay only.
  RenderNarrativeFades(renderer);

  // 4. Custom ASS/libass subtitles ALWAYS composited cleanly above fades
  // (REQ-004, zero FONTDATA.DAT dependency).
  if (subtitlesVisible_)
    subtitles_.render(renderer, scale);

  // Record bounded transition continuity telemetry for P0.3 verification.
  const float fAlpha = NarrativeFadeAlpha();
  const bool expectsVisual = std::any_of(
      script_.events.begin(), script_.events.end(), [&](const auto &ev) {
        return TimedVisualActiveAtTick(ev, state_.currentTick);
      });
  const bool unintendedBlack =
      loaded_ && expectsVisual && !hasBg && !hasVideoFrame &&
      !hasHandoffVisual && fAlpha < 0.95f;
  if (unintendedBlack) {
    ++unintendedBlackFrameCount_;
  }
  if (transitionFrameHistory_.size() < 2048u) {
    transitionFrameHistory_.push_back(SceneTransitionFrameRecord{
        sceneLoadGeneration_, state_.scriptLogicalPath, positionSeconds_, hasBg,
        hasVideoFrame, hasHandoffVisual, fAlpha, unintendedBlack});
  }
}

std::vector<std::string> CrossDaysScenePlayer::ActiveVoiceAssetIds() const {
  std::vector<std::string> out;
  for (const auto &slot : activeVoices_) {
    if (slot.player && slot.player->isOpen() && !slot.player->finished()) {
      out.push_back(slot.assetId);
    }
  }
  return out;
}

SceneSyncTelemetry CrossDaysScenePlayer::SnapshotTelemetry() const {
  SceneSyncTelemetry t;
  t.positionSeconds = positionSeconds_;
  t.masterTick24Fps = state_.currentTick;
  t.exactTickSeconds = CrossDaysOrsParser::TickToSeconds(state_.currentTick);
  t.subtitlePositionSeconds = subtitles_.getPosition();
  t.maxSubtitleDriftSeconds = maxSubtitleDriftSeconds_;
  t.playbackRate = playbackRate_;
  t.audioMutedBySpeed = speedAudioMuted_;
  for (const auto &[key, slot] : visualSlots_) {
    t.activeVisualKeys.push_back(key);
    t.bgActive |= bool(slot.background);
    if (slot.movie) {
      ++t.activeMovieCount;
      t.videoActive = true;
      t.videoHasFrame |= slot.movie->hasVideoFrame();
      t.videoDurationSeconds = slot.movie->duration();
    }
  }
  t.renderedVisualKeys = renderedVisualKeys_;
  t.bgmActive = bgm_.player && bgm_.player->isOpen();
  t.bgmUsingLoop = bgm_.playingLoop;
  t.activeBgmKey = bgm_.logicalKey;
  t.bgmInstanceId = bgm_.instanceId;
  t.bgmElapsedSeconds =
      (bgm_.player && bgm_.player->isOpen()) ? bgm_.player->elapsed() : 0.0;

  int corrections = retiredAudioCorrections_;
  if (bgm_.player && bgm_.player->isOpen())
    corrections += std::max(0, bgm_.player->audioCorrections() -
                                  bgm_.correctionBaseline);

  t.authoredVoiceCount = activeVoices_.size();
  for (const auto &slot : activeVoices_) {
    if (slot.player && slot.player->isOpen()) {
      if (!slot.player->finished())
        ++t.activeVoiceCount;
      corrections += slot.player->audioCorrections();
    }
  }
  t.voiceActive = (t.activeVoiceCount > 0u);
  t.peakConcurrentVoices = peakConcurrentVoices_;

  for (const auto &[ch, slot] : seSlots_) {
    if (slot.player && slot.player->isOpen()) {
      if (!slot.player->finished())
        ++t.activeSeChannels;
      corrections += slot.player->audioCorrections();
    }
  }
  t.peakConcurrentSeChannels = peakConcurrentSeChannels_;
  t.totalAudioCorrections = corrections;
  t.unexpectedBackwardAudioRegressions = unexpectedBackwardAudioRegressions_;
  t.prefetchedMediaHits = prefetchedMediaHits_;
  {
    // Safe read without locking non-const mutex: snapshot via const_cast mutex.
    auto &mtx = const_cast<std::mutex &>(prefetch_.mutex);
    std::lock_guard<std::mutex> lock(mtx);
    t.prefetchedMediaCanceled = prefetch_.canceledCount;
  }

  t.fadeAlpha = NarrativeFadeAlpha();
  t.choiceActive = state_.activeChoice.active;
  t.choiceTimedOut = choiceTimedOut_;
  t.somActive = somActive_ && !somSuspendedByPause_;
  t.somSuspendedByPause = somSuspendedByPause_;
  t.somIntensity = somIntensity_;
  t.somPwm = somPwm_;
  t.endRollActive = endRollActive_;
  t.skipBlockedByEndRoll = skipBlockedByEndRoll_;

  const auto currentTexts = subtitles_.currentCueTexts();
  if (!currentTexts.empty())
    t.activeSubtitleText = currentTexts.front();
  for (const auto &cue : subtitles_.BoundCues()) {
    if (cue.startSeconds <= positionSeconds_ &&
        positionSeconds_ < cue.endSeconds) {
      t.activeCanonicalSpeakerId = cue.canonicalSpeakerId;
      t.activeAssStyle = cue.canonicalAssStyle;
      break;
    }
  }
  t.executedCommandCounts = executedCounts_;
  t.unimplementedCommandCounts = unimplementedCounts_;
  t.mediaErrorCount = state_.mediaErrors.size();
  t.transitionKind = transition_.kind;
  t.hasVisualHandoff = HasDrawableVisual(handoffVisuals_) ||
                       HasDrawableVisual(nextBoundaryVisuals_);
  t.unintendedBlackFrameCount = unintendedBlackFrameCount_;
  t.abcMouth = AbcMouth().SnapshotTelemetry(playbackRate_);
  return t;
}

} // namespace CrossDays
