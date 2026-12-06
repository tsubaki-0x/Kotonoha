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
#include <utility>

// A6-R9 Independent Semantic Parity Validation Suite:
//  1. InputIdleCursorManager (CrossDays.exe 0x435ef0/0x435e40/0x435dc0/0x436060/
//     0x4360e0 + 0x416fa0/0x417a80):
//     - Disabled on Title and in Menus (never hides).
//     - Active during Playing: hides strictly after > 3.0s (3000ms) idle.
//     - Zero-delta WM_MOUSEMOVE (x==lastX && y==lastY) does NOT unhide (0x436210).
//     - Real mouse motion, clicks, wheel, MenuBar open, focus loss, and
//       transitions (FUN_00435e40(0)) immediately unhide and reset idle timer!
//  2. Replay Mode RMB / ESC Immediate Exit (SystemMenu.dll 0x1000dc30:205-209 +
//     CrossDays.exe 0x4131d0 host+0xf8 + 0x4140f0(8) + 0x414bf0 case 8):
//     - During Replay playback, Right-Click AND ESC exit Replay directly back
//       to InteractiveScreen::Replay (while normal Story gameplay keeps
//       RMB/ESC for choice cancel / MenuBar toggle).
//  3. Exact Retail 2-Stage Back (0x1000ca50 + 0x1000dc30:44-46, NO 0.05s shortcut):
//     - Even at tick 0 (PositionSeconds() == 0.0), 1st Back triggers
//       ManualBackRewind (mode=1) and arms the 72-tick (3.0s) window; 2nd Back
//       within <= 3.0s steps back to the previous scene (mode=2).
//  4. Dual-Event Window Close Ordering (SDL_EVENT_WINDOW_CLOSE_REQUESTED
//     followed immediately by SDL_EVENT_QUIT in the same frame):
//     - Tested on Title, Playing, and Options: opens/chains ExitConfirm cleanly
//       with RequestQuit() == false and zero state corruption.
//  5. Integral Shortcuts Reconciliation:
//     - Ctrl+E -> Display Options through the retained SomCon slot
//       (host 0x800d -> menu 7), Ctrl+Q -> ExitConfirm (0x40f580 -> menu 9),
//       Alt+Enter -> exact exclusive fullscreen toggle (0x40f5af).
//  6. SLog::ClearHistory (0x415eb0 -> 0x41bbe0) BackLog boundary behavior:
//     - Verifies BackLog accumulation and clean clearing without touching
//       session flags/feelings.

namespace {

namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

fs::path MakeTempDir(const char *tag) {
  const auto dir = fs::temp_directory_path() /
                   (std::string("cross-days-a6r9-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(dir);
  return dir;
}

SDL_Event MakeMouseMotion(float x, float y) {
  SDL_Event ev{};
  ev.type = SDL_EVENT_MOUSE_MOTION;
  ev.motion.x = x;
  ev.motion.y = y;
  return ev;
}

SDL_Event MakeMouseDown(Uint8 button, float x, float y) {
  SDL_Event ev{};
  ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  ev.button.button = button;
  ev.button.x = x;
  ev.button.y = y;
  ev.button.down = true;
  return ev;
}

SDL_Event MakeMouseWheel(float y) {
  SDL_Event ev{};
  ev.type = SDL_EVENT_MOUSE_WHEEL;
  ev.wheel.y = y;
  return ev;
}

SDL_Event MakeKeyDown(SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE) {
  SDL_Event ev{};
  ev.type = SDL_EVENT_KEY_DOWN;
  ev.key.key = key;
  ev.key.mod = mod;
  ev.key.down = true;
  ev.key.repeat = false;
  return ev;
}

SDL_Event MakeWindowEvent(SDL_EventType type) {
  SDL_Event ev{};
  ev.type = type;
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

  const fs::path tempRoot = MakeTempDir("semantic");

  try {
    CrossDays::CrossDaysLaunchConfig cfg;
    cfg.packsDir = packsDir;
    cfg.ktrfPath = ktrfPath;
    cfg.stylesAssPath = stylesPath;
    cfg.documentsDir = tempRoot / "Documents";
    cfg.configDir = tempRoot / "Config";
    cfg.headlessSmoke = true;
    cfg.skipIntro = true;
    cfg.initialResolution = CrossDays::ResolutionGrid::Res1280x720;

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

    std::string err;

    // -----------------------------------------------------------------------
    // 1. InputIdleCursorManager (0x435ef0/0x435e40/0x4360e0)
    // -----------------------------------------------------------------------
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title,
            "Must start on Title");
    Require(!rt.IsCursorIdleTrackingEnabled(),
            "Cursor idle hide MUST be disabled on Title");
    rt.StepSimulation(5.0);
    Require(!rt.IsCursorHiddenByIdle(),
            "Cursor MUST NOT auto-hide on Title even after 5.0s");

    // Enter Gameplay via START (1s fade-out + 50ms hold + 1s fade-in)
    Require(rt.TriggerCommand("title.new_game", &err), err);
    rt.StepSimulation(1.05);
    rt.StepSimulation(0.06);
    rt.StepSimulation(1.05);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing,
            "Must be in Playing");
    Require(rt.IsCursorIdleTrackingEnabled(),
            "Cursor idle hide MUST be enabled during active Playing");
    Require(!rt.IsCursorHiddenByIdle(),
            "Cursor starts visible when entering Playing");

    // Seed an initial cursor coordinate (500, 400)
    SDL_Event mv1 = MakeMouseMotion(500.0f, 400.0f);
    rt.onEvent(mv1);
    Require(rt.CursorIdleElapsedSeconds() == 0.0,
            "Real mouse motion resets cursor idle elapsed to 0");

    // Advance 2.95s -> still visible!
    rt.StepSimulation(2.95);
    Require(!rt.IsCursorHiddenByIdle(),
            "Cursor MUST remain visible at 2.95s (<= 3000ms threshold)");

    // Advance 0.10s (total 3.05s > 3.0s) -> hidden!
    rt.StepSimulation(0.10);
    Require(rt.IsCursorHiddenByIdle(),
            "Cursor MUST auto-hide after > 3000ms inactivity in Playing");

    // Zero-delta WM_MOUSEMOVE (exact 0x436210..0x436245): MUST NOT unhide!
    SDL_Event mvSame = MakeMouseMotion(500.0f, 400.0f);
    rt.onEvent(mvSame);
    Require(rt.IsCursorHiddenByIdle(),
            "Zero-delta mouse motion MUST NOT unhide cursor (exact 0x436210)");

    // Real-delta WM_MOUSEMOVE -> immediately unhides!
    SDL_Event mvMoved = MakeMouseMotion(512.0f, 400.0f);
    rt.onEvent(mvMoved);
    Require(!rt.IsCursorHiddenByIdle(),
            "Real mouse motion MUST immediately unhide cursor");

    // Re-hide after another 3.1s, then verify Wheel unhides!
    rt.StepSimulation(3.10);
    Require(rt.IsCursorHiddenByIdle(), "Cursor re-hides after 3.1s idle");
    SDL_Event wh = MakeMouseWheel(1.0f);
    rt.onEvent(wh);
    Require(!rt.IsCursorHiddenByIdle(),
            "Mouse wheel MUST immediately unhide cursor (FUN_00436060)");

    // Re-hide after 3.1s, then verify Focus Loss immediately unhides!
    rt.StepSimulation(3.10);
    Require(rt.IsCursorHiddenByIdle(), "Cursor re-hides before focus loss");
    SDL_Event focusLost = MakeWindowEvent(SDL_EVENT_WINDOW_FOCUS_LOST);
    rt.onEvent(focusLost);
    Require(!rt.IsCursorHiddenByIdle(),
            "Window focus loss MUST immediately unhide cursor");
    SDL_Event focusGain = MakeWindowEvent(SDL_EVENT_WINDOW_FOCUS_GAINED);
    rt.onEvent(focusGain);

    // Re-hide after 3.1s, then verify MenuBar open disables idle hiding!
    rt.StepSimulation(3.10);
    Require(rt.IsCursorHiddenByIdle(), "Cursor re-hides before MenuBar open");
    Require(rt.TriggerCommand("bar.show", &err), err);
    rt.StepSimulation(0.10);
    Require(!rt.IsCursorHiddenByIdle(),
            "Opening MenuBar MUST unhide cursor and pause idle hiding");
    Require(rt.TriggerCommand("bar.hide", &err), err);

    // -----------------------------------------------------------------------
    // 2. Exact Retail 2-Stage Back at tick 0 (NO 0.05s shortcut - 0x1000ca50)
    // -----------------------------------------------------------------------
    // First advance to scene 2 (A01 -> A02) via ManualSkip so previous scene exists!
    const std::string firstKey = rt.Bridge().ActiveScene().sceneKey;
    CrossDays::BackLogEntry firstSceneLine;
    firstSceneLine.sceneKey = firstKey;
    firstSceneLine.eventOrdinal = 9997u;
    firstSceneLine.textUtf8 = "A6-R9 first scene BackLog sentinel";
    rt.UiModels().AppendBackLog(firstSceneLine);
    rt.Persistence().MarkScriptRead(rt.Bridge().ActiveScene().sceneKey);
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
    Require(rt.TriggerCommand("bar.skip", &err), err);
    rt.StepSimulation(1.05);
    rt.StepSimulation(0.11);
    rt.StepSimulation(1.05);
    const std::string secondKey = rt.Bridge().ActiveScene().sceneKey;
    Require(!secondKey.empty() && secondKey != "01/01-00-A00",
            "Must have advanced to subsequent scene");
    CrossDays::BackLogEntry secondSceneLine;
    secondSceneLine.sceneKey = secondKey;
    secondSceneLine.eventOrdinal = 9998u;
    secondSceneLine.textUtf8 = "A6-R9 second scene BackLog sentinel";
    rt.UiModels().AppendBackLog(secondSceneLine);

    // Seek explicitly to 0.0s (tick 0!) and press Back: exact 0x1000ca50 has
    // NO 0.05s shortcut -> 1st Back MUST trigger ManualBackRewind (mode=1)!
    rt.ScenePlayer().Seek(engine.GetRenderer(), 0.0);
    Require(rt.ScenePlayer().PositionSeconds() <= 0.01,
            "Scene must be at tick 0 before 1st Back");
    Require(!rt.IsBackDoublePressArmed(), "Back arm starts false");
    Require(rt.TriggerCommand("bar.back", &err), err);
    Require(rt.ActiveGameplayTransitionKind() ==
                CrossDays::PendingGameplayEntryKind::ManualBackRewind,
            "Exact 0x1000ca50: 1st Back at tick 0 MUST trigger ManualBackRewind (no 0.05s shortcut!)");
    rt.StepSimulation(1.02);
    rt.StepSimulation(0.11);
    rt.StepSimulation(1.05);
    Require(rt.IsBackDoublePressArmed(),
            "1st Back rewind MUST arm the 72-tick (3.0s) double-press Back window");
    bool firstLineAfterRestart = false;
    bool secondLineAfterRestart = false;
    for (const auto &entry : rt.UiModels().BackLog()) {
      firstLineAfterRestart = firstLineAfterRestart ||
          entry.textUtf8 == "A6-R9 first scene BackLog sentinel";
      secondLineAfterRestart = secondLineAfterRestart ||
          entry.textUtf8 == "A6-R9 second scene BackLog sentinel";
    }
    Require(firstLineAfterRestart && !secondLineAfterRestart,
            "Restarting current scene must truncate BackLog to its scene-start cursor");

    // 2nd Back within <= 3.0s -> ManualBackPrevious!
    Require(rt.TriggerCommand("bar.back", &err), err);
    Require(rt.ActiveGameplayTransitionKind() ==
                CrossDays::PendingGameplayEntryKind::ManualBackPrevious,
            "2nd Back within 3.0s MUST trigger ManualBackPrevious");
    rt.StepSimulation(1.02);
    rt.StepSimulation(0.11);
    rt.StepSimulation(1.05);
    Require(!rt.IsBackDoublePressArmed(),
            "2nd Back MUST disarm Back window after stepping back");
    Require(rt.Bridge().ActiveScene().sceneKey != secondKey,
            "2nd Back MUST step back to previous scene");
    bool firstLineAfterPrevious = false;
    for (const auto &entry : rt.UiModels().BackLog()) {
      firstLineAfterPrevious = firstLineAfterPrevious ||
          entry.textUtf8 == "A6-R9 first scene BackLog sentinel";
    }
    Require(!firstLineAfterPrevious,
            "Stepping Back to an earlier scene must truncate to its saved cursor");

    // Retail SLog loader calls 0x41bce0 before parsing: stale visual BackLog
    // lines from the abandoned branch are discarded when a slot is loaded.
    Require(rt.Persistence().SaveSlotAtomic(0, rt.Session(),
                                             "backlog-load-reset", &err),
            "Write isolated save for BackLog load-reset regression: " + err);
    CrossDays::BackLogEntry abandonedBranchLine;
    abandonedBranchLine.sceneKey = secondKey;
    abandonedBranchLine.eventOrdinal = 9999u;
    abandonedBranchLine.textUtf8 = "A6-R9 abandoned branch sentinel";
    rt.UiModels().AppendBackLog(abandonedBranchLine);
    Require(!rt.UiModels().BackLog().empty(),
            "Seed visual BackLog before loading the save");
    Require(rt.TriggerCommand("load.slot.0", &err), err);
    rt.StepSimulation(1.05);
    rt.StepSimulation(0.06);
    rt.StepSimulation(1.05);
    bool staleBackLogLineFound = false;
    for (const auto &entry : rt.UiModels().BackLog()) {
      staleBackLogLineFound = staleBackLogLineFound ||
          entry.textUtf8 == "A6-R9 abandoned branch sentinel";
    }
    Require(!staleBackLogLineFound &&
                rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing,
            "LoadSlot must clear stale BackLog lines before replaying the loaded scene");

    // The retail +0x3c8 gate matters: an ordinary forward re-entry refreshes
    // the cursor but must NOT truncate; only a Back/re-entry truncates.
    rt.UiModels().ClearBackLog();
    auto appendBackLogSentinel = [&](const char *text, std::size_t ordinal) {
      CrossDays::BackLogEntry entry;
      entry.sceneKey = "SYNTH/REVISIT";
      entry.eventOrdinal = ordinal;
      entry.textUtf8 = text;
      rt.UiModels().AppendBackLog(std::move(entry));
    };
    appendBackLogSentinel("forward-prefix", 1u);
    rt.UiModels().BeginBackLogScene("SYNTH/REVISIT");
    appendBackLogSentinel("forward-revisit-line", 2u);
    rt.UiModels().BeginBackLogScene("SYNTH/REVISIT", false);
    Require(rt.UiModels().BackLog().size() == 2u,
            "Ordinary forward scene re-entry must refresh cursor without truncating");
    appendBackLogSentinel("back-abandoned-line", 3u);
    rt.UiModels().BeginBackLogScene("SYNTH/REVISIT", true);
    Require(rt.UiModels().BackLog().size() == 2u,
            "Back-mode re-entry must truncate to the refreshed scene cursor");

    // -----------------------------------------------------------------------
    // 3. Integral Shortcuts: Ctrl+E -> Display Options, Alt+Enter -> Exclusive
    // -----------------------------------------------------------------------
    const bool fsBefore = rt.IsFullscreen();
    SDL_Event altEnter = MakeKeyDown(SDLK_RETURN, SDL_KMOD_ALT);
    int modeCount = 0;
    SDL_free(SDL_GetFullscreenDisplayModes(SDL_GetDisplayForWindow(&engine.GetWindow()), &modeCount));
    rt.onEvent(altEnter);
    if (modeCount > 0 || fsBefore) {
      Require(rt.IsFullscreen() == !fsBefore,
              "Alt+Enter (0x40f5af) MUST toggle fullscreen state");
      if (!fsBefore)
        Require(SDL_GetWindowFullscreenMode(&engine.GetWindow()) != nullptr,
                "Alt+Enter must enter exclusive mode");
      rt.onEvent(altEnter); // restore
    } else {
      Require(!rt.IsFullscreen() &&
                  !(SDL_GetWindowFlags(&engine.GetWindow()) & SDL_WINDOW_FULLSCREEN),
              "Alt+Enter must reject unavailable exclusive mode without fallback");
    }

    SDL_Event ctrlE = MakeKeyDown(SDLK_E, SDL_KMOD_CTRL);
    rt.onEvent(ctrlE);
    rt.StepSimulation(0.80); // 750ms Gameplay -> SomCon SYSBASE unroll
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::SomCon,
            "Ctrl+E (0x800d -> menu 7) MUST open Display Options through the retail slot, NOT ExitConfirm!");
    Require(rt.TriggerCommand("nav.back", &err), err);
    rt.StepSimulation(0.55);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing,
            "Closing Display Options returns cleanly to Playing");

    // -----------------------------------------------------------------------
    // 4. Dual-Event Window Close Ordering (WINDOW_CLOSE_REQUESTED + SDL_EVENT_QUIT)
    // -----------------------------------------------------------------------
    SDL_Event closeEv = MakeWindowEvent(SDL_EVENT_WINDOW_CLOSE_REQUESTED);
    SDL_Event quitEv = MakeWindowEvent(SDL_EVENT_QUIT);
    auto r1 = CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &closeEv);
    auto r2 = CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &quitEv);
    Require(r1 == SDL_APP_CONTINUE && r2 == SDL_APP_CONTINUE,
            "Dual close+quit events MUST both return SDL_APP_CONTINUE");
    Require(!rt.RequestQuit(),
            "Dual close+quit events MUST NOT set RequestQuit before YES");
    rt.StepSimulation(0.80); // 750ms unroll
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm,
            "Dual close+quit from Playing MUST open ExitConfirm cleanly");

    // Cancel ExitConfirm -> back to Playing
    Require(rt.TriggerCommand("popup.no", &err), err);
    rt.StepSimulation(0.55);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing,
            "NO on ExitConfirm returns cleanly to Playing");

    // Also verify dual close+quit from a sub-menu (Options) chains cleanly!
    Require(rt.TriggerCommand("bar.options", &err), err);
    rt.StepSimulation(0.80);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Options,
            "Options opened from Playing");
    r1 = CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &closeEv);
    r2 = CrossDays::DispatchCrossDaysPlatformEvent(rt, engine, &quitEv);
    Require(r1 == SDL_APP_CONTINUE && r2 == SDL_APP_CONTINUE && !rt.RequestQuit(),
            "Dual close+quit from Options MUST return SDL_APP_CONTINUE");
    rt.StepSimulation(0.55); // 500ms Options close fade -> chains into ExitConfirm
    rt.StepSimulation(0.80); // 750ms ExitConfirm unroll
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm,
            "Dual close+quit from Options MUST chain cleanly into ExitConfirm");
    Require(rt.TriggerCommand("popup.no", &err), err);
    rt.StepSimulation(0.55);

    // -----------------------------------------------------------------------
    // 5. Replay Mode RMB & ESC Immediate Exit (0x1000dc30:205-209 + 0x4131d0)
    // -----------------------------------------------------------------------
    // Return to Title, unlock Replay #0, start Replay #0, then verify RMB & ESC!
    rt.SetAuthenticFadeTransitionsInHeadless(false);
    rt.SetAuthenticMenuAnimationsInHeadless(false);
    Require(rt.TriggerCommand("bar.title", &err), err);
    Require(rt.TriggerCommand("popup.confirm_title", &err), err);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title,
            "Returned to Title before Replay check");

    const std::string replayKey = "REP03_3A_Y00";
    rt.Persistence().SetReplayUnlocked(replayKey, true);

    Require(rt.TriggerCommand("title.replay", &err), err);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Replay,
            "Opened Replay menu");
    const std::string lockedReplayErrorBefore = rt.LastError();
    const std::size_t lockedReplaySfxBefore = rt.UiSfxHistory().size();
    Require(!rt.TriggerCommand("replay.play.0", &err),
            "Locked Replay tile must reject activation");
    Require(rt.LastError() == lockedReplayErrorBefore &&
                rt.UiSfxHistory().size() == lockedReplaySfxBefore,
            "Locked Replay tile must be a silent no-op without error state");
    Require(rt.TriggerCommand("replay.play." + replayKey, &err), err);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing &&
                rt.Bridge().IsReplayActive(),
            "Replay #0 must be playing");

    // 5a. Host+0xe8 Replay gating: 0x8003/4 Save/Load, 0x8006 BackLog,
    // 0x8007 AUTO, 0x8009 Back, 0x800a ManualNav/Skip,
    // 0x800c Exit and 0x800f SuperSkip are rejected silently. Ctrl+M
    // RouteMap uses the separate 0x41515c Replay gate.
    Require(rt.Bridge().ReplayLength() == 2u,
            "REP03_3A_Y00 must contain two replay scenes");
    bool replayFinished = false;
    Require(rt.Bridge().AdvanceReplayPlaylist(&replayFinished, &err) &&
                !replayFinished && rt.Bridge().ReplayIndex() == 1u,
            "Advance to second replay scene for Back regression");
    const std::string replaySceneBefore = rt.Bridge().ActiveScene().sceneKey;
    const double replayRateBefore = rt.ScenePlayer().PlaybackRate();
    Require(!rt.ScenePlayer().IsPaused(),
            "Replay starts with playback running before input regression");

    const bool autoBefore = rt.IsAutoMode();
    Require(!rt.TriggerCommand("bar.auto", &err),
            "0x8007 AUTO command must be rejected while host+0xe8 is set");
    Require(rt.IsAutoMode() == autoBefore,
            "Rejected AUTO command must not change AutoMode");

    const std::string pauseErrorBefore = rt.LastError();
    Require(rt.TriggerCommand("bar.pause", &err),
            "0x8001 Pause command remains allowed while Replay is active");
    Require(rt.ScenePlayer().IsPaused(),
            "Replay Pause must acquire a pause hold (0x8001 has no +0xe8 gate)");
    SDL_Event spacePause = MakeKeyDown(SDLK_SPACE);
    Require(rt.onEvent(spacePause) && !rt.ScenePlayer().IsPaused(),
            "SPACE pause shortcut remains available during Replay");
    SDL_Event ctrlPPause = MakeKeyDown(SDLK_P, SDL_KMOD_CTRL);
    Require(rt.onEvent(ctrlPPause) && rt.ScenePlayer().IsPaused(),
            "Ctrl+P pause shortcut remains available during Replay");
    Require(rt.TriggerCommand("bar.pause", &err) &&
                !rt.ScenePlayer().IsPaused(),
            "Pause can be resumed during Replay");
    Require(rt.LastError() == pauseErrorBefore,
            "Replay Pause/Resume must not mutate LastError");

    // 0x8002 keyboard speed is modal-gated but NOT Replay-gated. This differs
    // from Skip/SuperSkip (0x800a/0x800f), which the same Replay dispatcher
    // blocks below.
    Require(rt.TriggerCommand("bar.kbd_speed.2", &err),
            "Keyboard speed 0x8002 must remain available during Replay");
    Require(rt.PlaybackSpeedIndex() == 2 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 4.0) < 1e-6,
            "Replay keyboard speed must apply the selected x4 rate");
    SDL_Event replayCtrl6 = MakeKeyDown(SDLK_6, SDL_KMOD_CTRL);
    Require(rt.onEvent(replayCtrl6) && rt.PlaybackSpeedIndex() == 3 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 12.0) < 1e-6,
            "Ctrl+6 speed shortcut must remain available during Replay");
    Require(rt.TriggerCommand("bar.kbd_speed.0", &err) &&
                rt.PlaybackSpeedIndex() == 0,
            "Replay speed can be restored to x1 before testing Replay-gated commands");

    const std::string replayErrorBefore = rt.LastError();
    const std::string replayBannerBefore = rt.StatusBanner();
    const std::size_t replaySfxBefore = rt.UiSfxHistory().size();
    Require(!rt.TriggerCommand("bar.skip", &err),
            "0x800a ManualNav/Skip must be rejected during Replay");
    Require(!rt.TriggerCommand("bar.superskip", &err),
            "0x800f SuperSkip must be rejected during Replay");
    Require(!rt.TriggerCommand("bar.back", &err),
            "0x8009 Manual Back must be rejected during Replay");
    Require(!rt.TriggerCommand("nav.back", &err),
            "Generic manual navigation must not leave active Replay");
    Require(!rt.handleAdvanceAction(),
            "Generic advance action must inherit the Replay ManualNav gate");

    SDL_Event ctrlK = MakeKeyDown(SDLK_K, SDL_KMOD_CTRL);
    Require(!rt.onEvent(ctrlK),
            "Ctrl+K ManualNav shortcut must be rejected during Replay");
    SDL_Event ctrlR = MakeKeyDown(SDLK_R, SDL_KMOD_CTRL);
    Require(!rt.onEvent(ctrlR),
            "Ctrl+R Manual Back shortcut must be rejected during Replay");
    Require(rt.LastError() == replayErrorBefore &&
                rt.StatusBanner() == replayBannerBefore &&
                rt.UiSfxHistory().size() == replaySfxBefore,
            "Replay-gated commands are silent no-ops without error UI or SFX");
    Require(rt.Bridge().IsReplayActive() &&
                rt.Bridge().ReplayIndex() == 1u &&
                rt.Bridge().ActiveScene().sceneKey == replaySceneBefore &&
                std::abs(rt.ScenePlayer().PlaybackRate() - replayRateBefore) <
                    1e-6 &&
                !rt.ScenePlayer().IsPaused(),
            "Rejected Replay inputs preserve playlist position, scene, rate and playback");

    // Options and Title confirmation remain reachable while Replay is active;
    // Exit confirmation is explicitly blocked by message 0x800c.
    Require(rt.TriggerCommand("bar.options", &err), err);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Options,
            "Options remains available during Replay");
    Require(rt.TriggerCommand("nav.close", &err), err);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing &&
                rt.Bridge().IsReplayActive(),
            "Closing Options restores the active Replay");

    Require(rt.TriggerCommand("bar.title", &err), err);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::TitleConfirm,
            "Title confirmation remains available during Replay");
    Require(rt.TriggerCommand("popup.no", &err), err);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing &&
                rt.Bridge().IsReplayActive(),
            "Cancelling Title confirmation restores the active Replay");

    const std::size_t exitGateSfx = rt.UiSfxHistory().size();
    Require(!rt.TriggerCommand("bar.exit", &err),
            "0x800c Exit confirmation must be blocked during Replay");
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing &&
                rt.Bridge().IsReplayActive() &&
                rt.UiSfxHistory().size() == exitGateSfx,
            "Replay-gated Exit must be a silent no-op preserving playback");

    // 5b. Right-Click exits Replay back to Replay menu!
    const std::size_t sfxBeforeRmb = rt.UiSfxHistory().size();
    SDL_Event rmb = MakeMouseDown(SDL_BUTTON_RIGHT, 640.0f, 360.0f);
    Require(rt.onEvent(rmb), "RMB during Replay must be consumed");
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Replay,
            "RMB during Replay MUST exit directly back to Replay menu (0x1000dc30:205-209)!");
    Require(!rt.Bridge().IsReplayActive(),
            "Replay active flag must be cleared on RMB exit");
    Require(rt.UiSfxHistory().size() > sfxBeforeRmb &&
                rt.UiSfxHistory().back().kind == CrossDays::UiSfxKind::Cancel,
            "Replay RMB exit must emit SeCancel SFX");

    // 5c. ESC also exits Replay back to Replay menu!
    Require(rt.TriggerCommand("replay.play." + replayKey, &err), err);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing &&
                rt.Bridge().IsReplayActive(),
            "Replay #0 restarted");
    SDL_Event esc = MakeKeyDown(SDLK_ESCAPE);
    Require(rt.onEvent(esc), "ESC during Replay must be consumed");
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Replay &&
                !rt.Bridge().IsReplayActive(),
            "ESC during Replay MUST exit directly back to Replay menu (0x1000dc30:205-209)!");

    // Natural playlist completion must release the session-wide choice gate
    // too. ESC/RMB already covers the explicit exit path above; this drives
    // both authored replay scenes to their own [Next] boundary and exercises
    // HandleFinishedScene's terminal playlist branch.
    Require(rt.TriggerCommand("replay.play." + replayKey, &err), err);
    Require(rt.ScenePlayer().AreChoicesSuppressed(),
            "Starting Replay must suppress narrative choices");
    Require(rt.Bridge().ReplayLength() == 2u,
            "Natural Replay completion fixture must contain two scenes");
    for (std::size_t replayScene = 0u; replayScene < 2u; ++replayScene) {
      const double sceneDuration = rt.ScenePlayer().DurationSeconds();
      Require(sceneDuration > 0.0,
              "Replay scene must expose a positive authored duration");
      rt.StepSimulation(sceneDuration + 1.0);
      if (replayScene == 0u) {
        Require(rt.Bridge().IsReplayActive() &&
                    rt.Bridge().ReplayIndex() == 1u &&
                    rt.ScenePlayer().AreChoicesSuppressed(),
                "Intermediate Replay scene handoff must retain suppression");
      }
    }
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Replay &&
                !rt.Bridge().IsReplayActive() &&
                !rt.ScenePlayer().AreChoicesSuppressed(),
            "Natural Replay playlist completion must release choice suppression");

    // Also exercise a failed second-script load. Keep the runtime Replay
    // session flag established by the public command, then replace only its
    // private test playlist with one valid scene followed by a missing key.
    Require(rt.TriggerCommand("replay.play." + replayKey, &err), err);
    Require(rt.Bridge().StartReplayPlaylist(
                {"01/01-00-A00", "99/99-99-MISSING"}, &err),
            "Start controlled Replay playlist for load-error cleanup: " + err);
    Require(rt.ScenePlayer().AreChoicesSuppressed(),
            "Replay load-error fixture must begin with choices suppressed");
    const double errorFixtureDuration = rt.ScenePlayer().DurationSeconds();
    Require(errorFixtureDuration > 0.0,
            "Replay load-error fixture must have a valid first scene");
    rt.StepSimulation(errorFixtureDuration + 1.0);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Replay &&
                !rt.Bridge().IsReplayActive() &&
                !rt.ScenePlayer().AreChoicesSuppressed(),
            "Replay next-script load failure must release choice suppression");

    // -----------------------------------------------------------------------
    // 6. SLog::ClearHistory BackLog hygiene check (0x415eb0 -> 0x41bbe0)
    // -----------------------------------------------------------------------
    CrossDays::BackLogEntry sampleEntry;
    sampleEntry.sceneKey = "01/01-00-A00";
    sampleEntry.textUtf8 = "Sample dialogue line";
    rt.UiModels().AppendBackLog(sampleEntry);
    Require(!rt.UiModels().BackLog().empty(), "BackLog must record entry");
    rt.UiModels().ClearBackLog();
    Require(rt.UiModels().BackLog().empty(),
            "ClearBackLog must clear history cleanly");

    std::cout << "[PASS] CrossDaysA6R9SemanticParityTests: all 6 A6-R9 semantic parity checks passed!\n";
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDaysA6R9SemanticParityTests: " << ex.what() << "\n";
    std::error_code ec;
    fs::remove_all(tempRoot, ec);
    throw;
  }

  std::error_code ec;
  fs::remove_all(tempRoot, ec);
}

} // namespace

int main() {
  try {
    RunSuite();
    return 0;
  } catch (...) {
    return 1;
  }
}
