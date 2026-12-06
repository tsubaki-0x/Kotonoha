#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>

#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

// A6-R8-P0.2 Independent Validation Suite:
//  Verifies exact CrossDays.exe WM_CLOSE (0x40f540) / Ctrl+Q (0x40f580) ->
//  FUN_004123f0(1) interception through DispatchCrossDaysPlatformEvent
//  (the exact main.cpp SDL callback dispatcher, with ZERO edits to lib/):
//   1. Title -> X (SDL_EVENT_WINDOW_CLOSE_REQUESTED & SDL_EVENT_QUIT) ->
//      500ms SYSBASE unroll -> ExitConfirm -> NO (500ms fade-out) -> Title.
//   2. Title -> Alt+F4 & Ctrl+Q -> ExitConfirm; repeated X / Alt+F4 while
//      ExitConfirm already open -> NO-OP (zero duplicate, zero abrupt close).
//   3. Gameplay with Manual Pause ACTIVE -> X -> 750ms SYSBASE unroll ->
//      ExitConfirm -> NO (500ms fade-out) -> returns to Playing WITH Manual
//      Pause STILL PRESERVED (refcounted ModalOverlay release!).
//   4. Gameplay unpaused -> Alt+F4 -> 750ms unroll -> ExitConfirm -> NO ->
//      resumes live playback cleanly.
//   5. Sub-menu from Title (Options) -> X -> 500ms close fade -> chains
//      automatically into 500ms unroll -> ExitConfirm!
//   6. Sub-menu from Gameplay (BackLog) -> X -> 500ms close fade -> chains
//      automatically into 750ms unroll -> ExitConfirm!
//   7. Close request during active animation -> safely consumed, no corruption.
//   8. Title ExitConfirm -> YES (via 0x100051a0 Left+Enter!) -> 750ms fade-to-
//      black -> flushes GlobalFlag.DAT & Config.DAT cleanly -> RequestQuit()!
//   9. Gameplay ExitConfirm -> YES -> 1000ms fade-to-black (FUN_00414bf0:134)
//      -> flushes GlobalFlag.DAT & Config.DAT cleanly -> RequestQuit()!
//  10. Sequential BMP captures in a6-r8-captures/.

namespace {

namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

fs::path MakeTempDir(const char *tag) {
  const auto dir = fs::temp_directory_path() /
                   (std::string("cross-days-a6r8-close-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(dir);
  return dir;
}

SDL_Event MakeWindowCloseEvent() {
  SDL_Event ev{};
  ev.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
  return ev;
}

SDL_Event MakeQuitEvent() {
  SDL_Event ev{};
  ev.type = SDL_EVENT_QUIT;
  return ev;
}

SDL_Event MakeKeyDownEvent(SDL_Keycode key, SDL_Keymod mod) {
  SDL_Event ev{};
  ev.type = SDL_EVENT_KEY_DOWN;
  ev.key.key = key;
  ev.key.mod = mod;
  ev.key.down = true;
  ev.key.repeat = false;
  return ev;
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
  const fs::path capDir = labDir / "a6-r8-captures";
  if (fs::exists(labDir)) {
    std::error_code ec;
    fs::create_directories(capDir, ec);
  }

  auto makeCfg = [&](const char *sub) {
    CrossDays::CrossDaysLaunchConfig cfg;
    cfg.packsDir = packsDir;
    cfg.documentsDir = tempRoot / sub / "docs";
    cfg.configDir = tempRoot / sub / "cfg";
    cfg.ktrfPath = ktrfPath;
    cfg.stylesAssPath = stylesPath;
    cfg.headlessSmoke = true;
    cfg.skipIntro = true;
    cfg.initialResolution = CrossDays::ResolutionGrid::Res1280x720;
    return cfg;
  };

  // === SESSION A: Title, Options, Playing (with & without Manual Pause),
  //                BackLog, duplicate guards, and Title YES (750ms) ===
  {
    auto cfg = makeCfg("session_a");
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

    rt.SetAuthenticFadeTransitionsInHeadless(true);
    rt.SetAuthenticMenuAnimationsInHeadless(true);

    // 1. Title -> X (SDL_EVENT_WINDOW_CLOSE_REQUESTED) -> 500ms unroll -> ExitConfirm!
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title,
            "Must start on Title");
    SDL_Event evClose = MakeWindowCloseEvent();
    Require(CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &evClose) ==
                SDL_APP_CONTINUE,
            "X on Title MUST NOT return SDL_APP_SUCCESS!");
    Require(!rt.RequestQuit(), "X on Title MUST NOT set RequestQuit!");
    Require(rt.ActiveMenuAnimationPhase() ==
                    CrossDays::MenuAnimationPhase::OpeningUnroll &&
                rt.MenuAnimationTargetScreen() ==
                    CrossDays::InteractiveScreen::ExitConfirm &&
                std::abs(rt.MenuAnimationDurationSeconds() - 0.50) < 1e-4,
            "X on Title must open ExitConfirm via 500ms BaseSheet unroll!");

    // Guard: close request during OpeningUnroll is safely consumed!
    SDL_Event evQuitDuringAnim = MakeQuitEvent();
    Require(CrossDays::DispatchCrossDaysPlatformEvent(rt, engine,
                                                      &evQuitDuringAnim) ==
                SDL_APP_CONTINUE,
            "SDL_EVENT_QUIT during animation must NOT abort app!");
    Require(!rt.RequestQuit(), "No abrupt quit during animation");

    rt.StepSimulation(0.25);
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "close-01-title-unroll-250ms.bmp");
    rt.StepSimulation(0.30);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm,
            "ExitConfirm must mount after 500ms unroll");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "close-02-title-exitconfirm.bmp");

    // Guard: repeated X & Alt+F4 while ExitConfirm ALREADY open -> NO-OP!
    SDL_Event evAltF4 = MakeKeyDownEvent(SDLK_F4, SDL_KMOD_LALT);
    Require(CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &evClose) ==
                SDL_APP_CONTINUE,
            "Repeated X while ExitConfirm open must NOT abort!");
    Require(CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &evAltF4) ==
                SDL_APP_CONTINUE,
            "Repeated Alt+F4 while ExitConfirm open must NOT abort!");
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm &&
                !rt.IsMenuAnimationActive() && !rt.RequestQuit(),
            "Repeated close requests on ExitConfirm must be a clean NO-OP!");

    // NO -> 500ms fade-out -> back to Title
    std::string err;
    Require(rt.TriggerCommand("popup.no", &err), err);
    Require(rt.ActiveMenuAnimationPhase() ==
                CrossDays::MenuAnimationPhase::ClosingFadeOut,
            "ExitConfirm NO must run 500ms BaseSheet fade-out");
    rt.StepSimulation(0.25);
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "close-03-title-no-fadeout-250ms.bmp");
    rt.StepSimulation(0.30);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title &&
                !rt.IsMenuAnimationActive(),
            "Back cleanly on Title after NO");

    // 2. Sub-menu from Title (Options) -> X -> 500ms close fade -> 500ms unroll -> ExitConfirm!
    Require(rt.TriggerCommand("title.options", &err), err);
    rt.StepSimulation(0.55);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Options,
            "On Options from Title");
    SDL_Event evCtrlQ = MakeKeyDownEvent(SDLK_Q, SDL_KMOD_LCTRL);
    Require(CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &evCtrlQ) ==
                SDL_APP_CONTINUE,
            "Ctrl+Q on Options must intercept cleanly");
    Require(rt.ActiveMenuAnimationPhase() ==
                CrossDays::MenuAnimationPhase::ClosingFadeOut,
            "Options -> ExitConfirm must close Options via 500ms fade-out first");
    rt.StepSimulation(0.55);
    Require(rt.ActiveMenuAnimationPhase() ==
                    CrossDays::MenuAnimationPhase::OpeningUnroll &&
                rt.MenuAnimationTargetScreen() ==
                    CrossDays::InteractiveScreen::ExitConfirm,
            "Must chain automatically into 500ms ExitConfirm unroll");
    rt.StepSimulation(0.55);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm,
            "ExitConfirm mounted after Options -> X chain");
    Require(rt.TriggerCommand("popup.no", &err), err);
    rt.StepSimulation(0.55);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title,
            "NO returns cleanly to Title");

    // 3. Enter Gameplay -> Manual Pause ACTIVE -> X -> 750ms unroll -> NO ->
    //    Manual Pause MUST REMAIN PRESERVED!
    rt.SetAuthenticFadeTransitionsInHeadless(false);
    Require(rt.TriggerCommand("title.new_game", &err), err);
    rt.SetAuthenticFadeTransitionsInHeadless(true);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing,
            "In Gameplay");
    rt.StepSimulation(0.50);
    Require(rt.TriggerCommand("bar.pause", &err), err);
    Require(rt.ScenePlayer().HasPauseHold(
                CrossDays::CrossDaysScenePlayer::PauseReason::Manual),
            "Manual Pause active before X");

    Require(CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &evClose) ==
                SDL_APP_CONTINUE,
            "X during Playing must intercept cleanly");
    Require(rt.ActiveMenuAnimationPhase() ==
                    CrossDays::MenuAnimationPhase::OpeningUnroll &&
                rt.MenuAnimationTargetScreen() ==
                    CrossDays::InteractiveScreen::ExitConfirm &&
                std::abs(rt.MenuAnimationDurationSeconds() - 0.75) < 1e-4,
            "X during Playing must open ExitConfirm via 750ms unroll!");
    rt.StepSimulation(0.375);
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "close-04-playing-unroll-375ms.bmp");
    rt.StepSimulation(0.40);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm,
            "ExitConfirm mounted over Playing");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "close-05-playing-exitconfirm.bmp");

    Require(rt.TriggerCommand("popup.no", &err), err);
    rt.StepSimulation(0.55);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing,
            "Returned to Playing after NO");
    Require(rt.ScenePlayer().HasPauseHold(
                CrossDays::CrossDaysScenePlayer::PauseReason::Manual) &&
                rt.ScenePlayer().IsPaused(),
            "Refcounted Manual Pause MUST survive ExitConfirm -> NO!");
    // Unpause and verify Alt+F4 -> NO resumes live playback!
    Require(rt.TriggerCommand("bar.pause", &err), err);
    Require(!rt.ScenePlayer().IsPaused(), "Unpaused cleanly");
    Require(CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &evAltF4) ==
                SDL_APP_CONTINUE,
            "Alt+F4 during Playing must intercept cleanly");
    rt.StepSimulation(0.80);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm &&
                rt.ScenePlayer().IsPaused(),
            "Alt+F4 paused Playing via ModalOverlay and mounted ExitConfirm");
    Require(rt.TriggerCommand("popup.no", &err), err);
    rt.StepSimulation(0.55);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing &&
                !rt.ScenePlayer().IsPaused(),
            "NO must release ModalOverlay and resume live playback!");

    // 4. Sub-menu from Gameplay (BackLog) -> X -> 500ms close -> 750ms unroll -> ExitConfirm!
    Require(rt.TriggerCommand("bar.backlog", &err), err);
    rt.StepSimulation(0.80);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::BackLog,
            "On BackLog from Playing");
    Require(CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &evClose) ==
                SDL_APP_CONTINUE,
            "X on BackLog must intercept cleanly");
    rt.StepSimulation(0.55); // 500ms BackLog close fade
    Require(rt.ActiveMenuAnimationPhase() ==
                    CrossDays::MenuAnimationPhase::OpeningUnroll &&
                rt.MenuAnimationTargetScreen() ==
                    CrossDays::InteractiveScreen::ExitConfirm &&
                std::abs(rt.MenuAnimationDurationSeconds() - 0.75) < 1e-4,
            "BackLog -> X must chain into 750ms Gameplay ExitConfirm unroll");
    rt.StepSimulation(0.80);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm,
            "ExitConfirm mounted after BackLog -> X");

    // 5. Gameplay ExitConfirm -> YES -> 1000ms fade-to-black -> persistence flush -> RequestQuit!
    rt.Persistence().MarkScriptRead("01/01-00-A00");
    Require(rt.TriggerCommand("popup.confirm", &err), err);
    Require(rt.IsGameplayFadeOutActive() && !rt.RequestQuit(),
            "Gameplay ExitConfirm YES must fade 1000ms before quitting");
    rt.StepSimulation(0.50);
    Require(!rt.RequestQuit() &&
                std::abs(rt.GameplayBlackOverlayAlpha() - 0.50f) < 0.03f,
            "At 500ms of 1000ms Gameplay exit fade, alpha ~0.50 and not quit yet");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "close-06-playing-yes-fadeout-500ms.bmp");
    rt.StepSimulation(0.55);
    Require(rt.RequestQuit(),
            "Gameplay ExitConfirm YES must set RequestQuit() at 1000ms");
    Require(fs::exists(cfg.documentsDir / "Save" / "GlobalFlag.DAT"),
            "GlobalFlag.DAT must be flushed cleanly on ExitConfirm YES!");
    Require(fs::exists(cfg.configDir / "Config.DAT"),
            "Config.DAT must be flushed cleanly on ExitConfirm YES (0x438ea0)!");
  }

  // === SESSION B: Title ExitConfirm YES via 0x100051a0 keyboard (Left+Enter)
  //                -> exact 750ms fade-to-black -> persistence flush ===
  {
    auto cfg = makeCfg("session_b");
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

    rt.SetAuthenticFadeTransitionsInHeadless(true);
    rt.SetAuthenticMenuAnimationsInHeadless(true);

    SDL_Event evQuit = MakeQuitEvent();
    Require(CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &evQuit) ==
                SDL_APP_CONTINUE,
            "SDL_EVENT_QUIT on Title must intercept cleanly");
    rt.StepSimulation(0.55);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm,
            "ExitConfirm mounted on Title");

    // Keyboard Left (select YES) + Enter (confirm YES) per SystemMenu.dll 0x100051a0!
    SDL_Event evLeft = MakeKeyDownEvent(SDLK_LEFT, SDL_KMOD_NONE);
    SDL_Event evEnter = MakeKeyDownEvent(SDLK_RETURN, SDL_KMOD_NONE);
    Require(CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &evLeft) ==
                SDL_APP_CONTINUE,
            "Left selects YES");
    Require(CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &evEnter) ==
                SDL_APP_CONTINUE,
            "Enter starts 750ms Title exit fade-to-black");
    Require(rt.IsGameplayFadeOutActive() && !rt.RequestQuit(),
            "Title ExitConfirm YES must fade 750ms before quitting");
    rt.StepSimulation(0.40);
    Require(!rt.RequestQuit() && rt.GameplayBlackOverlayAlpha() > 0.50f,
            "At 400ms of 750ms Title exit fade, quit must not have fired yet");
    rt.StepSimulation(0.40);
    Require(rt.RequestQuit(),
            "Title ExitConfirm YES must set RequestQuit() at 750ms (FUN_00411740:94)");
    Require(fs::exists(cfg.configDir / "Config.DAT"),
            "Config.DAT must be flushed cleanly on Title ExitConfirm YES!");
  }

  std::error_code ec;
  fs::remove_all(tempRoot, ec);
  std::cout << "[PASS] CrossDays.A6R8WindowCloseParityTests "
               "(X/WM_CLOSE/Alt+F4/Ctrl+Q across Title/Playing/Menus + "
               "refcounted Pause + 750ms/1000ms Exit + Persistence Flush)\n";
}

} // namespace

int main() {
  try {
    RunSuite();
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDays.A6R8WindowCloseParityTests: " << ex.what()
              << "\n";
    return 1;
  }
}
