#pragma once

#include <CrossDays/CrossDaysCmap.hpp>
#include <CrossDays/CrossDaysUiCatalog.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>

#include <Kotonoha/core/AssetProvider.hpp>
#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/SDL.hpp>
#include <Kotonoha/media/MediaPlayer.hpp>

#include <SDL3_ttf/SDL_ttf.h>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace CrossDays {

enum class UiSfxKind : std::uint8_t {
  Cancel = 0, // Se/SYS/SECANCEL.OGG (host+0x40(0))
  Select = 1, // Se/SYS/SESELECT.OGG (host+0x40(1))
  Click = 2   // Se/SYS/SECLICK.OGG  (host+0x40(2))
};

// Reconciled English UI localization entry (REQ-001 + REQ-005).
// Maps each untouched retail System.GPK surface to its localization strategy
// without requiring Ex01.gpk, patch Ini.gpk, SysENGMenu.dll, or CrossDaysENG.exe.
struct UiLocalizationSurfaceEntry {
  std::string retailPath;
  std::string patchEngReference;
  int expectedWidth = 0;
  int expectedHeight = 0;
  bool requiresTextOverlay = false;
  std::string strategy;
};

// Faithful asset-driven UI resolver & presenter helper (A5-B1).
//  - Loads untouched retail System.GPK PNGs & CMAPs directly from the player's
//    21 retail GPKs (zero dependency on Ex01.gpk / patch files).
//  - Projects 800x450 authored sprite records via exact FUN_10005730 math.
//  - Renders authentic retail chrome + _CHIP.PNG hover/active/disabled crops,
//    compositing clean native English labels when uiLanguage != "ja".
//  - Plays real retail UI SFX from Se.GPK (SeCancel / SeSelect / SeClick).
class CrossDaysUiSurfaceResolver final {
public:
  CrossDaysUiSurfaceResolver(Kotonoha::Engine &engine,
                             std::shared_ptr<Kotonoha::AssetProvider> assets);
  ~CrossDaysUiSurfaceResolver();

  CrossDaysUiSurfaceResolver(const CrossDaysUiSurfaceResolver &) = delete;
  CrossDaysUiSurfaceResolver &
  operator=(const CrossDaysUiSurfaceResolver &) = delete;

  void Shutdown();
  void ClearCmapCache() {
    cmapCache_.clear();
    originalTextureCache_.clear();
  }

  static const char *UiSfxAssetId(UiSfxKind kind) noexcept;

  // Resolves a System.GPK logical path case-insensitively (e.g.
  // "System/Title/Title.png" or "TITLE/TITLE.PNG").
  std::string ResolveSystemAsset(std::string_view logicalPath) const;

  // Resolves and caches a retail .CMAP matching the active resolution grid
  // (e.g. "TITLE/TITLE" -> "System/TITLE/TITLE_WIDE_FULL.CMAP").
  const CrossDaysCmap *LoadCmapForGrid(std::string_view baseStem,
                                       ResolutionGrid grid);

  // Resolves MenuBar CMAP for the active grid (always from retail System.GPK,
  // preserving hitbox ID 12 and avoiding patch typo MenuNar_Wide_Full.cmap).
  const CrossDaysCmap *LoadMenuBarCmap(ResolutionGrid grid);

  // Resolves Select_1 / Select_2 CMAP for Full (1280x720) or Note (1024x576).
  const CrossDaysCmap *LoadSelectCmap(int choiceCount, ResolutionGrid grid);

  // Executes an ordered UiRenderPlan onto the SDL renderer with exact alpha
  // blending, source cropping, resolution projection, and optional English
  // localized text overlays (REQ-001).
  void ExecutePlan(Kotonoha::RendererRef renderer, const UiRenderPlan &plan,
                   ResolutionGrid grid, bool enableEnglishOverlays,
                   TTF_Font *uiFont, TTF_Font *smallFont,
                   float screenFadeAlpha = 1.0f,
                   TTF_Font *largeFont = nullptr);

  // Triggers real retail UI sound effects from Se.GPK on the "se" audio channel.
  bool PlayUiSfx(UiSfxKind kind, Kotonoha::RendererRef renderer);
  void UpdateUiSfx(Kotonoha::RendererRef renderer);

  // Exact CrossDays.exe FUN_00412c60 (host+0x44) + FUN_00412ab0 +
  // SystemMenu.dll FUN_1000ee90/FUN_1000dc30 41-note MenuBar musical chime
  // pool: 8 concurrent one-shot slots on channel "se" (SeVolume + Mute),
  // rate 1.0f, never interrupting already playing notes.
  static constexpr std::size_t kMenuBarNotePoolSize = 8u;
  static constexpr int kMenuBarNoteCount = 41;
  static std::string MenuBarNoteAssetId(int noteNumber1Based);
  int PlayMenuBarNote(int noteNumber1Based, Kotonoha::RendererRef renderer,
                      std::string *resolvedAssetOut = nullptr);
  void UpdateMenuBarNotes(Kotonoha::RendererRef renderer);
  std::size_t ActiveMenuBarNoteSlotCount() const noexcept;
  std::size_t PeakMenuBarNoteSlotCount() const noexcept {
    return peakMenuBarNoteSlots_;
  }
  std::size_t MenuBarNoteTriggerCount() const noexcept {
    return menuBarNoteTriggerCount_;
  }

  // Returns the audited reconciliation table of all 20 retail UI surface
  // families (matching a5-english-ui-manifest.json).
  static const std::vector<UiLocalizationSurfaceEntry> &
  CanonicalLocalizationManifest();

  std::size_t LoadedCmapCount() const noexcept { return cmapCache_.size(); }
  std::size_t SfxTriggerCount() const noexcept { return sfxTriggerCount_; }

private:
  SDL_Texture *ResolveTexture(Kotonoha::RendererRef renderer,
                              std::string_view logicalPath,
                              bool forceLayer1Original = false);

  Kotonoha::Engine &engine_;
  std::shared_ptr<Kotonoha::AssetProvider> assets_;
  std::map<std::string, CrossDaysCmap> cmapCache_;
  std::map<std::string, Kotonoha::TexturePtr> originalTextureCache_;
  std::unique_ptr<Kotonoha::MediaPlayer> sfxPlayer_;
  std::array<std::unique_ptr<Kotonoha::MediaPlayer>, kMenuBarNotePoolSize>
      menuBarNoteSlots_;
  std::size_t sfxTriggerCount_ = 0u;
  std::size_t menuBarNoteTriggerCount_ = 0u;
  std::size_t peakMenuBarNoteSlots_ = 0u;
};

} // namespace CrossDays
