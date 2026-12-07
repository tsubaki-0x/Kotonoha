#pragma once

#include <algorithm>
#include <cmath>

namespace SchoolDays::LauncherTheme {

struct Rgba {
  float r = 0.0f;
  float g = 0.0f;
  float b = 0.0f;
  float a = 1.0f;
};

struct OptionsLightPalette {
  Rgba text{0.11f, 0.16f, 0.22f, 1.0f};
  Rgba textDisabled{0.36f, 0.43f, 0.49f, 1.0f};
  Rgba textSelectedBg{0.73f, 0.86f, 0.95f, 0.70f};
  Rgba childBg{0.974f, 0.978f, 0.982f, 1.0f};
  // Dropdown menus (BeginCombo/Combo) and tooltips render inside popup windows.
  // Explicitly override PopupBg so light Options text never sits on the dark
  // engine default popup background.
  Rgba popupBg{0.992f, 0.995f, 1.0f, 1.0f};
  Rgba frameBg{0.99f, 0.995f, 1.0f, 1.0f};
  Rgba frameBgHovered{0.91f, 0.95f, 0.985f, 1.0f};
  Rgba frameBgActive{0.84f, 0.91f, 0.975f, 1.0f};
  Rgba button{0.91f, 0.93f, 0.95f, 1.0f};
  Rgba buttonHovered{0.81f, 0.90f, 0.97f, 1.0f};
  Rgba buttonActive{0.72f, 0.84f, 0.96f, 1.0f};
  Rgba header{0.82f, 0.90f, 0.96f, 1.0f};
  Rgba headerHovered{0.73f, 0.86f, 0.95f, 1.0f};
  Rgba headerActive{0.64f, 0.80f, 0.93f, 1.0f};
  Rgba tab{0.90f, 0.93f, 0.96f, 1.0f};
  Rgba tabHovered{0.81f, 0.90f, 0.97f, 1.0f};
  Rgba tabSelected{0.98f, 0.99f, 1.0f, 1.0f};
  Rgba border{0.76f, 0.79f, 0.83f, 1.0f};
  Rgba separator{0.78f, 0.82f, 0.87f, 1.0f};
  Rgba separatorHovered{0.35f, 0.57f, 0.76f, 1.0f};
  Rgba separatorActive{0.11f, 0.39f, 0.62f, 1.0f};
  Rgba checkMark{0.11f, 0.39f, 0.62f, 1.0f};
  Rgba sliderGrab{0.11f, 0.39f, 0.62f, 1.0f};
  Rgba sliderGrabActive{0.08f, 0.30f, 0.50f, 1.0f};
  Rgba scrollbarBg{0.93f, 0.95f, 0.97f, 1.0f};
  Rgba scrollbarGrab{0.74f, 0.80f, 0.86f, 1.0f};
  Rgba scrollbarGrabHovered{0.58f, 0.68f, 0.78f, 1.0f};
  Rgba scrollbarGrabActive{0.42f, 0.56f, 0.70f, 1.0f};
};

struct LanguageSelectorDarkPalette {
  Rgba frameBg{0.055f, 0.19f, 0.33f, 0.96f};
  Rgba frameBgHovered{0.13f, 0.35f, 0.54f, 1.0f};
  Rgba frameBgActive{0.10f, 0.28f, 0.47f, 1.0f};
  Rgba button{0.055f, 0.19f, 0.33f, 0.96f};
  Rgba buttonHovered{0.13f, 0.35f, 0.54f, 1.0f};
  Rgba buttonActive{0.10f, 0.28f, 0.47f, 1.0f};
  Rgba popupBg{0.055f, 0.19f, 0.33f, 0.98f};
  Rgba header{0.16f, 0.42f, 0.64f, 1.0f};
  Rgba headerHovered{0.22f, 0.50f, 0.72f, 1.0f};
  Rgba headerActive{0.12f, 0.34f, 0.54f, 1.0f};
  Rgba border{0.32f, 0.54f, 0.73f, 0.95f};
  Rgba text{1.0f, 1.0f, 1.0f, 1.0f};
  Rgba textDisabled{0.78f, 0.88f, 0.96f, 1.0f};
  Rgba scrollbarBg{0.04f, 0.14f, 0.25f, 1.0f};
  Rgba scrollbarGrab{0.22f, 0.46f, 0.67f, 1.0f};
  Rgba scrollbarGrabHovered{0.30f, 0.56f, 0.78f, 1.0f};
  Rgba scrollbarGrabActive{0.38f, 0.64f, 0.85f, 1.0f};
};

inline constexpr OptionsLightPalette kOptionsLightPalette{};
inline constexpr LanguageSelectorDarkPalette kLanguageSelectorDarkPalette{};

inline float srgbToLinear(float channel) {
  const float c = std::clamp(channel, 0.0f, 1.0f);
  if (c <= 0.04045f) return c / 12.92f;
  return std::pow((c + 0.055f) / 1.055f, 2.4f);
}

inline float relativeLuminance(const Rgba &color) {
  return 0.2126f * srgbToLinear(color.r) + 0.7152f * srgbToLinear(color.g) +
         0.0722f * srgbToLinear(color.b);
}

// WCAG 2.1 contrast ratio in [1.0, 21.0].
inline float contrastRatio(const Rgba &foreground, const Rgba &background) {
  const float l1 = relativeLuminance(foreground);
  const float l2 = relativeLuminance(background);
  const float lighter = std::max(l1, l2);
  const float darker = std::min(l1, l2);
  return (lighter + 0.05f) / (darker + 0.05f);
}

#if defined(IMGUI_VERSION)
struct PushedStyleCounts {
  int colors = 0;
  int vars = 0;
};

inline ImVec4 toImVec4(const Rgba &c) { return ImVec4(c.r, c.g, c.b, c.a); }

inline PushedStyleCounts pushOptionsLightTheme(
    const OptionsLightPalette &p = kOptionsLightPalette) {
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 2.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 3.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);

  ImGui::PushStyleColor(ImGuiCol_Text, toImVec4(p.text));
  ImGui::PushStyleColor(ImGuiCol_TextDisabled, toImVec4(p.textDisabled));
  ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, toImVec4(p.textSelectedBg));
  ImGui::PushStyleColor(ImGuiCol_ChildBg, toImVec4(p.childBg));
  ImGui::PushStyleColor(ImGuiCol_PopupBg, toImVec4(p.popupBg));
  ImGui::PushStyleColor(ImGuiCol_FrameBg, toImVec4(p.frameBg));
  ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, toImVec4(p.frameBgHovered));
  ImGui::PushStyleColor(ImGuiCol_FrameBgActive, toImVec4(p.frameBgActive));
  ImGui::PushStyleColor(ImGuiCol_Button, toImVec4(p.button));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, toImVec4(p.buttonHovered));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, toImVec4(p.buttonActive));
  ImGui::PushStyleColor(ImGuiCol_Header, toImVec4(p.header));
  ImGui::PushStyleColor(ImGuiCol_HeaderHovered, toImVec4(p.headerHovered));
  ImGui::PushStyleColor(ImGuiCol_HeaderActive, toImVec4(p.headerActive));
  ImGui::PushStyleColor(ImGuiCol_Tab, toImVec4(p.tab));
  ImGui::PushStyleColor(ImGuiCol_TabHovered, toImVec4(p.tabHovered));
  ImGui::PushStyleColor(ImGuiCol_TabSelected, toImVec4(p.tabSelected));
  ImGui::PushStyleColor(ImGuiCol_Border, toImVec4(p.border));
  ImGui::PushStyleColor(ImGuiCol_Separator, toImVec4(p.separator));
  ImGui::PushStyleColor(ImGuiCol_SeparatorHovered,
                        toImVec4(p.separatorHovered));
  ImGui::PushStyleColor(ImGuiCol_SeparatorActive, toImVec4(p.separatorActive));
  ImGui::PushStyleColor(ImGuiCol_CheckMark, toImVec4(p.checkMark));
  ImGui::PushStyleColor(ImGuiCol_SliderGrab, toImVec4(p.sliderGrab));
  ImGui::PushStyleColor(ImGuiCol_SliderGrabActive,
                        toImVec4(p.sliderGrabActive));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, toImVec4(p.scrollbarBg));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, toImVec4(p.scrollbarGrab));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered,
                        toImVec4(p.scrollbarGrabHovered));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive,
                        toImVec4(p.scrollbarGrabActive));
  return {28, 5};
}

inline PushedStyleCounts pushLanguageSelectorDarkTheme(
    const LanguageSelectorDarkPalette &p = kLanguageSelectorDarkPalette) {
  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 5.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);

  ImGui::PushStyleColor(ImGuiCol_FrameBg, toImVec4(p.frameBg));
  ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, toImVec4(p.frameBgHovered));
  ImGui::PushStyleColor(ImGuiCol_FrameBgActive, toImVec4(p.frameBgActive));
  ImGui::PushStyleColor(ImGuiCol_Button, toImVec4(p.button));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered, toImVec4(p.buttonHovered));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive, toImVec4(p.buttonActive));
  ImGui::PushStyleColor(ImGuiCol_PopupBg, toImVec4(p.popupBg));
  ImGui::PushStyleColor(ImGuiCol_Header, toImVec4(p.header));
  ImGui::PushStyleColor(ImGuiCol_HeaderHovered, toImVec4(p.headerHovered));
  ImGui::PushStyleColor(ImGuiCol_HeaderActive, toImVec4(p.headerActive));
  ImGui::PushStyleColor(ImGuiCol_Border, toImVec4(p.border));
  ImGui::PushStyleColor(ImGuiCol_Text, toImVec4(p.text));
  ImGui::PushStyleColor(ImGuiCol_TextDisabled, toImVec4(p.textDisabled));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, toImVec4(p.scrollbarBg));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, toImVec4(p.scrollbarGrab));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered,
                        toImVec4(p.scrollbarGrabHovered));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive,
                        toImVec4(p.scrollbarGrabActive));
  return {17, 3};
}

inline void popTheme(const PushedStyleCounts &counts) {
  ImGui::PopStyleColor(counts.colors);
  ImGui::PopStyleVar(counts.vars);
}
#endif

} // namespace SchoolDays::LauncherTheme
