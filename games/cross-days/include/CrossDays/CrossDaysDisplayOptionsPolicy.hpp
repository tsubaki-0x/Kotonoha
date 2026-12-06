#pragma once

#include <Kotonoha/components/DisplayModeCatalog.hpp>
#include <Kotonoha/core/Settings.hpp>

#include <cmath>
#include <filesystem>
#include <vector>

namespace CrossDays::DisplayOptionsPolicy {

inline bool ShouldUseStoredDisplayProfile(bool hasStoredSettings) noexcept {
  // The app-isolated Kotonoha profile is the authoritative display source once
  // it exists. Config.DAT's legacy FullScreen bit is only a first-run fallback.
  return hasStoredSettings;
}

inline bool SameDisplayGeometry(const Kotonoha::EngineSettings &a,
                                const Kotonoha::EngineSettings &b) noexcept {
  const auto sameRefresh = [](float lhs, float rhs) {
    return std::isfinite(lhs) && std::isfinite(rhs) &&
           std::abs(lhs - rhs) <= 0.01f;
  };
  if (a.mode != b.mode || a.display != b.display)
    return false;
  if (a.mode == Kotonoha::WindowMode::Windowed)
    return a.width == b.width && a.height == b.height;
  return a.fullscreenWidth == b.fullscreenWidth &&
         a.fullscreenHeight == b.fullscreenHeight &&
         sameRefresh(a.refreshRate, b.refreshRate);
}

inline bool RequiresKeepRevert(const Kotonoha::EngineSettings &before,
                               const Kotonoha::EngineSettings &after) noexcept {
  return !SameDisplayGeometry(before, after);
}

// Mirrors the School Days Display Options resolution contract without taking
// a dependency on games/school-days. A borderless selection only promotes to
// Exclusive when the chosen physical mode differs materially from the native
// desktop mode; 59.94/60.00 Hz is treated as the same desktop refresh.
inline bool SelectResolution(Kotonoha::EngineSettings &settings,
                             Kotonoha::DisplayModeChoice selected,
                             int desktopWidth, int desktopHeight,
                             float desktopRefreshRate) {
  if (selected.width < 320 || selected.height < 240 ||
      selected.width > 16384 || selected.height > 16384 ||
      !std::isfinite(selected.refreshRate) || selected.refreshRate <= 0.0f ||
      selected.refreshRate > 1000.0f) {
    return false;
  }

  if (settings.mode == Kotonoha::WindowMode::Windowed) {
    settings.width = selected.width;
    settings.height = selected.height;
  } else if (settings.mode == Kotonoha::WindowMode::Borderless &&
             (selected.width != desktopWidth ||
              selected.height != desktopHeight ||
              (std::isfinite(desktopRefreshRate) && desktopRefreshRate > 0.0f &&
               std::abs(selected.refreshRate - desktopRefreshRate) > 0.75f))) {
    settings.mode = Kotonoha::WindowMode::Exclusive;
  }

  settings.fullscreenWidth = selected.width;
  settings.fullscreenHeight = selected.height;
  settings.refreshRate = selected.refreshRate;
  return true;
}

// DisplayModeCatalog::FindSelected intentionally falls back to the first
// available mode when the current window size is not in the physical mode
// list. That fallback is useful to generic callers but must not be presented
// as the user's current mode in Display Options.
inline int FindExactSelectedModeIndex(
    const std::vector<Kotonoha::DisplayModeChoice> &modes, int width,
    int height, float refreshRate) {
  const int candidate =
      Kotonoha::DisplayModeCatalog::FindSelected(modes, width, height,
                                                 refreshRate);
  if (candidate < 0 || static_cast<std::size_t>(candidate) >= modes.size())
    return -1;
  const auto &mode = modes[static_cast<std::size_t>(candidate)];
  if (mode.width != width || mode.height != height)
    return -1;
  if (std::isfinite(refreshRate) && refreshRate > 0.0f &&
      (!std::isfinite(mode.refreshRate) ||
       std::abs(mode.refreshRate - refreshRate) > 0.75f)) {
    return -1;
  }
  return candidate;
}

inline bool IsExactDisplayModeAvailable(
    const std::vector<Kotonoha::DisplayModeChoice> &modes, int width,
    int height, float refreshRate) {
  return FindExactSelectedModeIndex(modes, width, height, refreshRate) >= 0;
}

// The Cross Days page intentionally exposes only built-in shader presets.
// Sanitize the app-isolated Engine settings file before Engine construction so
// an old/custom shaderFiles entry cannot be loaded for the first rendered frame.
// Also refresh the resolved overlay path when the app was moved to another
// build directory, while preserving every other Engine setting.
inline bool SanitizeStartupSettingsFile(
    const std::filesystem::path &settingsPath,
    const Kotonoha::EngineSettings &defaults) {
  if (settingsPath.empty() || !std::filesystem::exists(settingsPath))
    return false;

  Kotonoha::EngineSettings settings =
      Kotonoha::EngineSettings::load(settingsPath.string(), defaults);
  bool changed = false;
  if (!settings.upscaling.shaderFiles.empty()) {
    settings.upscaling.shaderFiles.clear();
    changed = true;
  }
  if (settings.assetOverlayPath != defaults.assetOverlayPath) {
    settings.assetOverlayPath = defaults.assetOverlayPath;
    changed = true;
  }
  if (settings.assetOverlayName != defaults.assetOverlayName) {
    settings.assetOverlayName = defaults.assetOverlayName;
    changed = true;
  }
  if (!defaults.assetOverlayName.empty() &&
      !defaults.assetOverlayPath.empty()) {
    auto &selectedOverlay = settings.assetOverlays[defaults.assetOverlayName];
    if (selectedOverlay != defaults.assetOverlayPath) {
      selectedOverlay = defaults.assetOverlayPath;
      changed = true;
    }
  }
  if (changed)
    settings.save(settingsPath.string());
  return changed;
}

} // namespace CrossDays::DisplayOptionsPolicy
