#include <imgui.h>

#include "SchoolDaysLauncherTheme.hpp"

#include <cstdio>

namespace {

using SchoolDays::LauncherTheme::Rgba;
using SchoolDays::LauncherTheme::contrastRatio;
using SchoolDays::LauncherTheme::kLanguageSelectorDarkPalette;
using SchoolDays::LauncherTheme::kOptionsLightPalette;
using SchoolDays::LauncherTheme::popTheme;
using SchoolDays::LauncherTheme::pushLanguageSelectorDarkTheme;
using SchoolDays::LauncherTheme::pushOptionsLightTheme;

bool checkContrast(const char *label, const Rgba &fg, const Rgba &bg,
                   float minimum) {
  const float ratio = contrastRatio(fg, bg);
  if (ratio < minimum) {
    std::fprintf(stderr,
                 "FAIL: %s contrast ratio %.2f is below minimum %.2f\n",
                 label, ratio, minimum);
    return false;
  }
  return true;
}

Rgba styleColor(ImGuiCol idx) {
  const ImVec4 &v = ImGui::GetStyleColorVec4(idx);
  return {v.x, v.y, v.z, v.w};
}

} // namespace

int main() {
  bool ok = true;

  // Regression guard for the reported Options dropdown bug:
  // Kotonoha's dark engine default PopupBg {0.094, 0.141, 0.286} against
  // School Days light Options text {0.11, 0.16, 0.22} had contrast ~1.06:1.
  const Rgba engineDarkPopupBg{0.094f, 0.141f, 0.286f, 1.0f};
  if (contrastRatio(kOptionsLightPalette.text, engineDarkPopupBg) >= 2.0f) {
    std::fprintf(stderr, "FAIL: regression baseline sanity check failed\n");
    return 1;
  }

  // Exercise the exact production theme push/pop helpers in a live headless
  // ImGui context pre-seeded with Kotonoha's dark theme defaults.
  ImGuiContext *ctx = ImGui::CreateContext();
  if (!ctx) {
    std::fprintf(stderr, "FAIL: ImGui::CreateContext() returned null\n");
    return 1;
  }
  ImGui::StyleColorsDark();
  ImGuiStyle &style = ImGui::GetStyle();
  style.Colors[ImGuiCol_PopupBg] =
      ImVec4(engineDarkPopupBg.r, engineDarkPopupBg.g, engineDarkPopupBg.b,
             engineDarkPopupBg.a);
  style.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.416f, 0.357f, 0.906f, 1.0f);
  style.Colors[ImGuiCol_HeaderActive] = ImVec4(0.784f, 0.420f, 0.851f, 1.0f);
  style.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0.051f, 0.078f, 0.180f, 1.0f);

  {
    const auto pushed = pushOptionsLightTheme();
    ok &= checkContrast("options Text on PopupBg (dropdowns/tooltips)",
                        styleColor(ImGuiCol_Text), styleColor(ImGuiCol_PopupBg),
                        10.0f);
    ok &= checkContrast("options Text on ChildBg", styleColor(ImGuiCol_Text),
                        styleColor(ImGuiCol_ChildBg), 10.0f);
    ok &= checkContrast("options Text on FrameBg", styleColor(ImGuiCol_Text),
                        styleColor(ImGuiCol_FrameBg), 10.0f);
    ok &= checkContrast("options Text on FrameBgHovered",
                        styleColor(ImGuiCol_Text),
                        styleColor(ImGuiCol_FrameBgHovered), 9.0f);
    ok &= checkContrast("options Text on FrameBgActive",
                        styleColor(ImGuiCol_Text),
                        styleColor(ImGuiCol_FrameBgActive), 8.0f);
    ok &= checkContrast("options Text on Header (selected combo item)",
                        styleColor(ImGuiCol_Text), styleColor(ImGuiCol_Header),
                        8.0f);
    ok &= checkContrast("options Text on HeaderHovered",
                        styleColor(ImGuiCol_Text),
                        styleColor(ImGuiCol_HeaderHovered), 7.0f);
    ok &= checkContrast("options Text on HeaderActive",
                        styleColor(ImGuiCol_Text),
                        styleColor(ImGuiCol_HeaderActive), 6.0f);
    ok &= checkContrast("options Text on Button", styleColor(ImGuiCol_Text),
                        styleColor(ImGuiCol_Button), 9.0f);
    ok &= checkContrast("options Text on TabSelected",
                        styleColor(ImGuiCol_Text),
                        styleColor(ImGuiCol_TabSelected), 10.0f);
    ok &= checkContrast("options TextDisabled on PopupBg",
                        styleColor(ImGuiCol_TextDisabled),
                        styleColor(ImGuiCol_PopupBg), 4.5f);
    ok &= checkContrast("options TextDisabled on ChildBg",
                        styleColor(ImGuiCol_TextDisabled),
                        styleColor(ImGuiCol_ChildBg), 4.5f);
    ok &= checkContrast("options CheckMark on FrameBg",
                        styleColor(ImGuiCol_CheckMark),
                        styleColor(ImGuiCol_FrameBg), 4.5f);
    // Scrollbar track inside long dropdowns must stay light, not dark navy.
    if (SchoolDays::LauncherTheme::relativeLuminance(
            styleColor(ImGuiCol_ScrollbarBg)) < 0.80f) {
      std::fprintf(stderr, "FAIL: options ScrollbarBg stayed dark\n");
      ok = false;
    }
    popTheme(pushed);
  }

  {
    const auto pushed = pushLanguageSelectorDarkTheme();
    ok &= checkContrast("lang selector Text on PopupBg",
                        styleColor(ImGuiCol_Text), styleColor(ImGuiCol_PopupBg),
                        10.0f);
    ok &= checkContrast("lang selector Text on Header",
                        styleColor(ImGuiCol_Text), styleColor(ImGuiCol_Header),
                        4.5f);
    ok &= checkContrast("lang selector Text on HeaderHovered",
                        styleColor(ImGuiCol_Text),
                        styleColor(ImGuiCol_HeaderHovered), 3.5f);
    ok &= checkContrast("lang selector Text on HeaderActive",
                        styleColor(ImGuiCol_Text),
                        styleColor(ImGuiCol_HeaderActive), 5.5f);
    ok &= checkContrast("lang selector TextDisabled on PopupBg",
                        styleColor(ImGuiCol_TextDisabled),
                        styleColor(ImGuiCol_PopupBg), 7.0f);
    popTheme(pushed);
  }

  // Verify the style stack returned cleanly to the seeded baseline.
  const Rgba restoredPopup = styleColor(ImGuiCol_PopupBg);
  if (std::fabs(restoredPopup.r - engineDarkPopupBg.r) > 0.001f ||
      std::fabs(restoredPopup.b - engineDarkPopupBg.b) > 0.001f) {
    std::fprintf(stderr, "FAIL: popTheme did not restore ImGuiCol_PopupBg\n");
    ok = false;
  }

  ImGui::DestroyContext(ctx);
  if (!ok) return 1;
  std::printf("SchoolDays.LauncherTheme PASS\n");
  return 0;
}
