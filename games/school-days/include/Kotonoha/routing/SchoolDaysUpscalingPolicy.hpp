#pragma once

#include <Kotonoha/core/Settings.hpp>
#include <Kotonoha/media/upscaling/Upscaler.hpp>

#include <algorithm>
#include <array>
#include <string>
#include <utility>

namespace Kotonoha {

// School Days' desktop setup and its in-game Display page share this policy.
// SDL Direct3D12/Direct3D11/Metal can upscale with Linear or MetalFX, while
// GLSL/MPV Anime4K and ArtCNN presets require an OpenGL/OpenGL ES context.
struct SchoolDaysUpscalingPolicy {
  inline static constexpr std::array<const char *, 4> MacRenderers{
      "", "metal", "opengl", "software"};

  // Linux desktop supports OpenGL (with MPV/GLSL) and Software. Do not
  // advertise Vulkan or other untested backends.
  inline static constexpr std::array<const char *, 3> LinuxRenderers{
      "", "opengl", "software"};

  // Windows desktop supports OpenGL (for MPV/GLSL), Direct3D12, Direct3D11,
  // and Software. Exclude experimental SDL3 GPU/Vulkan and legacy D3D9.
  inline static constexpr std::array<const char *, 5> WindowsRenderers{
      "", "opengl", "direct3d12", "direct3d11", "software"};

  static void MacDefaults(EngineSettings &settings) {
    settings.renderer = "metal";
    settings.renderScale = 0.75f;
    settings.upscaling.backend = UpscaleBackend::Auto;
    settings.upscaling.factor = 1.5f;
  }

  static void LinuxDefaults(EngineSettings &settings) {
    settings.renderer = "opengl";
    settings.mode = WindowMode::Borderless;
    settings.vsync = true;
    settings.upscaling.backend = UpscaleBackend::Auto;
    settings.upscaling.preset = UpscalePreset::ArtCNN;
    settings.upscaling.factor = 1.5f;
  }

  static void IosDefaults(EngineSettings &settings) {
    settings.renderer = "metal";
    settings.mode = WindowMode::Borderless;
    settings.vsync = true;
    settings.renderScale = 0.75f;
    settings.upscaling.backend = UpscaleBackend::Auto;
    settings.upscaling.factor = 1.0f;
  }

  static const char *MacRendererLabel(const std::string &renderer) {
    if (renderer.empty()) return "Automatic";
    if (renderer == "metal") return "Metal";
    if (renderer == "opengl") return "OpenGL";
    if (renderer == "software") return "Software";
    return renderer.c_str();
  }

  static const char *LinuxRendererLabel(const std::string &renderer) {
    if (renderer.empty()) return "Automatic";
    if (renderer == "opengl") return "OpenGL";
    if (renderer == "software") return "Software";
    return renderer.c_str();
  }

  static bool IsAllowedWindowsRenderer(const std::string &renderer) {
    return std::find(WindowsRenderers.begin(), WindowsRenderers.end(),
                     renderer) != WindowsRenderers.end();
  }

  static const char *WindowsRendererLabel(const std::string &renderer) {
    if (renderer.empty()) return "Automatic";
    if (renderer == "opengl") return "OpenGL";
    if (renderer == "direct3d12") return "Direct3D 12";
    if (renderer == "direct3d11") return "Direct3D 11";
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
  // or MetalFX backend that the Engine would silently downgrade only in memory.
  static void SelectRenderer(EngineSettings &settings,
                             std::string renderer) {
    settings.renderer = std::move(renderer);
#if !defined(__APPLE__)
    if (settings.renderer == "software")
      settings.vsync = false;
#endif
    if (IncompatibleMpvSelection(settings) ||
        IncompatibleMetalFXSelection(settings))
      settings.upscaling.backend = UpscaleBackend::Auto;
  }

  static void SelectMacBackend(EngineSettings &settings,
                               UpscaleBackend backend) {
    if (backend == UpscaleBackend::MetalFX) {
      settings.renderer = "metal";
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
