#pragma once

#include <CrossDays/CrossDaysViewport.hpp>

#include <SDL3/SDL.h>

#include <cstdint>
#include <string>
#include <vector>

namespace CrossDays {

// Exact SystemMenu.dll FUN_10005730 resolution layout mapping from the
// 800x450 authored UI canvas onto Cross Days' four supported display grids:
//   800x600  (Standard 4:3): scale = 1.00f, yOffset = 75.0f
//   800x450  (Wide):         scale = 1.00f, yOffset =  0.0f
//   1024x576 (Wide Note):    scale = 1.28f, yOffset =  0.0f
//   1280x720 (Wide Full):    scale = 1.60f, yOffset =  0.0f
struct CrossDaysUiLayout {
  ResolutionGrid grid = ResolutionGrid::Res1280x720;
  float scale = 1.60f;
  float yOffset = 0.0f;
  int width = 1280;
  int height = 720;
  const char *cmapSuffix = "_WIDE_FULL";

  static constexpr float kBaseWidth = 800.0f;
  static constexpr float kBaseHeight = 450.0f;

  static constexpr CrossDaysUiLayout ForGrid(ResolutionGrid grid) noexcept {
    switch (grid) {
    case ResolutionGrid::Res800x600:
      return {grid, 1.00f, 75.0f, 800, 600, ""};
    case ResolutionGrid::Res800x450:
      return {grid, 1.00f, 0.0f, 800, 450, "_WIDE"};
    case ResolutionGrid::Res1024x576:
      return {grid, 1.28f, 0.0f, 1024, 576, "_WIDE_NOTE"};
    case ResolutionGrid::Res1280x720:
    default:
      return {ResolutionGrid::Res1280x720, 1.60f, 0.0f, 1280, 720, "_WIDE_FULL"};
    }
  }

  // Projects an 800x450 authored rect onto the active grid's pixel coordinates.
  SDL_FRect Project(float dx, float dy, float w, float h) const noexcept {
    return {dx * scale, (dy + yOffset) * scale, w * scale, h * scale};
  }

  // Project the complete selected retail grid to the presentation canvas.
  // Standard: 800x600 -> 1280x720, preserving the 75px top/bottom bands
  // but filling the entire width, as explicitly requested in owner V2 QA.
  SDL_FRect ProjectToLogical1280x720(float dx, float dy, float w,
                                     float h) const noexcept {
    const float sx = 1280.0f / static_cast<float>(width);
    const float sy = 720.0f / static_cast<float>(height);
    const SDL_FRect p = Project(dx, dy, w, h);
    return {p.x * sx, p.y * sy, p.w * sx, p.h * sy};
  }

  // Exact inverse for physical CMAP pixel coordinates, including the
  // Standard bands (the native choice can extend into the bottom band).
  bool Logical1280x720ToGridPixel(float lx, float ly, int *outX,
                                  int *outY) const noexcept {
    const float gx = lx * static_cast<float>(width) / 1280.0f;
    const float gy = ly * static_cast<float>(height) / 720.0f;
    if (gx < 0.0f || gy < 0.0f || gx >= static_cast<float>(width) ||
        gy >= static_cast<float>(height)) return false;
    if (outX) *outX = static_cast<int>(gx);
    if (outY) *outY = static_cast<int>(gy);
    return true;
  }

};

// Exact 24-byte {dx, dy, w, h, sx, sy} sprite record layout from SystemMenu.dll
// .data tables (proven 100% identical between SystemMenu.dll & SysENGMenu.dll).
struct CrossDaysSpriteRecord {
  float dx = 0.0f;
  float dy = 0.0f;
  float w = 0.0f;
  float h = 0.0f;
  float sx = 0.0f;
  float sy = 0.0f;
};

enum class UiDrawKind : std::uint8_t {
  FullTexture = 0,
  SpriteCrop,
  SolidRect,
  LocalizedCaption
};

struct UiDrawOp {
  UiDrawKind kind = UiDrawKind::FullTexture;
  std::string textureAssetId;
  SDL_FRect src{};
  SDL_FRect dstBase{}; // Authored 800x450 coordinates
  bool hasSrc = false;
  bool forceLayer1Original = false;
  std::uint8_t alpha = 255u;
  SDL_Color color{255, 255, 255, 255};
  SDL_Color bgTint{0, 0, 0, 0};
  std::string text;
  bool centered = true;
  int fontSizePx = 15;
  bool dropShadow = true;
};

struct UiRenderPlan {
  std::string screenId;
  std::string cmapAssetId;
  std::vector<UiDrawOp> ops;
};

} // namespace CrossDays
