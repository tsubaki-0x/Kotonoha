#pragma once

#include <Kotonoha/media/upscaling/Upscaler.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace Kotonoha {

// Select the MetalFX intermediate dimensions for a whole-frame upscale.
// The configured factor is a maximum scale, while the fitted physical
// presentation is a hard per-axis cap. A zero result means the source cannot
// be enlarged on both axes (including factor == 1), so no MetalFX target should
// be allocated. The returned pixel dimensions may represent non-integer scale
// ratios relative to the source.
inline SDL_Point CalculateMetalFXOutputSize(int sourceWidth, int sourceHeight,
                                            float presentationWidth,
                                            float presentationHeight,
                                            float heightScale, float factor) {
  if (sourceWidth <= 0 || sourceHeight <= 0 ||
      !std::isfinite(presentationWidth) ||
      !std::isfinite(presentationHeight) || !std::isfinite(heightScale) ||
      !std::isfinite(factor) || presentationWidth <= 0.0f ||
      presentationHeight <= 0.0f || heightScale <= 0.0f ||
      heightScale > 1.0f || factor <= 1.0f)
    return {};

  const double maxWidth = std::min(
      static_cast<double>(presentationWidth),
      static_cast<double>(sourceWidth) * factor);
  const double maxHeight = std::min(
      static_cast<double>(presentationHeight) * heightScale,
      static_cast<double>(sourceHeight) * factor);
  if (maxWidth > std::numeric_limits<int>::max() ||
      maxHeight > std::numeric_limits<int>::max())
    return {};

  // These are hard upper bounds, so discard fractional pixels rather than
  // rounding above either the configured factor or physical presentation.
  const int outputWidth = static_cast<int>(std::floor(maxWidth));
  const int outputHeight = static_cast<int>(std::floor(maxHeight));
  if (outputWidth <= sourceWidth || outputHeight <= sourceHeight)
    return {};
  return {outputWidth, outputHeight};
}

class MetalFXUpscaler final : public Upscaler {
protected:
  void configureBackend(const UpscaleSettings &value) override;
  bool renderInto(TextureRef input, TextureRef output) override;
  void clearBackendCache() override;
  SDL_PixelFormat workingFormat() const override;

public:
  explicit MetalFXUpscaler(RendererRef renderer);
  ~MetalFXUpscaler() override;
  UpscaleBackend backend() const override;
  bool isAvaliable() const override;
  static bool isAvaliable(RendererRef renderer);
};

// Apply MetalFX to a WHOLE rendered frame, once per presented frame.
//
// MetalFX is a temporal spatial scaler: it must see the complete composed
// scene. It is therefore never used by RenderUpscaledTexture()/Rotated(),
// which draw textures individually and now use the plain SDL path while the
// MetalFX backend is active. Hosts that select MetalFX must wire this helper
// into their frame presentation instead, in this order:
//
//   1. Render the entire low-resolution scene into `source` (a target texture
//      at the logical/scaled render size).
//   2. Call UpscaleWholeFrameWithMetalFX(renderer, source, output) once, where
//      `output` is a target texture sized up to the configured factor and
//      capped by the fitted physical presentation (it must be strictly larger
//      than `source` on both axes).
//   3. Present `output` with SDL_RenderTexture() across the full presentation;
//      SDL's linear sampler fills any remaining gap to the physical size.
//
// Guarantees: safe to call on any renderer; returns false without throwing
// when MetalFX is unavailable (software renderer, unsupported OS/SDK or a
// build with the upscaler disabled). In that case present `source` directly
// and let SDL apply ordinary scaling. Initializes the MetalFX device on
// demand, so no MetalFXUpscaler instance is required. The temporal scaler
// cache is reused across calls for identical input/output dimensions.
bool UpscaleWholeFrameWithMetalFX(SDL_Renderer *renderer, SDL_Texture *source,
                                  SDL_Texture *output);

} // namespace Kotonoha
