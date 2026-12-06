#pragma once

#include <CrossDays/CrossDaysAssetProvider.hpp>
#include <CrossDays/CrossDaysCmap.hpp>
#include <CrossDays/CrossDaysEnglishUiPrototype.hpp>
#include <CrossDays/CrossDaysGameplayBridge.hpp>
#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysLocalization.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>
#include <CrossDays/CrossDaysSpeakerRegistry.hpp>
#include <CrossDays/CrossDaysUiCatalog.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>
#include <CrossDays/CrossDaysUiModels.hpp>
#include <CrossDays/CrossDaysUiRenderPlans.hpp>
#include <CrossDays/CrossDaysUiSurfaceResolver.hpp>
#include <CrossDays/CrossDaysViewport.hpp>

#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/Runtime.hpp>
#include <Kotonoha/components/DisplayModeCatalog.hpp>
#include <Kotonoha/media/upscaling/Upscaler.hpp>
#include <Kotonoha/core/SDL.hpp>
#include <Kotonoha/media/MediaPlayer.hpp>

#include <SDL3_ttf/SDL_ttf.h>

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace CrossDays {

enum class InteractiveScreen : std::uint8_t {
  BootLogo = 0,
  BootOpening,
  Title,
  Playing,
  Save,
  Load,
  Replay,
  RouteMap,
  BackLog,
  Options,
  SomCon,
  ExitConfirm,
  TitleConfirm,
  OverwriteConfirm,
  LoadConfirm
};

struct CrossDaysLaunchConfig {
  std::filesystem::path packsDir;
  std::filesystem::path englishPatchPath; // Optional read-only Layer 2 dir or Ex01.gpk
  std::filesystem::path documentsDir;
  std::filesystem::path configDir;
  std::filesystem::path ktrfPath;
  std::filesystem::path stylesAssPath;
  std::filesystem::path translationJsonPath;
  std::string uiLanguage = "en";
  std::string narrativeLanguage;
  ResolutionGrid initialResolution = ResolutionGrid::Res1280x720;
  bool headlessSmoke = false;
  bool skipIntro = false;
  bool diagnosticUiMode = false; // Opt-in ONLY (--diagnostic-ui); OFF by default!
  bool pcmDiagnosticsEnabled = false; // Opt-in ONLY (--pcm-diag); OFF by default!
  std::filesystem::path pcmDiagnosticsOutPath;
  bool allowSyntheticProvider = false;
};

struct UiSfxEventRecord {
  InteractiveScreen screen = InteractiveScreen::Title;
  std::string action;
  int cmapId = -1;
  UiSfxKind kind = UiSfxKind::Click;
  std::string assetId;
};

struct MenuBarNoteEventRecord {
  int noteNumber1Based = 1; // 1..41 (cdbgm03_01..41.ogg)
  int cmapId = -1;          // 1..14
  int buttonIndex = -1;     // 0..13
  int poolSlot = -1;        // 0..7, or -1 if 8-slot pool full / missing asset
  bool droppedPoolFull = false;
  std::string assetId;
  bool gameplayPaused = false;
  double gameplayRate = 1.0;
  ResolutionGrid grid = ResolutionGrid::Res1280x720;
  double timelineSeconds = 0.0;
};

enum class PendingGameplayEntryKind : std::uint8_t {
  None = 0,
  NewGameFromTitle,
  LoadSlot,
  ReplayItem,
  RouteMapCheckpoint,
  ReturnToTitle,
  ExitGame,
  ManualSkip,
  ManualBackRewind,
  ManualBackPrevious,
  ManualSuperSkip
};

enum class GameplayTransitionPhase : std::uint8_t {
  None = 0,
  FadeOutToBlack,
  BlackHoldInit,
  FadeInFromBlack
};

enum class MenuAnimationPhase : std::uint8_t {
  None = 0,
  OpeningUnroll,
  ClosingFadeOut
};

struct InteractiveButton {
  std::string id;
  std::string label;
  SDL_FRect rect{};
  bool enabled = true;
  bool highlighted = false;
};

// Faithful Cross Days Kotonoha::Runtime (A5-C + A5-B1/B2/B3).
// Preserves REQ-001..REQ-005:
//  - REQ-001: Native English UI integrated over ONLY the 21 untouched retail
//    GPKs (zero dependency on Ex01.gpk, patch Ini.gpk, SysENGMenu.dll, or
//    CrossDaysENG.exe).
//  - REQ-002: Isolated disposable --documents/--config atomic persistence with
//    100 retail save slots (10 pages x 10) and dirty-flagged GlobalFlag.DAT.
//  - REQ-003: Generic lib/ KTRF + overflow.cross-days cross-days.ktnroute.
//  - REQ-004: Custom ASS/libass SubtitleScene + styles.ass (no FONTDATA.DAT).
//  - REQ-005: Faithful visual & behavioral port of original Cross Days (asset-
//    driven RenderPlans, System.GPK chrome + _CHIP.PNG + .CMAP hitboxes + Se.GPK
//    UI SFX + STARTSCRIPT.INI boot/OP + 5-button Title + zero diagnostic clutter
//    in player mode).
class CrossDaysGameRuntime final : public Kotonoha::Runtime {
public:
  explicit CrossDaysGameRuntime(
      CrossDaysLaunchConfig config,
      std::shared_ptr<Kotonoha::AssetProvider> injectedAssets = nullptr);
  ~CrossDaysGameRuntime() override;

  // Kotonoha::Runtime lifecycle overrides
  void init(Kotonoha::Engine &engine) override;
  void initSplash(Kotonoha::Engine &engine) override;
  void initMenu(Kotonoha::Engine &engine) override;
  void initGameplay(Kotonoha::Engine &engine) override;
  void render(Kotonoha::RendererRef renderer, float scale) override;
  void update() override;
  bool onEvent(Kotonoha::EventRef event) override;
  bool continuousTouch() const override { return true; }
  bool ownsMobileMenuButton() const override { return true; }
  SDL_Point viewport() const override { return {1280, 720}; }
  bool preferExclusiveFullscreen() const override { return true; }
  SDL_RendererLogicalPresentation novelLogicalPresentation() const override {
    return activeRes_ == ResolutionGrid::Res800x600
               ? SDL_LOGICAL_PRESENTATION_STRETCH
               : SDL_LOGICAL_PRESENTATION_LETTERBOX;
  }
  void renderScene(Kotonoha::Scene &, Kotonoha::RendererRef, float) const override;

  // Runtime hooks
  bool handleNewGameAction() override;
  bool handleAdvanceAction() override;
  bool handleBackAction() override;
  bool handleBacklogAction() override;
  std::string debugNode() const override;
  std::string debugNodeSelectionId() const override;
  bool allowForcedSubtitles() const override { return options_.textViewEnabled; }
  std::filesystem::path debugAssetOverlayDirectory() const override;
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  std::vector<Kotonoha::DebugNode> debugNodes() const override;
  std::optional<std::vector<std::string>>
  debugNodeAssets(const std::string &id) const override;
  void debugJumpToNode(const std::string &) override;
  void debugRestartScene() override;
  bool hasCustomKtrf() const override;
  void loadKtrf(const std::string &) override;
  void dumpKtrf(const std::string &) const override;
  bool advanceStoryTime(double) override;
  bool usesTimedNodeClock() const override;
  std::optional<double> debugNodeSeconds() const override;
  Kotonoha::Translation::SourceTexts translationSources() const override;
  std::vector<int> translationRoutes() const override;
  std::vector<std::string> translationTexts(int route) const override;
  int translationRoute() const override;
  std::vector<std::string> activeTranslationKeys() const override;
  std::string dialogueText() const override;
  std::string dialogueSpeaker() const override;
  std::vector<Kotonoha::DebugAudioAsset> debugSceneAudio() override;
  std::optional<Kotonoha::AudioClip> debugOriginalAudio(const std::string &id) override;
  void debugOverlayAssetChanged(const std::string &id) override;
#endif

  // Release SDL/MediaPlayer/TTF resources strictly BEFORE ~Kotonoha::Engine()
  // and flush any dirty GlobalFlag.DAT cleanly.
  void Shutdown();

  // Direct programmatic controls for deterministic headless E2E QA & tests
  bool TriggerCommand(const std::string &commandId,
                      std::string *errorOut = nullptr);
  bool ClickLogical(float lx, float ly);
  void HoverLogical(float lx, float ly);
  void StepSimulation(double dtSeconds);
  // A6-R8-P0.2: Exact CrossDays.exe WM_CLOSE (0x40f540) / Ctrl+Q (0x40f580) ->
  // FUN_004123f0(1) interception handler (also invoked by X button & Alt+F4).
  bool OnWindowCloseRequested();
  // A6-R21: Mouse leave / window focus loss cleanly fades hover-opened MenuBar
  // while preserving persistent fast-forward button (>x2..>x32, this+0x7c).
  void OnPointerOrFocusLeft();
  std::uint64_t WindowCloseInterceptCount() const noexcept {
    return windowCloseInterceptCount_;
  }
  bool RequestQuit() const noexcept { return quitRequested_; }
  InteractiveScreen CurrentScreen() const noexcept { return screen_; }
  const std::string &StatusBanner() const noexcept { return statusBanner_; }
  const std::string &LastError() const noexcept { return lastError_; }
  const Kotonoha::EngineSettings &DisplayOptionsDraftSettings() const noexcept {
    return displaySettingsDraft_;
  }
  bool DisplayOptionsDirty() const noexcept { return displayOptionsDirty_; }
  bool DisplayOptionsConfirmationPending() const noexcept {
    return displayConfirmationPending_;
  }
  int DisplayOptionsFocusId() const noexcept { return displayFocusedCmapId_; }
  bool SaveScreenshotBmp(const std::filesystem::path &outPath);

  // Faithful A5 inspection accessors for differential visual/layout QA
  const CrossDaysBootConfig &BootConfig() const noexcept { return bootConfig_; }
  UiRenderPlan BuildCurrentScreenPlan() const;
  int SaveLoadPage() const noexcept { return saveLoadPage_; }
  int ReplayPage() const noexcept { return replayPage_; }
  int RouteMapEpisode() const noexcept { return routeMapEpisodeTab_; }
  int BackLogScrollOffset() const noexcept { return backLogScrollOffset_; }
  bool IsMenuBarVisible() const noexcept { return menuBarOpen_; }
  float MenuBarFadeAlpha() const noexcept { return menuBarFadeAlpha_; }
  int MenuBarAutoBookFrame() const noexcept { return autoBookAnimFrame_; }
  bool IsAutoMode() const noexcept { return autoMode_; }
  bool IsChoiceOverlayActive() const noexcept { return choiceOverlay_.active; }
  bool IsChoiceOverlayVisible() const noexcept {
    return choiceOverlay_.active || choiceOverlay_.fading;
  }
  bool IsChoiceOverlayDecided() const noexcept { return choiceOverlay_.decided; }
  int ChoiceHoveredIndex() const noexcept { return choiceOverlay_.hoveredIndex; }
  int ChoiceLastDecision() const noexcept { return choiceOverlay_.lastDecision; }
  // Override the original per-timeout GetTickCount seed, not the RNG itself.
  void SetDeterministicAutoChoiceSeed(std::uint32_t seed) noexcept {
    autoChoiceSeed_ = seed;
    useDeterministicAutoChoiceSeed_ = true;
  }
  UiRenderPlan BuildActiveChoicePlan() const;
  UiRenderPlan BuildActiveMenuBarPlan() const;
  int HoveredCmapId() const noexcept { return hoveredCmapId_; }
  std::uint64_t UiSfxTriggerCount() const noexcept { return uiSfxTriggerCount_; }
  const std::vector<UiSfxEventRecord> &UiSfxHistory() const noexcept {
    return uiSfxHistory_;
  }
  void ClearUiSfxHistory() noexcept { uiSfxHistory_.clear(); }

  // A6-R6-P0.1: Authorized MenuBar-only 41-note cyclic musical chime system
  // (SystemMenu.dll FUN_1000ee90 + FUN_1000c9c0 + FUN_1000dc30 + CrossDays.exe
  // FUN_00412c60 8-slot concurrent one-shot pool at SeVolume channel 1, 1.0f).
  bool IsMenuBarButtonEnabled(int buttonIndex) const noexcept;
  int NextMenuBarNoteIndex() const noexcept { return menuBarNoteIndex_; }
  const std::vector<MenuBarNoteEventRecord> &MenuBarNoteHistory() const noexcept {
    return menuBarNoteHistory_;
  }
  void ClearMenuBarNoteHistory() noexcept { menuBarNoteHistory_.clear(); }
  std::size_t ActiveMenuBarNoteSlotCount() const noexcept;
  std::size_t PeakMenuBarNoteSlotCount() const noexcept;

  // A6-R6/A6-R7-P0.2: Original CrossDays.exe FUN_0040fe80/004100c0 +
  // FUN_0040f9b0(1,1000) + 0x4161b0 (FilmEngine::LoadInitialScene) +
  // FUN_00414b20:342-355 complete 3-stage transition:
  //   1) 1000ms FadeOutToBlack (0->1)
  //   2) BlackHoldInit (solid black while scene loads; START waits for tick > 0)
  //   3) 1000ms FadeInFromBlack (1->0) inside live Gameplay (or Title).
  void SetAuthenticFadeTransitionsInHeadless(bool enabled) noexcept {
    authenticFadeTransitionsInHeadless_ = enabled;
  }
  void SetAuthenticMenuAnimationsInHeadless(bool enabled) noexcept {
    authenticMenuAnimationsInHeadless_ = enabled;
  }
  bool IsGameplayFadeOutActive() const noexcept {
    return gameplayTransition_.phase == GameplayTransitionPhase::FadeOutToBlack;
  }
  float GameplayFadeOutBlackAlpha() const noexcept {
    return gameplayTransition_.blackAlpha;
  }
  double GameplayFadeOutElapsedSeconds() const noexcept {
    return gameplayTransition_.elapsedSec;
  }
  GameplayTransitionPhase ActiveGameplayTransitionPhase() const noexcept {
    return gameplayTransition_.phase;
  }
  PendingGameplayEntryKind ActiveGameplayTransitionKind() const noexcept {
    return gameplayTransition_.kind;
  }
  bool IsManualSceneTransitionActive() const noexcept {
    return gameplayTransition_.phase != GameplayTransitionPhase::None &&
           (gameplayTransition_.kind == PendingGameplayEntryKind::ManualSkip ||
            gameplayTransition_.kind ==
                PendingGameplayEntryKind::ManualBackRewind ||
            gameplayTransition_.kind ==
                PendingGameplayEntryKind::ManualBackPrevious ||
            gameplayTransition_.kind ==
                PendingGameplayEntryKind::ManualSuperSkip);
  }
  bool IsBackDoublePressArmed() const noexcept {
    return backDoublePressArmed_;
  }
  // A6-R9-P1: Exact CrossDays.exe InputIdleCursorManager
  // (0x435ef0/0x435e40/0x435dc0/0x436060/0x4360e0 + 0x416fa0/0x417a80):
  // hides cursor after 3000ms of mouse inactivity during active Gameplay
  // (disabled in Title/Menus/Transitions/MenuBar/FocusLoss).
  static constexpr double kCursorIdleHideTimeoutSec = 3.0;
  bool IsCursorHiddenByIdle() const noexcept { return cursorHiddenByIdle_; }
  double CursorIdleElapsedSeconds() const noexcept {
    return cursorIdleElapsedSec_;
  }
  bool IsCursorIdleTrackingEnabled() const noexcept {
    return screen_ == InteractiveScreen::Playing &&
           !IsInputLockedByTransition() && !menuBarOpen_ && !pausedByFocusLoss_;
  }
  bool IsGameplayBlackHoldActive() const noexcept {
    return gameplayTransition_.phase == GameplayTransitionPhase::BlackHoldInit;
  }
  bool IsGameplayFadeInActive() const noexcept {
    return gameplayTransition_.phase == GameplayTransitionPhase::FadeInFromBlack;
  }
  float GameplayBlackOverlayAlpha() const noexcept {
    if (gameplayTransition_.phase != GameplayTransitionPhase::None) {
      return gameplayTransition_.blackAlpha;
    }
    if (screen_ == InteractiveScreen::Title && titleEntranceBlackFadeActive_) {
      return titleEntranceBlackAlpha_;
    }
    return 0.0f;
  }
  float TitleEntranceBlackFadeAlpha() const noexcept {
    return titleEntranceBlackAlpha_;
  }

  // A6-R7-P0.3: Original CrossDays.exe BaseSheet (System/SYSTEM/SYSBASE.PNG)
  // animation state (FUN_004100c0 / FUN_00414bf0 / FUN_004188c0 / FUN_00418960):
  //   - Opening from Title:   500ms vertical top-down unroll (h: 0->450, a: 0->1)
  //   - Opening from Playing: 750ms vertical top-down unroll (h: 0->450, a: 0->1)
  //   - Closing to Title/Playing: 500ms full-size fade-out (h: 450, a: 1->0)
  //   - In-menu popups (OverwriteConfirm / LoadConfirm): instant 0ms overlay!
  MenuAnimationPhase ActiveMenuAnimationPhase() const noexcept {
    return menuAnim_.phase;
  }
  bool IsMenuAnimationActive() const noexcept {
    return menuAnim_.phase != MenuAnimationPhase::None;
  }
  float MenuAnimationProgress() const noexcept {
    if (menuAnim_.phase == MenuAnimationPhase::None ||
        menuAnim_.durationSec <= 1e-6) {
      return 0.0f;
    }
    const double p = menuAnim_.elapsedSec / menuAnim_.durationSec;
    return static_cast<float>(p < 0.0 ? 0.0 : (p > 1.0 ? 1.0 : p));
  }
  float MenuAnimationHeightFraction() const noexcept {
    return menuAnim_.heightFraction;
  }
  float MenuAnimationAlpha() const noexcept { return menuAnim_.alpha; }
  double MenuAnimationDurationSeconds() const noexcept {
    return menuAnim_.durationSec;
  }
  InteractiveScreen MenuAnimationTargetScreen() const noexcept {
    return menuAnim_.targetScreen;
  }
  bool IsMenuBgmPlaying() const noexcept {
    return menuBgmPlayer_ && menuBgmPlayer_->isOpen() &&
           !menuBgmPlayer_->finished();
  }
  bool IsEnglishPatchLayerActive() const noexcept;
  const Kotonoha::AssetProvider *AssetProvider() const noexcept {
    return assets_.get();
  }
  bool IsTelopActive() const noexcept { return telopActive_; }
  int ActiveTelopEpisode() const noexcept { return telopEpisode_; }
  bool IsDiagnosticUiMode() const noexcept { return config_.diagnosticUiMode; }
  int PlaybackSpeedIndex() const noexcept { return playbackSpeedIndex_; }
  bool IsFullscreen() const noexcept { return fullscreen_; }
  float ComputeBootLogoFadeAlpha() const noexcept;

  CrossDaysKtrfSession &Session() noexcept { return session_; }
  CrossDaysPersistence &Persistence() noexcept { return *persistence_; }
  CrossDaysScenePlayer &ScenePlayer() noexcept { return *scenePlayer_; }
  CrossDaysGameplayBridge &Bridge() noexcept { return *bridge_; }
  CrossDaysUiModels &UiModels() noexcept { return uiModels_; }
  CrossDaysLocalization &Localization() noexcept { return localization_; }
  const CrossDaysUiOptionsState &Options() const noexcept { return options_; }
  ResolutionGrid ActiveResolution() const noexcept { return activeRes_; }

private:
  void LoadFonts();
  void SyncEngineGameState();
  void SyncEnginePause();
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  void FinishDebugNavigation(const CrossDaysKtrfScene &);
  bool AdvanceDebugEvent();
  void InitializeDebugContent();
  void RefreshDebugTranslation();
  std::unique_ptr<Kotonoha::Scene> debugTranslationListener_;
#endif
  void LoadRetailCmaps();
  void ApplyOptionsToRuntime();
  bool ApplyNativeWindowMode(bool fullscreen);
  bool ToggleExclusiveWindowMode();
  void PersistConfigBestEffort();
  void RefreshTitleBackground();
  void StartMenuBgmIfNeeded(const std::string &bgmKey);
  void StopMenuBgm();
  void StartBootSequence();
  void AdvanceBootMedia(double dtSeconds);
  void TriggerTelopIfEligible(int route, int scene, int episode);
  void HandleFinishedScene(bool preserveBgmOnSwap = true);
  void BeginManualSceneTransition(PendingGameplayEntryKind kind);
  bool ExecuteManualSkipImmediate(std::string *errorOut = nullptr);
  bool ExecuteManualSuperSkipImmediate(std::string *errorOut = nullptr);
  bool ExecuteManualBackRewindImmediate(std::string *errorOut = nullptr);
  bool ExecuteManualBackPreviousImmediate(std::string *errorOut = nullptr);
  void NavigateTo(InteractiveScreen next, bool rememberReturn = true);
  void SyncChoiceOverlayOnActivate();
  bool FinalizeChoiceSelection(int choiceIndex);
  void ResetChoiceOverlayImmediate();
  void SetExplicitPlaybackSpeed(int index,
                                bool armMenuBarSpeedSpriteRefresh = false);
  void UpdateMenuBarSpeedSprite();
  void RestoreSavedPlaybackSpeed();
  int HitTestChoiceLogical(float lx, float ly) const;
  int PickAutoModeChoiceIndex(int optionCount);
  void OpenSaveSlotConfirmationOrWrite(int slotIndex);
  void OpenLoadSlotConfirmationOrRead(int slotIndex);
  bool HandleCmapClick(int cmapId, float baseX, float baseY);
  enum class DisplayOptionsPopupKind : std::uint8_t {
    None = 0,
    Resolution,
    Upscaler,
    ShaderPreset,
    Confirmation
  };
  void RefreshDisplayModeChoices();
  bool OpenDisplayOptionsPopup(DisplayOptionsPopupKind kind);
  void CloseDisplayOptionsPopup();
  bool ScrollDisplayOptionsPopup(int delta);
  bool SelectDisplayOptionsPopupItem(int index);
  void SetDisplayOptionsStatus(std::string text, double durationSec = 2.5);
  bool ApplyDisplaySettings(const Kotonoha::EngineSettings &settings);
  bool BeginDisplayOptionsDraft();
  bool DiscardDisplayOptionsDraft();
  void UpdateDisplayOptionsDraftDirty();
  bool CommitDisplayOptionsDraft();
  void OpenDisplayOptionsConfirmation();
  bool ConfirmDisplayOptionsChanges();
  void RevertDisplayOptionsChanges();
  void MoveDisplayOptionsFocus(int dx, int dy);
  void MoveDisplayOptionsFocusTab(int direction);
  CrossDaysDisplayOptionsViewState BuildDisplayOptionsViewState() const;
  void PlayUiSfxBestEffort(UiSfxKind kind, const char *actionTag = "",
                           int cmapId = -1);
  void TriggerMenuBarHoverNote(int buttonIndex, int cmapId);
  bool ShouldUseAuthenticGameplayFade() const noexcept {
    return !config_.headlessSmoke || authenticFadeTransitionsInHeadless_;
  }
  bool ShouldUseAuthenticMenuAnimations() const noexcept {
    return !config_.headlessSmoke || authenticMenuAnimationsInHeadless_;
  }
  bool IsInputLockedByTransition() const noexcept {
    return gameplayTransition_.phase ==
               GameplayTransitionPhase::FadeOutToBlack ||
           gameplayTransition_.phase ==
               GameplayTransitionPhase::BlackHoldInit ||
           menuAnim_.phase != MenuAnimationPhase::None;
  }
  void BeginGameplayFadeOut(PendingGameplayEntryKind kind, int slotOrIndex,
                            std::string targetKey, double durationSec = 1.0);
  bool CommitPendingGameplayEntry(std::string *errorOut = nullptr);
  void CompleteScreenNavigationImmediate(InteractiveScreen next,
                                         InteractiveScreen prevScreen);
  void ExitReplayToReplayMenu();
  void ResetCursorIdleAndShow();
  void RenderMenuBaseSheetOverlay(Kotonoha::RendererRef renderer);
  std::string FormatCurrentTimestampLabel(const std::string &sceneKey,
                                          int episode) const;

  void RenderBoot(Kotonoha::RendererRef renderer);
  void RenderPlaying(Kotonoha::RendererRef renderer);
  void RenderDiagnosticOverlay(Kotonoha::RendererRef renderer);
  void DrawText(Kotonoha::RendererRef renderer, TTF_Font *font,
                const std::string &text, float x, float y, SDL_Color color,
                bool centered = false, float maxW = 0.0f);

  CrossDaysLaunchConfig config_;
  CrossDaysBootConfig bootConfig_;
  Kotonoha::Engine *engine_ = nullptr;
  std::shared_ptr<Kotonoha::AssetProvider> assets_;
  CrossDaysSpeakerRegistry speakers_;
  CrossDaysLocalization localization_;
  CrossDaysKtrfSession session_;
  std::unique_ptr<CrossDaysPersistence> persistence_;
  std::unique_ptr<CrossDaysScenePlayer> scenePlayer_;
  std::unique_ptr<CrossDaysGameplayBridge> bridge_;
  std::unique_ptr<CrossDaysUiSurfaceResolver> surfaceResolver_;
  CrossDaysUiCatalog uiCatalog_;
  CrossDaysUiModels uiModels_;
  CrossDaysUiOptionsState options_;
  ResolutionGrid activeRes_ = ResolutionGrid::Res1280x720;

  InteractiveScreen screen_ = InteractiveScreen::Title;
  InteractiveScreen returnScreen_ = InteractiveScreen::Title;
  bool menuBarOpen_ = false; // Authentic: hidden until TOP-edge hover (y<=75) or ESC/RMB
  bool menuBarOpenedByHover_ = false;
  float menuBarFadeAlpha_ = 0.0f; // Exact SystemMenu.dll FUN_1000d160 (300ms in / 1000ms out)
  double autoBookAnimElapsedSec_ = 0.0;
  int autoBookAnimFrame_ = 0; // Exact 0x10022750[0..9]
  bool routeMapOpenedFromLoad_ = false;
  bool somConOpenedFromOptions_ = false;
  bool autoMode_ = false;    // Authentic MenuBar ID 1 (AUTO book toggle)
  int playbackSpeedIndex_ = 0; // Authentic MenuBar IDs 5..9: x1/x2/x4/x16/x32
  int savedPlaybackSpeedIndex_ = 0; // Retail engine+0x39c; survives natural Next.
  int menuBarSpeedSpriteIndex_ = -1; // Cached SystemMenu MenuBar.this+0x7c geometry
  bool menuBarSpeedSpriteRefreshPending_ = false; // MenuBar.this+0x88 latch

  // Exact CrossDays.exe persistent choice overlay (DAT_0048c984 + 0x268):
  // survives across [Next] scene swap to finish its 1s/2s fade-out cleanly;
  // cleared immediately on Back/Load/Title/NewGame (FUN_00417510 + FUN_00427bf0).
  struct OriginalChoiceOverlayState {
    bool active = false;
    bool decided = false;
    bool fading = false;
    int hoveredIndex = -1;
    int lastDecision = -2; // -2=none, -1=cancel/timeout, 0/1=selected
    bool speedWasOverridden = false;
    std::string scriptLogicalPath;
    std::size_t eventOrdinal = 0u;
    std::uint64_t sceneLoadGeneration = 0u;
    std::vector<CrossDaysOriginalChoiceSlot> slots;
  };
  OriginalChoiceOverlayState choiceOverlay_;
  bool useDeterministicAutoChoiceSeed_ = false;
  std::uint32_t autoChoiceSeed_ = 0u;
  float lastMouseLogicalX_ = -1.0f;
  float lastMouseLogicalY_ = -1.0f;
  bool pausedByFocusLoss_ = false;
  bool fullscreen_ = false;
  // True after the isolated Engine display profile has been loaded or
  // successfully committed in this process. Legacy Options/Alt+Enter changes
  // then update that profile instead of being shadowed by its startup priority.
  bool displayProfileAuthoritative_ = false;
  bool quitRequested_ = false;
  int pendingConfirmSlot_ = -1;
  int saveLoadPage_ = 0;       // 0..9 (10 pages x 10 slots = 100 slots)
  int selectedSaveSlotInPage_ = -1;
  int replayPage_ = 0;         // 0..3 (4 pages x 9 thumbnails)
  int routeMapEpisodeTab_ = 1; // 1..4
  int backLogScrollOffset_ = 0;
  int somConIntensity_ = 3;    // 1..10
  DisplayOptionsPopupKind displayPopupKind_ = DisplayOptionsPopupKind::None;
  Kotonoha::EngineSettings displaySettingsBaseline_;
  Kotonoha::EngineSettings displaySettingsDraft_;
  Kotonoha::EngineSettings displaySettingsRollback_;
  bool displayOptionsDraftActive_ = false;
  bool displayOptionsDirty_ = false;
  bool displayConfirmationPending_ = false;
  bool displayRollbackFailed_ = false;
  double displayConfirmationDeadlineSec_ = 0.0;
  int displayFocusedCmapId_ = -1;
  std::vector<Kotonoha::DisplayModeChoice> displayModeChoices_;
  std::vector<std::string> displayPopupItems_;
  std::vector<bool> displayPopupItemEnabled_;
  int displayPopupSelectedIndex_ = -1;
  int displayPopupScrollOffset_ = 0;
  int displayPopupHoverIndex_ = -1;
  std::string displayPopupTitle_;
  std::string displayStatus_;
  double displayStatusUntilSec_ = 0.0;
  int hoveredCmapId_ = -1;
  int hoveredBackLogRow_ = -1;
  int menuBarHoveredButton_ = -1; // Exact MenuBar+0x84 (-1..13)
  int menuBarNoteIndex_ = 0;      // Exact MenuBar+0x90 (0..40 wrapping 40->0)
  double runtimeTimelineSec_ = 0.0;
  std::uint64_t uiSfxTriggerCount_ = 0u;
  std::vector<UiSfxEventRecord> uiSfxHistory_;
  std::vector<MenuBarNoteEventRecord> menuBarNoteHistory_;

  // A6-R6/A6-R7-P0.2: Complete 3-stage CrossDays.exe transition state
  // (FUN_0040f9b0 1000ms fade-out -> 0x4161b0 black-hold init ->
  //  FUN_00414b20:342-355 1000ms gameplay fade-in).
  struct GameplayTransitionState {
    GameplayTransitionPhase phase = GameplayTransitionPhase::None;
    PendingGameplayEntryKind kind = PendingGameplayEntryKind::None;
    int slotOrIndex = -1;
    std::string targetKey;
    double elapsedSec = 0.0;
    double durationSec = 1.0;
    double holdElapsedSec = 0.0;
    double holdDurationSec = 0.05;
    float blackAlpha = 0.0f;
    bool committed = false;
  };
  // A6-R7-P0.3: Original CrossDays.exe BaseSheet (SYSBASE.PNG) animation state
  // (FUN_004100c0 / FUN_00414bf0 / FUN_004188c0 / FUN_00418960).
  struct MenuAnimationState {
    MenuAnimationPhase phase = MenuAnimationPhase::None;
    InteractiveScreen targetScreen = InteractiveScreen::Title;
    InteractiveScreen chainedNextScreen = InteractiveScreen::Title;
    bool hasChainedNext = false;
    double elapsedSec = 0.0;
    double durationSec = 0.5;
    float heightFraction = 0.0f;
    float alpha = 0.0f;
  };
  bool authenticFadeTransitionsInHeadless_ = false;
  bool authenticMenuAnimationsInHeadless_ = false;
  bool backDoublePressArmed_ = false; // MenuBar+0x8c clears on integer tick > 72.
  bool manualNavPauseHoldActive_ = false;
  std::uint64_t windowCloseInterceptCount_ = 0u;
  // A6-R9-P1: InputIdleCursorManager state (CrossDays.exe DAT_0048cb48/cb6c/cb78/cb7c)
  bool cursorHiddenByIdle_ = false;
  double cursorIdleElapsedSec_ = 0.0;
  float lastCursorRawX_ = -1.0f;
  float lastCursorRawY_ = -1.0f;
  GameplayTransitionState gameplayTransition_;
  MenuAnimationState menuAnim_;
  bool titleEntranceBlackFadeActive_ = false;
  double titleEntranceBlackFadeElapsed_ = 0.0;
  float titleEntranceBlackAlpha_ = 0.0f;
  std::uint64_t lastTickNs_ = 0u;

  // Boot Logo / Opening WMV player & timer
  std::unique_ptr<Kotonoha::MediaPlayer> bootVideoPlayer_;
  double bootElapsedSec_ = 0.0;

  // Title / System Menu BGM player (cdbgm01 / cdbgm02 per STARTSCRIPT.INI)
  std::unique_ptr<Kotonoha::MediaPlayer> menuBgmPlayer_;
  std::string activeMenuBgmKey_;
  std::string activeMenuBgmLoopAsset_;

  // Episode Telop state (strictly FUN_004132a0 + FILMENGINE.INI 24..120 ticks)
  bool telopActive_ = false;
  int telopEpisode_ = 1;
  double telopElapsedSec_ = 0.0;

  std::string titleBgAssetId_;
  std::string statusBanner_;
  std::string lastError_;

  Kotonoha::TTFSession ttfSession_;
  Kotonoha::SDLHandle<TTF_Font, TTF_CloseFont> titleFont_;
  Kotonoha::SDLHandle<TTF_Font, TTF_CloseFont> headingFont_;
  Kotonoha::SDLHandle<TTF_Font, TTF_CloseFont> uiFont_;
  Kotonoha::SDLHandle<TTF_Font, TTF_CloseFont> smallFont_;
};

// Shared SDL3 platform event dispatcher used by CrossDaysPortCallbacks::event
// (main.cpp) and independent A6-R8 window-close tests. Intercepts
// SDL_EVENT_WINDOW_CLOSE_REQUESTED, SDL_EVENT_QUIT, Alt+F4, Ctrl+Q, and
// Alt+Enter strictly BEFORE Kotonoha::Engine::Event() without modifying lib/.
SDL_AppResult DispatchCrossDaysPlatformEvent(CrossDaysGameRuntime &runtime,
                                             Kotonoha::Engine &engine,
                                             SDL_Event *event);

} // namespace CrossDays
