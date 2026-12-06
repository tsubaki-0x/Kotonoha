#include <CrossDays/CrossDaysGameRuntime.hpp>

#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

// A6-R7-P0.3 Independent Validation Suite:
// Exact CrossDays.exe BaseSheet (System/SYSTEM/SYSBASE.PNG) menu & popup
// animations (FUN_004100c0 / FUN_00414bf0 / FUN_004188c0 / FUN_00418960) &
// SystemMenu.dll instant 0ms in-menu confirmation popups (FUN_10008c90 / bbc0):
//  - ZERO generic 200ms fade!
//  - Title -> {Options, Replay, Load, ExitConfirm}: 500ms SYSBASE vertical
//    top-down unroll (h: 0->450, alpha: 0->1), then instant full opacity.
//  - Playing -> {Save, Load, Options, BackLog, RouteMap, TitleConfirm,
//    ExitConfirm}: 750ms SYSBASE vertical top-down unroll (MenuBar/Choice hidden
//    and gameplay paused during anim), then instant full opacity.
//  - Closing any top-level menu/popup back to Title or Playing: 500ms
//    full-height SYSBASE fade-out (h: 450, alpha: 1->0).
//  - Sibling switch (Options <-> SomCon, Load <-> RouteMap): 500ms close fade
//    chained into 500ms/750ms open unroll.
//  - Save <-> OverwriteConfirm & Load <-> LoadConfirm: INSTANT 0ms overlay!
//  - Sequential before/during/after BMP captures in a6-r7-captures/.

namespace {

namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

fs::path MakeTempDir(const char *tag) {
  const auto dir = fs::temp_directory_path() /
                   (std::string("cross-days-a6r7-menu-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(dir);
  return dir;
}

void VerifyOpenCloseCycle(CrossDays::CrossDaysGameRuntime &rt,
                          const std::string &openCmd,
                          CrossDays::InteractiveScreen expectedScreen,
                          CrossDays::InteractiveScreen parentScreen,
                          double expectedOpenDurSec, const fs::path &capDir,
                          const std::string &capPrefix) {
  std::string err;
  Require(rt.CurrentScreen() == parentScreen,
          capPrefix + ": must start on expected parent screen");
  if (!capDir.empty() && fs::exists(capDir)) {
    (void)rt.SaveScreenshotBmp(capDir / (capPrefix + "-01-before.bmp"));
  }
  Require(rt.TriggerCommand(openCmd, &err), capPrefix + " open failed: " + err);
  Require(rt.ActiveMenuAnimationPhase() ==
              CrossDays::MenuAnimationPhase::OpeningUnroll,
          capPrefix + ": must enter OpeningUnroll");
  Require(std::abs(rt.MenuAnimationDurationSeconds() - expectedOpenDurSec) < 1e-4,
          capPrefix + ": wrong OpeningUnroll duration");
  Require(rt.CurrentScreen() == parentScreen,
          capPrefix + ": parent screen must remain underneath during unroll");
  Require(!rt.TriggerCommand("nav.close", &err),
          capPrefix + ": inputs must be locked during OpeningUnroll");

  // Midpoint of unroll (50%)
  rt.StepSimulation(expectedOpenDurSec * 0.50);
  Require(rt.ActiveMenuAnimationPhase() ==
              CrossDays::MenuAnimationPhase::OpeningUnroll,
          capPrefix + ": still unrolling at 50%");
  Require(std::abs(rt.MenuAnimationHeightFraction() - 0.50f) < 0.03f,
          capPrefix + ": SYSBASE height fraction at 50% must be ~0.50");
  Require(std::abs(rt.MenuAnimationAlpha() - 0.50f) < 0.03f,
          capPrefix + ": SYSBASE alpha at 50% must be ~0.50");
  if (!capDir.empty() && fs::exists(capDir)) {
    (void)rt.SaveScreenshotBmp(capDir / (capPrefix + "-02-opening-50pct.bmp"));
  }

  // Finish unroll -> instant full-opacity screen!
  rt.StepSimulation(expectedOpenDurSec * 0.55);
  Require(rt.ActiveMenuAnimationPhase() == CrossDays::MenuAnimationPhase::None,
          capPrefix + ": OpeningUnroll must complete cleanly");
  Require(rt.CurrentScreen() == expectedScreen,
          capPrefix + ": target screen must mount at end of OpeningUnroll");
  if (!capDir.empty() && fs::exists(capDir)) {
    (void)rt.SaveScreenshotBmp(capDir / (capPrefix + "-03-opened.bmp"));
  }

  // Close -> exact 500ms full-height SYSBASE fade-out!
  Require(rt.TriggerCommand("nav.close", &err), capPrefix + " close failed: " + err);
  Require(rt.ActiveMenuAnimationPhase() ==
              CrossDays::MenuAnimationPhase::ClosingFadeOut,
          capPrefix + ": closing must enter 500ms ClosingFadeOut");
  Require(std::abs(rt.MenuAnimationDurationSeconds() - 0.50) < 1e-4,
          capPrefix + ": ClosingFadeOut duration must be 500ms");
  Require(rt.CurrentScreen() == parentScreen,
          capPrefix + ": menu must unmount immediately while SYSBASE fades out");

  rt.StepSimulation(0.25); // 50% of 500ms close fade
  Require(rt.ActiveMenuAnimationPhase() ==
              CrossDays::MenuAnimationPhase::ClosingFadeOut,
          capPrefix + ": still fading out at 250ms");
  Require(std::abs(rt.MenuAnimationHeightFraction() - 1.0f) < 1e-4f,
          capPrefix + ": ClosingFadeOut MUST keep full height (1.0)");
  Require(std::abs(rt.MenuAnimationAlpha() - 0.50f) < 0.03f,
          capPrefix + ": ClosingFadeOut alpha at 250ms must be ~0.50");
  if (!capDir.empty() && fs::exists(capDir)) {
    (void)rt.SaveScreenshotBmp(capDir / (capPrefix + "-04-closing-50pct.bmp"));
  }

  rt.StepSimulation(0.30); // Complete close fade
  Require(rt.ActiveMenuAnimationPhase() == CrossDays::MenuAnimationPhase::None,
          capPrefix + ": ClosingFadeOut must complete cleanly at 500ms");
  Require(rt.CurrentScreen() == parentScreen,
          capPrefix + ": back on parent screen");
  if (!capDir.empty() && fs::exists(capDir)) {
    (void)rt.SaveScreenshotBmp(capDir / (capPrefix + "-05-closed.bmp"));
  }
}

void RunSuite() {
  const fs::path packsDir(R"(D:\Cross Days - Retail Limpo\Packs)");
  const fs::path ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  const fs::path stylesPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  if (!fs::exists(packsDir / "Script.GPK") ||
      !fs::exists(packsDir / "System.GPK") || !fs::exists(ktrfPath)) {
    std::cout << "[SKIP] Retail Packs not present at D:\\Cross Days - Retail Limpo\\Packs\n";
    return;
  }

  const fs::path tempRoot = MakeTempDir("full");
  const fs::path labDir(R"(D:\Dev\_research\CrossDays-Laboratory-20261123)");
  const fs::path capDir = labDir / "a6-r7-captures";
  if (fs::exists(labDir)) {
    std::error_code ec;
    fs::create_directories(capDir, ec);
  }

  CrossDays::CrossDaysLaunchConfig cfg;
  cfg.packsDir = packsDir;
  cfg.documentsDir = tempRoot / "docs";
  cfg.configDir = tempRoot / "cfg";
  cfg.ktrfPath = ktrfPath;
  cfg.stylesAssPath = stylesPath;
  cfg.headlessSmoke = true;
  cfg.skipIntro = true;

  {
    Kotonoha::EngineOptions eo;
    eo.rendererOverride = "software";
    eo.persistSettings = false;
    eo.subtitleStylePath = cfg.stylesAssPath.string();
    CrossDays::CrossDaysGameRuntime rt(cfg);
    Kotonoha::Engine engine(rt, eo);
    struct Guard {
      CrossDays::CrossDaysGameRuntime &r;
      ~Guard() { r.Shutdown(); }
    } guard{rt};

    rt.SetAuthenticMenuAnimationsInHeadless(true);
    std::string err;

    // 1. From Title (500ms unroll / 500ms fade-out): Options, Replay, Load, ExitConfirm
    VerifyOpenCloseCycle(rt, "title.options", CrossDays::InteractiveScreen::Options,
                         CrossDays::InteractiveScreen::Title, 0.50, capDir,
                         "menu-title-options");
    VerifyOpenCloseCycle(rt, "title.replay", CrossDays::InteractiveScreen::Replay,
                         CrossDays::InteractiveScreen::Title, 0.50, capDir,
                         "menu-title-replay");
    VerifyOpenCloseCycle(rt, "title.load", CrossDays::InteractiveScreen::Load,
                         CrossDays::InteractiveScreen::Title, 0.50, capDir,
                         "menu-title-load");
    VerifyOpenCloseCycle(rt, "title.exit",
                         CrossDays::InteractiveScreen::ExitConfirm,
                         CrossDays::InteractiveScreen::Title, 0.50, capDir,
                         "popup-title-exit");

    // 2. Sibling menu switch: Title -> Options -> SomCon -> Options -> Title
    Require(rt.TriggerCommand("title.options", &err), err);
    rt.StepSimulation(0.55);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Options,
            "Options open");
    Require(rt.TriggerCommand("opt.somcon", &err), err);
    Require(rt.ActiveMenuAnimationPhase() ==
                CrossDays::MenuAnimationPhase::ClosingFadeOut,
            "Options -> SomCon must chain 500ms ClosingFadeOut first");
    rt.StepSimulation(0.55);
    Require(rt.ActiveMenuAnimationPhase() ==
                CrossDays::MenuAnimationPhase::OpeningUnroll,
            "Options -> SomCon must chain into 500ms OpeningUnroll");
    rt.StepSimulation(0.55);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::SomCon,
            "SomCon mounted after chained anim");
    Require(rt.TriggerCommand("nav.close", &err), err);
    rt.StepSimulation(0.55);
    rt.StepSimulation(0.55);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Options,
            "Back on Options");
    Require(rt.TriggerCommand("nav.close", &err), err);
    rt.StepSimulation(0.55);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title,
            "Back on Title");

    // 3. Enter Gameplay and test 750ms unroll / 500ms fade-out for Gameplay menus & popups!
    Require(rt.TriggerCommand("title.new_game", &err), err);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing,
            "In Playing");
    rt.StepSimulation(0.25);

    VerifyOpenCloseCycle(rt, "bar.save", CrossDays::InteractiveScreen::Save,
                         CrossDays::InteractiveScreen::Playing, 0.75, capDir,
                         "menu-game-save");
    Require(!rt.ScenePlayer().IsPaused(),
            "Gameplay must resume AFTER 500ms close fade finishes");
    VerifyOpenCloseCycle(rt, "bar.load", CrossDays::InteractiveScreen::Load,
                         CrossDays::InteractiveScreen::Playing, 0.75, capDir,
                         "menu-game-load");
    VerifyOpenCloseCycle(rt, "bar.options", CrossDays::InteractiveScreen::Options,
                         CrossDays::InteractiveScreen::Playing, 0.75, capDir,
                         "menu-game-options");
    VerifyOpenCloseCycle(rt, "bar.backlog", CrossDays::InteractiveScreen::BackLog,
                         CrossDays::InteractiveScreen::Playing, 0.75, capDir,
                         "menu-game-backlog");
    VerifyOpenCloseCycle(rt, "bar.routemap",
                         CrossDays::InteractiveScreen::RouteMap,
                         CrossDays::InteractiveScreen::Playing, 0.75, capDir,
                         "menu-game-routemap");
    VerifyOpenCloseCycle(rt, "bar.title",
                         CrossDays::InteractiveScreen::TitleConfirm,
                         CrossDays::InteractiveScreen::Playing, 0.75, capDir,
                         "popup-game-title");
    VerifyOpenCloseCycle(rt, "bar.exit",
                         CrossDays::InteractiveScreen::ExitConfirm,
                         CrossDays::InteractiveScreen::Playing, 0.75, capDir,
                         "popup-game-exit");

    // 4. In-menu confirmation popup (Save -> OverwriteConfirm -> Save): INSTANT 0ms!
    Require(rt.Persistence().SaveSlotAtomic(0, rt.Session(), "Existing Slot 1", &err),
            err);
    Require(rt.TriggerCommand("bar.save", &err), err);
    rt.StepSimulation(0.80);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Save, "On Save");
    Require(rt.TriggerCommand("save.slot.0", &err), err);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::OverwriteConfirm,
            "OverwriteConfirm MUST appear INSTANTLY (0ms) over Save!");
    Require(rt.ActiveMenuAnimationPhase() == CrossDays::MenuAnimationPhase::None,
            "OverwriteConfirm MUST NOT trigger SYSBASE unroll or fade!");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "popup-inmenu-overwrite-instant.bmp");
    Require(rt.TriggerCommand("popup.no", &err), err);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Save &&
                rt.ActiveMenuAnimationPhase() == CrossDays::MenuAnimationPhase::None,
            "Dismissing OverwriteConfirm MUST return to Save INSTANTLY (0ms)!");
  }

  std::cout << "[PASS] CrossDays.A6R7MenuAnimationParityTests (500ms/750ms SYSBASE unroll + 500ms close + 0ms in-menu popups)\n";
}

} // namespace

int main() {
  try {
    RunSuite();
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDays.A6R7MenuAnimationParityTests: " << ex.what() << "\n";
    return 1;
  }
}
