#pragma once

#include <filesystem>

namespace SchoolDays::OverlaySelection {

// SDL_GetBasePath() points inside a macOS .app bundle (Contents/MacOS), while
// distributable external assets are siblings of the .app. Resolve that bundle
// layout to the installation root; leave ordinary executable directories
// unchanged on other platforms and in non-bundle test runs.
inline std::filesystem::path InstallationRootFromExecutableBase(
    std::filesystem::path executableBase) {
  if (executableBase.empty()) return {};
  if (executableBase.filename().empty())
    executableBase = executableBase.parent_path();
  executableBase = executableBase.lexically_normal();
  if (executableBase.filename() == "MacOS") {
    const auto contents = executableBase.parent_path();
    const auto bundle = contents.parent_path();
    if (contents.filename() == "Contents" && bundle.extension() == ".app")
      return bundle.parent_path();
  }
  return executableBase;
}

inline bool HasDisplayOptions(const std::filesystem::path &root) {
  std::error_code ec;
  return std::filesystem::is_regular_file(
             root / "System/Option/Option_Display.png", ec) &&
         !ec &&
         std::filesystem::is_regular_file(
             root / "System/Option/Option_Display.cmap", ec) &&
         !ec;
}

// Shared by the launcher validation and gameplay asset provider.
// An explicit --scripts/--asset-overlay/settings path always takes priority.
inline std::filesystem::path Select(const std::filesystem::path &executableRoot,
                                    const std::filesystem::path &requested = {},
                                    bool allowAutomatic = true) {
  if (!requested.empty()) return requested;
  if (!allowAutomatic) return {};
  if (executableRoot.empty()) return {};
  for (const char *folder : {"overlay", "display-options"}) {
    const auto candidate = executableRoot / folder;
    if (HasDisplayOptions(candidate)) return candidate;
  }
  return {};
}

} // namespace SchoolDays::OverlaySelection
