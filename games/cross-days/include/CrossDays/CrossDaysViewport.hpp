#pragma once

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdint>

namespace CrossDays {

enum class ResolutionGrid : std::uint8_t {
  Res800x600 = 0,  // 4:3 classic letterboxed
  Res800x450 = 1,  // 16:9 compact
  Res1024x576 = 2, // 16:9 notebook
  Res1280x720 = 3  // 16:9 native HD design space
};

struct ResolutionSpec {
  ResolutionGrid grid = ResolutionGrid::Res1280x720;
  int width = 1280;
  int height = 720;
  const char *label = "1280x720";
  bool widescreen = true;
};

struct ViewportTransform {
  int windowWidth = 1280;
  int windowHeight = 720;
  SDL_FRect fittedRect{0.0f, 0.0f, 1280.0f, 720.0f};
  float scaleX = 1.0f;
  float scaleY = 1.0f;
  bool hasLetterbox = false;

  // Converts physical window/touch coordinates to logical 1280x720 UI space.
  bool WindowToLogical(float wx, float wy, float *lx, float *ly) const noexcept {
    if (lx == nullptr || ly == nullptr || fittedRect.w <= 0.0f ||
        fittedRect.h <= 0.0f) {
      return false;
    }
    if (wx < fittedRect.x || wx > fittedRect.x + fittedRect.w ||
        wy < fittedRect.y || wy > fittedRect.y + fittedRect.h) {
      return false;
    }
    *lx = (wx - fittedRect.x) * (1280.0f / fittedRect.w);
    *ly = (wy - fittedRect.y) * (720.0f / fittedRect.h);
    return true;
  }

  // Converts logical 1280x720 coordinates into CMAP grid coordinates.
  static void LogicalToCmap(float lx, float ly, int cmapW, int cmapH, int *cx,
                            int *cy) noexcept {
    if (cx != nullptr) {
      const float sx = (lx / 1280.0f) * static_cast<float>(cmapW);
      *cx = std::clamp(static_cast<int>(sx), 0, std::max(0, cmapW - 1));
    }
    if (cy != nullptr) {
      const float sy = (ly / 720.0f) * static_cast<float>(cmapH);
      *cy = std::clamp(static_cast<int>(sy), 0, std::max(0, cmapH - 1));
    }
  }
};

inline ResolutionSpec GetResolutionSpec(ResolutionGrid g) noexcept {
  switch (g) {
  case ResolutionGrid::Res800x600:
    return {g, 800, 600, "800x600", false};
  case ResolutionGrid::Res800x450:
    return {g, 800, 450, "800x450", true};
  case ResolutionGrid::Res1024x576:
    return {g, 1024, 576, "1024x576", true};
  case ResolutionGrid::Res1280x720:
  default:
    return {ResolutionGrid::Res1280x720, 1280, 720, "1280x720", true};
  }
}

inline ResolutionGrid ResolutionGridFromDims(int w, int h) noexcept {
  if (w == 800 && h == 600)
    return ResolutionGrid::Res800x600;
  if (w == 800 && h == 450)
    return ResolutionGrid::Res800x450;
  if (w == 1024 && h == 576)
    return ResolutionGrid::Res1024x576;
  return ResolutionGrid::Res1280x720;
}

inline ViewportTransform ComputeViewportTransform(int winW, int winH) noexcept {
  ViewportTransform t;
  t.windowWidth = std::max(1, winW);
  t.windowHeight = std::max(1, winH);
  constexpr float kTargetAspect = 1280.0f / 720.0f;
  const float curAspect =
      static_cast<float>(t.windowWidth) / static_cast<float>(t.windowHeight);
  if (curAspect > kTargetAspect + 1e-4f) {
    // Pillarbox
    const float fw = static_cast<float>(t.windowHeight) * kTargetAspect;
    t.fittedRect = {(static_cast<float>(t.windowWidth) - fw) * 0.5f, 0.0f, fw,
                    static_cast<float>(t.windowHeight)};
    t.hasLetterbox = true;
  } else if (curAspect < kTargetAspect - 1e-4f) {
    // Letterbox (e.g. 800x600 -> 800x450 centered with 75px top/bottom bars)
    const float fh = static_cast<float>(t.windowWidth) / kTargetAspect;
    t.fittedRect = {0.0f, (static_cast<float>(t.windowHeight) - fh) * 0.5f,
                    static_cast<float>(t.windowWidth), fh};
    t.hasLetterbox = true;
  } else {
    t.fittedRect = {0.0f, 0.0f, static_cast<float>(t.windowWidth),
                    static_cast<float>(t.windowHeight)};
    t.hasLetterbox = false;
  }
  t.scaleX = t.fittedRect.w / 1280.0f;
  t.scaleY = t.fittedRect.h / 720.0f;
  return t;
}

} // namespace CrossDays
