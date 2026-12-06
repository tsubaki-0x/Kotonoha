#pragma once

#include <CrossDays/CrossDaysAbcMouth.hpp>
#include <CrossDays/CrossDaysAssetProvider.hpp>
#include <CrossDays/CrossDaysLocalization.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysSceneContracts.hpp>
#include <CrossDays/CrossDaysSpeakerRegistry.hpp>
#include <CrossDays/CrossDaysSubtitleController.hpp>

#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/SDL.hpp>
#include <Kotonoha/media/MediaPlayer.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace CrossDays {

struct SceneSyncTelemetry {
  double positionSeconds = 0.0;
  Kotonoha_SceneTick masterTick24Fps = 0;
  double exactTickSeconds = 0.0;
  double subtitlePositionSeconds = 0.0;
  double maxSubtitleDriftSeconds = 0.0;
  double playbackRate = 1.0;
  bool audioMutedBySpeed = false;
  bool videoActive = false;
  bool videoHasFrame = false;
  double videoDurationSeconds = -1.0;
  bool bgActive = false;
  // A6-R23: live and actually drawn priority-1000 sprite keys, in draw order.
  std::vector<std::string> activeVisualKeys;
  std::vector<std::string> renderedVisualKeys;
  std::size_t activeMovieCount = 0u;
  bool bgmActive = false;
  bool bgmUsingLoop = false;
  std::string activeBgmKey;
  std::uint64_t bgmInstanceId = 0u;
  double bgmElapsedSeconds = 0.0;
  bool voiceActive = false;
  std::size_t activeVoiceCount = 0u;
  // Authored voice objects awaiting Erase_Voice, including PCM already at EOF.
  std::size_t authoredVoiceCount = 0u;
  std::size_t peakConcurrentVoices = 0u;
  std::size_t activeSeChannels = 0u;
  std::size_t peakConcurrentSeChannels = 0u;
  // Cumulative BGM/voice/SE repairs in this load/seek generation, including
  // retired streams; a preserved BGM starts each generation at its baseline.
  int totalAudioCorrections = 0;
  std::size_t unexpectedBackwardAudioRegressions = 0u;
  std::size_t prefetchedMediaHits = 0u;
  std::size_t prefetchedMediaCanceled = 0u;
  float fadeAlpha = 0.0f;
  bool choiceActive = false;
  bool choiceTimedOut = false;
  bool somActive = false;
  bool somSuspendedByPause = false;
  int somIntensity = 0;
  std::uint8_t somPwm = 0u;
  bool endRollActive = false;
  bool skipBlockedByEndRoll = false;
  std::string activeSubtitleText;
  std::string activeCanonicalSpeakerId;
  std::string activeAssStyle;
  std::map<std::string, std::size_t> executedCommandCounts;
  std::map<std::string, std::size_t> unimplementedCommandCounts;
  std::size_t mediaErrorCount = 0;
  SceneTransitionKind transitionKind = SceneTransitionKind::None;
  // A6-R6-P0.3: Scene-transition visual continuity telemetry.
  bool hasVisualHandoff = false;
  std::uint64_t unintendedBlackFrameCount = 0u;
  // A6-R6-P0.4: Original CrossDays.exe ImageChar ABC mouth telemetry.
  AbcMouthTelemetry abcMouth;
};

struct SceneTransitionFrameRecord {
  std::uint64_t sceneLoadGeneration = 0u;
  std::string scriptPath;
  double positionSeconds = 0.0;
  bool hasBg = false;
  bool hasVideoFrame = false;
  bool hasHandoffVisual = false;
  float fadeAlpha = 0.0f;
  bool unintendedBlackFrame = false;
};

// Isolated Cross Days audiovisual scene player (A4-M3A / A4-M5B / A5-C).
// Strictly reuses Kotonoha's generic lib/ media and rendering stack:
//  - Kotonoha::MediaPlayer (FFmpeg custom AVIO + prepareInput/adoptPreparedInput
//    + self-timed audio playback during Advance so frame stalls never trigger
//    backward Ogg/Vorbis seeks or speech repetition)
//  - Kotonoha::AudioMixer (independent bgm / voice / se channels)
//  - Original tick-bound BlackFade / WhiteFade overlays
//  - CrossDaysSubtitleController (Kotonoha::SubtitleScene + libass + styles.ass)
//  - CrossDaysAssetProvider::texture() (CreateBG PNGs)
//
// Original CrossDays.exe contracts reproduced in A5-C:
//  - FUN_00418330: same-BGM continuity across scenes without restart or seek,
//    updating only the stop endTick (FUN_00423000).
//  - FUN_0041edd0 + FUN_004298d0/00429840: concurrent voice list (linked list)
//    with one-shot fire-and-play DirectSound semantics and _GetMenVoice_0 gate.
//  - FUN_0041e1d0: up to 8 concurrent SE channels with per-channel replacement.
//  - FUN_00417510 + FUN_00411c00: bounded async prefetch of upcoming media and
//    next ORS script, cancelled safely on choice/Back/Load/Stop/shutdown.
class CrossDaysScenePlayer final {
public:
  struct PreparedScene {
    std::string resolvedPath;
    OrsScript script;
  };

  CrossDaysScenePlayer(Kotonoha::Engine &engine,
                       std::shared_ptr<Kotonoha::AssetProvider> assets,
                       const CrossDaysSpeakerRegistry &speakers,
                       const CrossDaysLocalization *localization = nullptr,
                       CrossDaysPersistenceBoundary *persistence = nullptr);
  ~CrossDaysScenePlayer();

  CrossDaysScenePlayer(const CrossDaysScenePlayer &) = delete;
  CrossDaysScenePlayer &operator=(const CrossDaysScenePlayer &) = delete;

  // Loads an ORS scene by logical path inside the AssetProvider (e.g.
  // "Script/01/01-00-A00.ORS") in read-only mode.
  // preserveBgm=true preserves continuous BGM across forward [Next] boundaries;
  // preserveBgm=false stops BGM cleanly (NewGame, Load, Back, Title, Replay).
  bool LoadSceneFromProvider(std::string_view scriptLogicalPath,
                             std::string *errorOut = nullptr,
                             bool preserveBgm = true);

  // Read and parse an ORS without changing the active scene, media, pause state
  // or persistence callbacks. Save/Load uses this before committing KTRF state.
  bool PrepareSceneFromProvider(std::string_view scriptLogicalPath,
                                PreparedScene *prepared,
                                std::string *errorOut = nullptr) const;
  bool CommitPreparedScene(PreparedScene prepared,
                           std::string *errorOut = nullptr,
                           bool preserveBgm = false);

  // Loads an already-parsed OrsScript (useful for synthetic fixtures).
  bool LoadParsedScript(std::string scriptLogicalPath, OrsScript script,
                        std::string *errorOut = nullptr,
                        bool preserveBgm = true);

  // Bounded CPU/I/O-only background prefetch of a future ORS script (and its
  // opening movie/audio) without touching SDL renderer or AudioMixer.
  // Safe to cancel at any time (choice change, Back, Load, shutdown).
  void PrefetchNextSceneAsync(std::string_view scriptLogicalPath);
  void CancelPendingPrefetches();

  // Resolves an ORS resource reference to an actual logical ID in assets_
  // (case-insensitive, trying exact name and command-specific extensions).
  std::string ResolveMediaAssetId(
      std::string_view rawPath,
      const std::vector<std::string> &extensions) const;

  // Stops scene media cleanly. If preserveBgm is true, keeps BGM channel
  // playing uninterrupted across forward scene transitions.
  void Stop(bool preserveBgm = false);

  // Exact CrossDays.exe refcounted Pause/Resume contract (DAT_0048c984+0x178,
  // FUN_00411cb0 / FUN_00411d30 + manual flag +0x174 FUN_004135d0 / 0x413640):
  // Independent pause holds (Manual, ModalOverlay, FocusLoss) compose so
  // closing Options or regaining focus NEVER prematurely unpauses Manual pause.
  enum class PauseReason : std::uint8_t {
    Manual = 1u << 0,
    ModalOverlay = 1u << 1,
    FocusLoss = 1u << 2,
    EngineDebug = 1u << 3,
  };

  void AcquirePauseHold(PauseReason reason);
  void ReleasePauseHold(PauseReason reason);
  void AcquireNestedPauseHold();
  void ReleaseNestedPauseHold();
  void ClearAllPauseHolds();
  bool HasPauseHold(PauseReason reason) const noexcept {
    return (pauseHoldMask_ & static_cast<std::uint8_t>(reason)) != 0u;
  }
  std::uint8_t PauseHoldMask() const noexcept { return pauseHoldMask_; }
  std::uint32_t NestedPauseHoldCount() const noexcept {
    return nestedPauseRefCount_;
  }
  std::uint32_t PauseHoldCount() const noexcept {
    std::uint32_t c = nestedPauseRefCount_;
    for (std::uint8_t m = pauseHoldMask_; m != 0u; m >>= 1u)
      c += (m & 1u);
    return c;
  }

  void SetPaused(bool paused);
  bool IsPaused() const noexcept {
    return pauseHoldMask_ != 0u || nestedPauseRefCount_ > 0u;
  }
  double ActiveBgmBufferedAudioSeconds() const noexcept;

  // Exact CrossDays.exe 0x47c3f8 speed table ({x1, x2, x4, x16->12x, x32->24x})
  // and FUN_004239a0 audio mute threshold (speed >= 4.0f mutes scene audio).
  static constexpr double kOriginalSpeedTable[5] = {1.0, 2.0, 4.0, 12.0, 24.0};
  static constexpr double kAudioMuteSpeedThreshold = 4.0;

  void SetPlaybackRate(double rate);
  double PlaybackRate() const noexcept { return playbackRate_; }
  bool IsAudioMutedBySpeed() const noexcept { return speedAudioMuted_; }
  std::uint64_t SceneLoadGeneration() const noexcept {
    return sceneLoadGeneration_;
  }

  void SetMenVoiceMuted(bool muted) noexcept { menVoiceMuted_ = muted; }
  bool IsMenVoiceMuted() const noexcept { return menVoiceMuted_; }

  void SetSubtitlesVisible(bool visible) noexcept {
    subtitlesVisible_ = visible;
  }
  bool AreSubtitlesVisible() const noexcept { return subtitlesVisible_; }

  // M5B: SomCon hardware separation (UseSOM config vs physical USB hardware).
  void SetSomEnabled(bool enabled) noexcept { somEnabled_ = enabled; }
  bool IsSomEnabled() const noexcept { return somEnabled_; }
  void SetSomHardwareConnected(bool connected) noexcept {
    somHardwareConnected_ = connected;
  }
  bool IsSomHardwareConnected() const noexcept { return somHardwareConnected_; }

  // M5B: EndRoll & SkipFRAME policy (exact FUN_004125c0 / FUN_0041f540 /
  // FUN_004205f0 semantics).
  void SetSkipReadOnly(bool readOnly) noexcept { skipReadOnly_ = readOnly; }
  bool IsSkipReadOnly() const noexcept { return skipReadOnly_; }
  void SetCurrentSceneAlreadyRead(bool alreadyRead) noexcept {
    currentSceneAlreadyRead_ = alreadyRead;
    skipBlockedByEndRoll_ = endRollActive_ && !currentSceneAlreadyRead_;
  }
  bool IsCurrentSceneAlreadyRead() const noexcept {
    return currentSceneAlreadyRead_;
  }
  void SetEndRollActiveForTest(bool active) noexcept {
    endRollActive_ = active;
    skipBlockedByEndRoll_ = endRollActive_ && !currentSceneAlreadyRead_;
  }
  // M5B / A6-R7-P0.1: Exact retail enablement separation:
  //  - IsSkipAllowedNow() is the speed-button composite: SystemMenu
  //    FUN_1000c9c0(4..8) requires host+0xc0 false AND host+0x70
  //    (FUN_00411fd0) true. The latter checks Skip configuration + current
  //    scene FlgH; the concrete +0xc0 body remains unresolved in the corpus.
  //  - IsSkipCommandAllowedNow() == SystemMenu.dll FUN_1000c9c0(3) +
  //    CrossDays.exe FUN_00414140(2) + FUN_00417a80 case 3: normal MenuBar Skip
  //    does not use host+0x70 or the EndRoll latch; active choice remains the
  //    modal blocker. SuperSkip has a separate Replay/modal message gate.
  bool IsEndRollActive() const noexcept { return endRollActive_; }
  bool IsSkipBlockedByUnreadEndRoll() const noexcept {
    return endRollActive_ && !currentSceneAlreadyRead_;
  }
  bool IsSkipAllowedNow() const noexcept;
  bool IsSkipCommandAllowedNow() const noexcept;
  bool RequestSkip(Kotonoha::RendererRef renderer,
                   bool backDoublePressArmed = false);
  enum class SuperSkipResult : std::uint8_t {
    FutureSkipFrame,
    SceneEnd,
  };
  static constexpr int kNoSuperSkipChoiceOverride = -9999;
  SuperSkipResult RequestSuperSkip(
      Kotonoha::RendererRef renderer,
      int automaticChoiceDecision = kNoSuperSkipChoiceOverride);
  int NextSuperSkipChoiceOptionCount() const;
  bool DidChoiceTimeOut() const noexcept { return choiceTimedOut_; }
  void SetChoicesSuppressed(bool suppressed) noexcept {
    choicesSuppressed_ = suppressed;
  }
  bool AreChoicesSuppressed() const noexcept { return choicesSuppressed_; }
  // Exact CrossDays.exe FUN_0041e350: records choice decision (-1, 0, or 1)
  // without cutting off the remaining scene video/voice or the 1s/2s fade-out.
  bool RecordChoiceDecision(int choiceIndex);
  bool HasRecordedChoiceDecision() const noexcept { return choiceDecided_; }
  int RecordedChoiceDecision() const noexcept { return recordedChoiceIndex_; }
  void ResetChoiceDecision() noexcept {
    choiceDecided_ = false;
    recordedChoiceIndex_ = -1;
    choiceTimedOut_ = false;
  }

  // M5B/M5D/A5-B3: Live BackLog capture callback invoked on each PrintText cue.
  using PrintTextCallback = std::function<void(
      const std::string &sceneKey, std::size_t eventOrdinal,
      const std::string &canonicalSpeakerId, const std::string &displayText)>;
  void SetPrintTextCallback(PrintTextCallback cb) {
    printTextCallback_ = std::move(cb);
  }

  // Retail 0x4125c0 resets the host playback-speed index to x1 when an
  // unread scene enters EndRoll. The runtime owns the corresponding UI/index
  // state, so the scene player reports that transition synchronously.
  using UnreadEndRollSpeedResetCallback = std::function<void()>;
  void SetUnreadEndRollSpeedResetCallback(
      UnreadEndRollSpeedResetCallback cb) {
    unreadEndRollSpeedResetCallback_ = std::move(cb);
  }

  // Optional one-shot voice preview for BackLog voice replay (A5-B3).
  bool PlayStandaloneVoice(std::string_view assetLogicalPath,
                           Kotonoha::RendererRef renderer);
  void StopStandaloneVoice();

  static std::uint8_t MapMoveSomIntensityToPwm(int intensity) noexcept;

  void SetLocalization(const CrossDaysLocalization *localization);

  // Advances scene clock by deltaSeconds * playbackRate_ (no-op when paused or
  // finished) and updates video (timeline-synced), audio (self-timed without
  // spurious backward seeks), fades, subtitles, and choices.
  // Interactive runtime stops at choice activation/decision boundaries so it
  // can apply AutoMode and speed policy before processing the next boundary.
  // Returns the wall-clock time consumed before that boundary.
  double Advance(Kotonoha::RendererRef renderer, double deltaSeconds,
               bool synchronizeChoices = false,
               bool advanceWhilePaused = false,
               bool clampAtUpcomingChoice = true,
               bool suppressChoiceTimeout = false,
               int choiceDecisionOverride = kNoSuperSkipChoiceOverride,
               bool dispatchMediaEvents = true,
               bool updateMediaObjects = true,
               bool backDoublePressArmed = false);

  // Explicit timeline seek (Skip / Save-Load resume / tests). Re-synchronizes
  // BG, video, audio, fades, subtitles, and choices deterministically.
  void Seek(Kotonoha::RendererRef renderer, double targetSeconds);

  // Selects an active SetSELECT option (0 or 1). Returns true if accepted.
  bool SelectChoice(int choiceIndex);

  // Renders the complete scene frame (BG/Movie -> fades -> Subtitles).
  void Render(Kotonoha::RendererRef renderer, float scale = 1.0f);

  bool IsLoaded() const noexcept { return loaded_; }
  const OrsScript &Script() const noexcept { return script_; }
  bool IsFinished() const noexcept {
    return transition_.kind != SceneTransitionKind::None;
  }
  double PositionSeconds() const noexcept { return positionSeconds_; }
  double DurationSeconds() const noexcept { return durationSeconds_; }
  const CrossDaysNarrativeState &NarrativeState() const noexcept {
    return state_;
  }
  const CrossDaysSceneTransition &Transition() const noexcept {
    return transition_;
  }
  CrossDaysSubtitleController &Subtitles() noexcept { return subtitles_; }
  const CrossDaysSubtitleController &Subtitles() const noexcept {
    return subtitles_;
  }
  std::vector<std::string> ActiveVoiceAssetIds() const;
  std::string FindVoiceAssetForPrintTextOrdinal(std::size_t eventOrdinal) const;
  SceneSyncTelemetry SnapshotTelemetry() const;

  // A6-R6-P0.3: Scene-transition visual continuity diagnostics (read-only).
  std::uint64_t UnintendedBlackFrameCount() const noexcept {
    return unintendedBlackFrameCount_;
  }
  const std::vector<SceneTransitionFrameRecord> &
  TransitionFrameHistory() const noexcept {
    return transitionFrameHistory_;
  }
  void ClearTransitionFrameHistory() noexcept {
    transitionFrameHistory_.clear();
    unintendedBlackFrameCount_ = 0u;
  }

  // A6-R6-P0.4: Original ImageChar ABC mouth controller accessors.
  const CrossDaysAbcMouthController &AbcMouth() const noexcept;
  CrossDaysAbcMouthController &AbcMouth() noexcept;

private:
  struct BgmTrackState {
    std::string logicalKey;
    std::string introAssetId;
    std::string loopAssetId;
    bool playingIntro = false;
    bool playingLoop = false;
    bool hasEndLimit = false;
    double startSeconds = 0.0;
    double endSeconds = 0.0;
    double seekOffsetSeconds = 0.0;
    double lastElapsedSeconds = 0.0;
    std::uint64_t instanceId = 0u;
    int correctionBaseline = 0;
    std::unique_ptr<Kotonoha::MediaPlayer> player;
  };

  struct ActiveAudioSlot {
    std::size_t eventOrdinal = 0;
    std::uint64_t instanceId = 0u;
    double startSeconds = 0.0;
    double endSeconds = 0.0;
    Kotonoha_SceneTick voiceStartTick = 0u;
    Kotonoha_SceneTick voiceEndTick = 0u;
    double seekOffsetSeconds = 0.0;
    double lastElapsedSeconds = 0.0;
    std::string assetId;
    std::string speakerCode;
    std::unique_ptr<Kotonoha::MediaPlayer> player;
  };

  struct ActiveVisualSlot {
    Kotonoha_SceneTick startTick = 0u;
    Kotonoha_SceneTick endTick = 0u;
    std::string assetId;
    std::unique_ptr<CrossDaysAbcMouthController> background;
    std::unique_ptr<Kotonoha::MediaPlayer> movie;
    double minMoviePosition = 0.0;
    bool Drawable() const noexcept {
      return background || (movie && movie->hasVideoFrame());
    }
  };
  using VisualSlots = std::map<std::string, ActiveVisualSlot>;
  std::string VisualKey(const OrsEvent &ev) const;
  static void StopVisuals(VisualSlots &slots);
  static bool HasDrawableVisual(const VisualSlots &slots);
  void BindVisualVoice(const ActiveAudioSlot &voice);

  struct PrefetchJobState {
    std::mutex mutex;
    std::thread worker;
    std::shared_ptr<std::atomic_bool> cancelFlag;
    std::map<std::string, std::unique_ptr<Kotonoha::MediaPlayer::PreparedInput>>
        preparedMedia;
    std::string prefetchedScriptPath;
    OrsScript prefetchedScript;
    bool hasPrefetchedScript = false;
    std::size_t canceledCount = 0u;
  };

  void ProcessEventsAtCurrentPosition(Kotonoha::RendererRef renderer,
                                      bool fromExplicitSeek,
                                      bool synchronizeChoices = false,
                                      bool dispatchMediaEvents = true,
                                      bool backDoublePressArmed = false);
  void ProcessVoiceEventsAtCurrentPosition(Kotonoha::RendererRef renderer,
                                           bool fromExplicitSeek);
  void UpdateMediaAtCurrentPosition(Kotonoha::RendererRef renderer,
                                    bool expireChoice = true);
  float NarrativeFadeAlpha() const noexcept;
  void RenderNarrativeFades(Kotonoha::RendererRef renderer) const;
  void TriggerEvent(const OrsEvent &ev, Kotonoha::RendererRef renderer,
                    bool fromExplicitSeek);
  void TriggerBgm(const OrsEvent &ev, Kotonoha::RendererRef renderer,
                  bool fromExplicitSeek);
  void TriggerVoice(const OrsEvent &ev, Kotonoha::RendererRef renderer,
                    bool fromExplicitSeek);
  void EraseFirstDueVoice(Kotonoha_SceneTick tick);
  void TriggerSe(const OrsEvent &ev, Kotonoha::RendererRef renderer,
                 bool fromExplicitSeek);
  void TriggerMovie(const OrsEvent &ev, Kotonoha::RendererRef renderer);
  void TriggerBg(const OrsEvent &ev);
  void TriggerChoice(const OrsEvent &ev);
  void StopSceneAudio(bool preserveBgm);
  void ResetAudioCorrectionEpoch();
  void DrainCountedAudioPlayer(Kotonoha::MediaPlayer &player,
                               int *baseline = nullptr);
  void StopCountedAudioPlayer(Kotonoha::MediaPlayer &player,
                              int *baseline = nullptr);
  void UpdateCountedAudioPlayer(Kotonoha::MediaPlayer &player,
                               Kotonoha::RendererRef renderer, double position,
                               int *baseline = nullptr);
  void SyncPauseState();
  void SyncPlaybackRate();
  void ScheduleUpcomingMediaPrefetch();
  void StartAsyncMediaPrefetch(std::vector<std::pair<std::string, bool>> items,
                               std::string optionalNextScript);
  std::unique_ptr<Kotonoha::MediaPlayer::PreparedInput>
  TakePreparedMedia(const std::string &assetId);
  void RecordMediaError(const OrsEvent &ev, std::string_view path,
                        std::string message);

  Kotonoha::Engine &engine_;
  std::shared_ptr<Kotonoha::AssetProvider> assets_;
  const CrossDaysSpeakerRegistry &speakers_;
  const CrossDaysLocalization *localization_ = nullptr;
  CrossDaysPersistenceBoundary *persistence_ = nullptr;

  OrsScript script_;
  CrossDaysNarrativeState state_;
  CrossDaysSceneTransition transition_;
  CrossDaysSubtitleController subtitles_;

  bool loaded_ = false;
  std::uint8_t pauseHoldMask_ = 0u;
  std::uint32_t nestedPauseRefCount_ = 0u;
  double playbackRate_ = 1.0;
  bool speedAudioMuted_ = false;
  std::uint64_t sceneLoadGeneration_ = 0u;
  bool menVoiceMuted_ = false;
  bool subtitlesVisible_ = true;
  bool somEnabled_ = false;
  bool somHardwareConnected_ = false;
  bool somActive_ = false;
  bool somSuspendedByPause_ = false;
  int somIntensity_ = 0;
  std::uint8_t somPwm_ = 0u;
  double somEndSeconds_ = 0.0;
  bool skipReadOnly_ = true;
  bool currentSceneAlreadyRead_ = false;
  bool endRollActive_ = false;
  bool skipBlockedByEndRoll_ = false;
  double endRollEndSeconds_ = 0.0;
  bool choiceTimedOut_ = false;
  bool choicesSuppressed_ = false;
  bool choiceDecided_ = false;
  int recordedChoiceIndex_ = -1;
  PrintTextCallback printTextCallback_;
  UnreadEndRollSpeedResetCallback unreadEndRollSpeedResetCallback_;
  double positionSeconds_ = 0.0;
  double durationSeconds_ = 0.0;
  double maxSubtitleDriftSeconds_ = 0.0;
  std::uint64_t nextAudioInstanceId_ = 1u;
  std::size_t peakConcurrentVoices_ = 0u;
  std::size_t peakConcurrentSeChannels_ = 0u;
  std::size_t unexpectedBackwardAudioRegressions_ = 0u;
  int retiredAudioCorrections_ = 0;
  std::size_t prefetchedMediaHits_ = 0u;

  std::vector<bool> eventTriggered_;
  std::map<std::string, std::size_t> executedCounts_;
  std::map<std::string, std::size_t> unimplementedCounts_;

  // Original priority 1000 sprites share BGS%d keys. Ascending lexical order
  // is intentional (BGS10 < BGS9). Each live sprite owns its own resources.
  VisualSlots visualSlots_;
  std::vector<std::string> visualKeysByEvent_;
  std::vector<std::string> renderedVisualKeys_;
  // A6-R7: separate outgoing compositor resources at exact Next boundary;
  // these are not live ORS sprites and cannot bridge an intra-scene gap.
  VisualSlots handoffVisuals_;
  VisualSlots nextBoundaryVisuals_;
  std::uint64_t unintendedBlackFrameCount_ = 0u;
  std::vector<SceneTransitionFrameRecord> transitionFrameHistory_;

  // Empty fallback for the public ABC accessor when no background is active.
  CrossDaysAbcMouthController abcMouth_;

  // Active audio channels:
  //  - Persistent BGM (self-timed across forward [Next] boundaries)
  //  - Concurrent voice list (matching FUN_0041edd0 this+0x34c)
  //  - Concurrent SE channels (matching FUN_0041e1d0, up to 8 channels)
  //  - Optional BackLog voice preview player
  BgmTrackState bgm_;
  std::vector<ActiveAudioSlot> activeVoices_;
  std::map<std::int64_t, ActiveAudioSlot> seSlots_;
  std::unique_ptr<Kotonoha::MediaPlayer> standaloneVoicePlayer_;

  // Bounded background prefetch state (CPU/I/O only, zero SDL render/audio).
  PrefetchJobState prefetch_;
  std::string lastScheduledPrefetchKey_;
};

} // namespace CrossDays
