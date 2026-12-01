#pragma once

#include <Kotonoha/core/Settings.hpp>
#include <Kotonoha/media/upscaling/Upscaler.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace Kotonoha {

// School Days' Windows setup and its in-game Display page share this policy.
// SDL Direct3D12/Direct3D11 can upscale with Linear, but cannot execute the
// GLSL/MPV Anime4K and ArtCNN presets (which require an OpenGL context).
struct SchoolDaysUpscalingPolicy {
  inline static constexpr std::array<const char *, 4> MacRenderers{
      "", "metal", "opengl", "software"};

  static void MacDefaults(EngineSettings &settings) {
    settings.renderer = "metal";
    settings.renderScale = 0.75f;
    settings.upscaling.backend = UpscaleBackend::Auto;
    settings.upscaling.factor = 1.5f;
  }

  static const char *MacRendererLabel(const std::string &renderer) {
    if (renderer.empty()) return "Automatic";
    if (renderer == "metal") return "Metal";
    if (renderer == "opengl") return "OpenGL";
    if (renderer == "software") return "Software";
    return renderer.c_str();
  }

  static bool IsOpenGLRenderer(const std::string &renderer) {
    return renderer == "opengl" || renderer == "opengles2";
  }

  static bool IncompatibleMpvSelection(const EngineSettings &settings) {
    return settings.upscaling.backend == UpscaleBackend::MPV &&
           !IsOpenGLRenderer(settings.renderer);
  }

  static bool IncompatibleMetalFXSelection(const EngineSettings &settings) {
    return settings.upscaling.backend == UpscaleBackend::MetalFX &&
           settings.renderer != "metal";
  }

  // A manual renderer choice wins if made AFTER a shader selection. Keep the
  // preset for a future OpenGL selection, but do not retain an impossible MPV
  // backend that the Engine would silently downgrade only in memory.
  static void SelectRenderer(EngineSettings &settings,
                             std::string renderer) {
    settings.renderer = std::move(renderer);
    if (IncompatibleMpvSelection(settings) ||
        IncompatibleMetalFXSelection(settings))
      settings.upscaling.backend = UpscaleBackend::Auto;
  }

  static void SelectMacBackend(EngineSettings &settings,
                               UpscaleBackend backend) {
    if (backend == UpscaleBackend::MetalFX) {
      settings.renderer = "metal";
      // MetalFX consumes the reduced narrative target. At native render scale
      // there are no pixels to upscale, regardless of the factor selection.
      // An explicit selection enables the effect; later slider edits still win.
      if (settings.renderScale >= 1.0f)
        settings.renderScale = 0.75f;
      if (settings.upscaling.factor <= 1.0f)
        settings.upscaling.factor = 1.5f;
    } else if (backend == UpscaleBackend::MPV)
      settings.renderer = "opengl";
    settings.upscaling.backend = backend;
  }

  // Choosing a GLSL preset is an explicit request to USE that effect, not to
  // save its name while effectively disabling it on Direct3D12 or at 1.0x.
  static void SelectPreset(EngineSettings &settings, UpscalePreset preset) {
    settings.renderer = "opengl";
    settings.upscaling.backend = UpscaleBackend::MPV;
    settings.upscaling.preset = preset;
    settings.upscaling.shaderFiles.clear();
    settings.upscaling.factor = std::max(2.0f, settings.upscaling.factor);
  }

  static bool UsesShaders(const EngineSettings &settings) {
    return settings.upscaling.enabled() &&
           IsOpenGLRenderer(settings.renderer) &&
           (settings.upscaling.backend == UpscaleBackend::MPV ||
            settings.upscaling.backend == UpscaleBackend::Auto);
  }
};

} // namespace Kotonoha
