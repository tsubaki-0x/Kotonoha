// Copyright 2026 Kotonoha contributors. SPDX-License-Identifier: MIT
// Exercises self-contained KTNH_ASSETS_V1 executable asset embedding on Linux
// ELF and macOS Mach-O binaries when patched with tools/embed_executable_assets.py.
#include "SchoolDaysEmbeddedAssets.hpp"
#include "SchoolDaysOverlaySelection.hpp"
#include <Kotonoha/Filesystem/StoragePaths.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}

std::string readText(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  if (!input)
    throw std::runtime_error("Cannot open materialized file: " + path.string());
  return std::string((std::istreambuf_iterator<char>(input)),
                     std::istreambuf_iterator<char>());
}
} // namespace

int main(int argc, char **argv) {
  try {
    const bool expectEmbedded =
        argc >= 2 && std::string(argv[1]) == "--expect-embedded";
    if (!expectEmbedded) {
      SchoolDays::EmbeddedAssets noop;
      require(SchoolDays::ReadEmbeddedAsset("SchoolDaysHQ-Launcher.png").empty(),
              "Unpatched binary must not report embedded assets");
      require(SchoolDays::EmbeddedOverlayRoot().empty(),
              "Unpatched binary must not report embedded overlay");
      std::cout << "SchoolDaysEmbeddedBinaryTest: unpatched no-op PASS\n";
      return 0;
    }

    std::filesystem::path sessionDir;
    {
      SchoolDays::EmbeddedAssets pack;
      const auto rawIcon = SchoolDays::ReadEmbeddedAsset("SchoolDays.png");
      require(rawIcon.size() >= 8 && rawIcon[0] == 0x89 && rawIcon[1] == 'P',
              "ReadEmbeddedAsset(SchoolDays.png) failed");
      const auto launcher =
          Kotonoha::FileResolver::findEngineAsset("SchoolDaysHQ-Launcher.png");
      require(launcher.has_value() && std::filesystem::is_regular_file(*launcher),
              "findEngineAsset(SchoolDaysHQ-Launcher.png) failed");
      const auto marker =
          Kotonoha::FileResolver::findEngineAsset("synthetic-marker.txt");
      require(marker.has_value() && readText(*marker) == "KTNH_EMBED_OK\n",
              "Materialized synthetic-marker.txt mismatch");
      sessionDir = marker->parent_path().parent_path();

      const auto overlay = SchoolDays::EmbeddedOverlayRoot();
      require(!overlay.empty() &&
                  SchoolDays::OverlaySelection::HasDisplayOptions(overlay),
              "EmbeddedOverlayRoot() missing Display Options");
    }
    require(!sessionDir.empty() && !std::filesystem::exists(sessionDir),
            "EmbeddedAssets destructor did not clean up private session");
    require(SchoolDays::EmbeddedOverlayRoot().empty(),
            "EmbeddedOverlayRoot() was not cleared on destructor");
    std::cout << "SchoolDaysEmbeddedBinaryTest: embedded binary pack PASS\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "SchoolDaysEmbeddedBinaryTest FAIL: " << error.what() << '\n';
    return 1;
  }
}
