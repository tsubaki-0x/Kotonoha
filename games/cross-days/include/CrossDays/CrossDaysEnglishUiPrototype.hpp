#pragma once

#include <CrossDays/CrossDaysCmap.hpp>
#include <CrossDays/CrossDaysUiCatalog.hpp>

#include <Kotonoha/core/AssetProvider.hpp>
#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/SDL.hpp>

#include <SDL3_ttf/SDL_ttf.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace CrossDays {

// Mirrors SystemMenu.dll mode FSM identified in A2/A3 (_SystemInit@8 /
// _getNextMode@8), strictly isolated in games/cross-days/.
enum class UiScreenMode : std::uint8_t {
  Title = 0,
  Options,
  ExitConfirm,
  InSceneWithMenuBar,
  ExitConfirmed
};

enum class UiActionKind : std::uint8_t {
  None = 0,
  StartScenePrototype,
  OpenOptions,
  OpenExitConfirm,
  ReturnToPrevious,
  ConfirmExit,
  ToggleOption,
  AdjustVolume,
  ToggleMenuBar,
  MockNotImplemented
};

struct UiActionResult {
  UiActionKind kind = UiActionKind::None;
  UiScreenMode nextMode = UiScreenMode::Title;
  bool isMock = false;
  std::string targetId;
  std::string message;
};

// Disposable in-memory options matching SystemMenu.dll Option::OnSelectButton
// keys (0x10003e40). NEVER reads or writes personal Config.DAT!
struct CrossDaysUiOptionsState {
  float bgmVolume = 0.8f;
  float seVolume = 0.8f;
  float voiceVolume = 1.0f;
  bool masterMuted = false;
  bool menVoiceEnabled = true;
  bool textViewEnabled = true;
  bool skipReadOnly = true;
  bool superSkipEnabled = false;
  bool widescreen16x9 = true;
  bool fullscreen = false;
  int windowWidth = 1280;
  int windowHeight = 720;
  bool autoDrawAlwaysVisible = true; // Retail Config.DAT AutoDraw, default 1
  bool useSom = false;
};

struct UiHitboxRect {
  std::uint8_t cmapId = 0;
  SDL_FRect rect{};
  std::string labelKey;
  std::string actionId;
  bool isMock = false;
};

struct UiScreenLayout {
  UiScreenMode mode = UiScreenMode::Title;
  std::string cmapAssetId;
  bool loadedRetailCmap = false;
  std::int32_t cmapWidth = 1280;
  std::int32_t cmapHeight = 720;
  std::vector<std::uint8_t> cmapUniqueIds;
  std::vector<UiHitboxRect> controls;
};

// Native integrated English UI prototype (REQ-001, A4-M3B).
// Operates strictly over the 21 untouched retail GPKs (System.GPK CMAPs +
// optional backgrounds) plus clean Kotonoha SDL3/SDL_ttf rendered English UI
// controls. Zero dependency on Ini.gpk (patch), Ex01.gpk, SysENGMenu.dll, or
// CrossDaysENG.exe.
//
// Screens implemented:
//  - Title (New Game, Load [Mock], Replay [Mock], Options, Exit)
//  - Options (BGM/SE/Voice volumes, Mute, MenVoice, TextView, Skip, Aspect, Back)
//  - ExitConfirm (Yes / No)
//  - Initial MenuBar overlay (retail MENUBAR CMAP incl. hitbox ID 12)
class CrossDaysEnglishUiPrototype final {
public:
  CrossDaysEnglishUiPrototype(Kotonoha::Engine &engine,
                              std::shared_ptr<Kotonoha::AssetProvider> assets);
  ~CrossDaysEnglishUiPrototype();

  // Loads retail CMAP layouts from System.GPK when available (read-only),
  // falling back cleanly to deterministic 1280x720 synthetic layouts when no
  // retail System.GPK is mounted (e.g. unit tests).
  bool InitializeLayouts();

  UiScreenMode CurrentMode() const noexcept { return mode_; }
  bool IsMenuBarOpen() const noexcept { return menuBarOpen_; }
  void SetMenuBarOpen(bool open) noexcept { menuBarOpen_ = open; }

  CrossDaysUiCatalog &Catalog() noexcept { return catalog_; }
  const CrossDaysUiCatalog &Catalog() const noexcept { return catalog_; }

  const CrossDaysUiOptionsState &Options() const noexcept { return options_; }
  void ApplyOptionsToAudioMixer();

  // Navigation & input dispatch (both pointer hit-test over CMAP/rects and
  // deterministic action ID invocation for keyboard/tests).
  UiActionResult TriggerAction(std::string_view actionId);
  UiActionResult HandlePointerClick(float logicalX, float logicalY);

  // Renders current UI screen (or MenuBar overlay when InSceneWithMenuBar).
  void Render(Kotonoha::RendererRef renderer);

  const UiScreenLayout &LayoutFor(UiScreenMode mode) const;
  const std::string &LastMockNotice() const noexcept { return lastMockNotice_; }

  // Utility: extracts bounding box in 1280x720 coordinates for a CMAP hitbox ID.
  static bool ExtractCmapBoundingBox(const CrossDaysCmap &cmap,
                                     std::uint8_t hitboxId,
                                     SDL_FRect *outRect1280x720);

private:
  bool LoadRetailCmap(const std::vector<std::string> &candidates,
                      CrossDaysCmap *outCmap, std::string *outAssetId) const;
  void BuildTitleLayout();
  void BuildOptionsLayout();
  void BuildExitLayout();
  void BuildMenuBarLayout();
  void DrawTextCentered(Kotonoha::RendererRef renderer, const std::string &text,
                        const SDL_FRect &box, SDL_Color color);

  Kotonoha::Engine &engine_;
  std::shared_ptr<Kotonoha::AssetProvider> assets_;
  CrossDaysUiCatalog catalog_;
  CrossDaysUiOptionsState options_;
  UiScreenMode mode_ = UiScreenMode::Title;
  UiScreenMode returnMode_ = UiScreenMode::Title;
  bool menuBarOpen_ = true;
  std::string lastMockNotice_;

  std::map<UiScreenMode, UiScreenLayout> layouts_;
  std::map<UiScreenMode, CrossDaysCmap> retailCmaps_;

  Kotonoha::TTFSession ttfSession_;
  Kotonoha::SDLHandle<TTF_Font, TTF_CloseFont> titleFont_;
  Kotonoha::SDLHandle<TTF_Font, TTF_CloseFont> uiFont_;
};

} // namespace CrossDays
