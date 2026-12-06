#pragma once

#include <CrossDays/CrossDaysCmap.hpp>
#include <CrossDays/CrossDaysEnglishUiPrototype.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysSceneContracts.hpp>
#include <CrossDays/CrossDaysUiCatalog.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>
#include <CrossDays/CrossDaysUiModels.hpp>

#include <Kotonoha/core/AssetProvider.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace CrossDays {

// Exact retail STARTSCRIPT.INI & FILMENGINE.INI boot/telop configuration
// (parsed directly from the player's untouched retail Ini.GPK per FUN_00411040).
struct CrossDaysBootConfig {
  bool movieView = true;
  bool logoView = true;
  bool endBgView = true;
  std::string startMode = "Title";
  std::string startScript = "01/01-00-A00";
  std::string titleBgm = "BGM/CD_BGM/cdbgm01";
  std::string systemBgm = "BGM/CD_BGM/cdbgm02";
  std::string logoFileBase = "System/System/Logo";
  std::string titleBaseFile = "System/Title/TitleBase.png";
  std::string systemBaseFile = "System/System/SysBase.png";
  // FILMENGINE.INI Telop 24-fps envelope: InStart=24, InEnd=48, OutStart=96,
  // OutEnd=120 -> total 5.0s (1.0s fade in, 2.0s hold, 1.0s fade out).
  int telopInStartTick = 24;
  int telopInEndTick = 48;
  int telopOutStartTick = 96;
  int telopOutEndTick = 120;

  static CrossDaysBootConfig LoadFromProvider(const Kotonoha::AssetProvider *assets);

  std::string ResolvedLogoAsset() const {
    return logoFileBase + (movieView ? ".wmv" : ".png");
  }

  // Exact CrossDays.exe FUN_004132a0 + FUN_00412500 episode Telop rule:
  // displays System/Screen/telop/Telop%02d.png ONLY when SCENE == 0 and
  // ROOT is one of {2, 4, 5, 6, 7, 8, 9, 10, 27, 28}.
  static bool ShouldTriggerEpisodeTelop(int route, int scene) noexcept;
  static std::string TelopAssetForEpisode(int episode);
  float ComputeTelopAlpha(double elapsedSec) const noexcept;
  double TelopTotalDurationSeconds() const noexcept {
    return static_cast<double>(telopOutEndTick) / 24.0;
  }
};

struct CrossDaysTitleViewState {
  std::string backgroundAsset = "System/TITLE/TITLEBASE.PNG";
  int hoveredButton = -1; // 0..4 matching TITLE_WIDE.CMAP IDs 1..5
  bool replayUnlocked = false;
  bool englishLabels = true;
};

struct CrossDaysPopupViewState {
  enum class Kind : std::uint8_t {
    ExitGame = 0,
    ReturnToTitle,
    SaveConfirm,
    LoadConfirm
  };
  Kind kind = Kind::ExitGame;
  int hoveredButton = -1; // 0=Yes, 1=No
  int targetSlotIndex = -1;
  bool englishLabels = true;
};

struct CrossDaysMenuBarViewState {
  bool visible = true;
  float fadeAlpha = 1.0f; // Exact SystemMenu.dll FUN_1000d160 (300ms in / 1000ms out)
  bool paused = false;
  bool autoMode = false;
  int autoBookAnimFrame = 0; // Exact 0x10022750[0..9] (10 frames @ 1000/(speedIdx+1)ms)
  bool autoDrawAlwaysVisible = true; // Exact _GetAutoDraw_0() option
  int playbackSpeedIndex = 0; // 0=x1, 1=x2, 2=x4, 3=x16, 4=x32
  // Geometry currently cached in MenuBar.this+0x7c. Retail updates this
  // independently from the host rate only when the +0x88 refresh latch and
  // the SystemMenu host gates permit FUN_1000dc30 to run its sprite update.
  int speedSpriteIndex = -1; // -1 = allocated but not yet geometrically configured
  bool subtitlesVisible = true;
  bool skipAllowed = true;
  bool inChoice = false;
  bool isReplay = false;
  int hoveredControlId = -1; // 1..14 matching retail TOP MENUBAR*.CMAP
  bool englishLabels = true;
};

struct CrossDaysSaveLoadViewState {
  bool isSaveMode = true;
  int currentPage = 0;      // 0..9 (10 pages x 10 slots = 100 slots)
  int hoveredCmapId = -1;   // 1..22
  int selectedSlotInPage = -1;
  std::vector<CrossDaysSaveSlotSummary> slots; // 100 slots
  bool englishLabels = true;
};

struct CrossDaysReplayViewState {
  int currentPage = 0;    // 0..3 (4 pages x up to 9 visual thumbnails)
  int hoveredCmapId = -1; // 1..16
  std::vector<ReplayGalleryItem> items; // 30 canonical Replay items
  bool englishLabels = true;
};

struct CrossDaysRouteMapViewState {
  int episode = 1;        // 1..4
  int hoveredCmapId = -1; // 1..N
  double completionPercent = 0.0;
  std::string activeSpKey; // Optional active SP checkpoint (red orb row sy=98)
  std::vector<RouteMapCheckpointItem> items; // 77 canonical SP checkpoints
  const CrossDaysCmap *episodeWideCmap = nullptr;
  bool englishLabels = true;
};

struct CrossDaysBackLogViewState {
  int scrollOffset = 0;
  int hoveredCmapId = -1; // 1..5
  int hoveredRow = -1;
  std::vector<BackLogEntry> entries;
  bool englishLabels = true;
};

struct CrossDaysOptionViewState {
  CrossDaysUiOptionsState options;
  ResolutionGrid activeResolution = ResolutionGrid::Res1280x720;
  bool fullscreen = false;
  int hoveredCmapId = -1; // 1..50
  bool englishLabels = true;
};

struct CrossDaysSomConViewState {
  bool somEnabled = false;
  bool hardwareConnected = false;
  int intensityLevel = 3; // 1..10
  int hoveredCmapId = -1; // 1..17
  bool englishLabels = true;
};

// Owner-authorized replacement of the SomCon UI slot. The page keeps the
// retail SomCon frame/animation but renders Cross Days Display Options.
struct CrossDaysDisplayOptionsViewState {
  std::string resolutionValue;
  std::string upscalerValue;
  std::string shaderPresetValue;
  bool resizable = true;
  bool vsync = true;
  float upscaleFactor = 1.0f;
  bool shaderPresetEnabled = true;
  bool upscalingEnabled = true;
  bool dirty = false;
  int hoveredCmapId = -1; // DISPLAY: 1..17; DISPLAY_POPUP: 1..10
  int focusedCmapId = -1; // Keyboard focus on DISPLAY controls (1..17)
  bool popupOpen = false;
  std::string popupTitle;
  std::vector<std::string> popupItems;
  std::vector<bool> popupItemEnabled;
  int popupSelectedIndex = -1;
  int popupScrollOffset = 0;
  int confirmationSecondsRemaining = 0;
  std::string statusText;
  bool englishLabels = true;
};

// Exact CrossDays.exe choice slot state (DAT_0048c984 + 0x268 + 0x8c / +0xc4):
//   animState 1 = active (off-white #F0F0F0 idle, #FE4A1F hover unless AutoMode)
//   animState 2 = unselected/cancel/timeout (1.0s smooth #F0F0F0 fade-out)
//   animState 3 = selected (1.0s solid #FE4A1F hold + 1.0s #FE4A1F fade-out)
struct CrossDaysOriginalChoiceSlot {
  std::string text;
  int animState = 1;
  double animElapsedSec = 0.0;
  bool hovered = false;
};

struct CrossDaysChoiceViewState {
  ActiveChoicePrompt prompt;
  ResolutionGrid activeResolution = ResolutionGrid::Res1280x720;
  bool autoMode = false;
  double remainingSeconds = 0.0;
  double totalSeconds = 4.0;
  int hoveredChoiceIndex = -1; // 0 or 1
  std::vector<CrossDaysOriginalChoiceSlot> slots;
};

// Pure-data faithful RenderPlan builders mirroring SchoolDays*RenderPlan.cpp,
// calibrated 100% to Cross Days' SystemMenu.dll .data tables & System.GPK.
class CrossDaysUiRenderPlans final {
public:
  // Exact SystemMenu.dll .data sprite tables (verified identical in JP & ENG).
  static const std::array<CrossDaysSpriteRecord, 5> &TitleButtonRects() noexcept;
  static const std::array<CrossDaysSpriteRecord, 2> &PopupButtonRects() noexcept;
  static const std::array<CrossDaysSpriteRecord, 14> &MenuBarRects() noexcept;
  static const std::array<CrossDaysSpriteRecord, 10> &
  MenuBarAutoBookAnimRects() noexcept;
  static const std::array<CrossDaysSpriteRecord, 9> &ReplayThumbRects() noexcept;
  static const std::array<CrossDaysSpriteRecord, 5> &BackLogButtonRects() noexcept;
  // Exact CrossDays.exe FUN_00427ac0 + FUN_004285e0/8710 + FUN_00428300 layout
  static SDL_FRect ComputeOriginalChoiceSlotRectBase(int optionCount,
                                                     int optionIndex,
                                                     ResolutionGrid grid) noexcept;

  static UiRenderPlan BuildTitlePlan(const CrossDaysTitleViewState &st,
                                     const CrossDaysUiCatalog &cat);
  static UiRenderPlan BuildPopupPlan(const CrossDaysPopupViewState &st,
                                     const CrossDaysUiCatalog &cat);
  static UiRenderPlan BuildMenuBarPlan(const CrossDaysMenuBarViewState &st,
                                       const CrossDaysUiCatalog &cat);
  static UiRenderPlan BuildSaveLoadPlan(const CrossDaysSaveLoadViewState &st,
                                        const CrossDaysUiCatalog &cat);
  static UiRenderPlan BuildReplayPlan(const CrossDaysReplayViewState &st,
                                      const CrossDaysUiCatalog &cat);
  static UiRenderPlan BuildRouteMapPlan(const CrossDaysRouteMapViewState &st,
                                        const CrossDaysUiCatalog &cat);
  static UiRenderPlan BuildBackLogPlan(const CrossDaysBackLogViewState &st,
                                       const CrossDaysUiCatalog &cat);
  static UiRenderPlan BuildOptionPlan(const CrossDaysOptionViewState &st,
                                      const CrossDaysUiCatalog &cat);
  static UiRenderPlan BuildSomConPlan(const CrossDaysSomConViewState &st,
                                      const CrossDaysUiCatalog &cat);
  static UiRenderPlan BuildDisplayOptionsPlan(
      const CrossDaysDisplayOptionsViewState &st,
      const CrossDaysUiCatalog &cat);
  static UiRenderPlan BuildChoicePlan(const CrossDaysChoiceViewState &st);
  static UiRenderPlan BuildTelopPlan(int episode, float alpha,
                                     bool englishLabels);
};

} // namespace CrossDays
