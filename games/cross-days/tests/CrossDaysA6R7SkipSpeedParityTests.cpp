#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>

#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

// A6-R7-P0.1 Independent Validation Suite:
// Exact retail Skip (>>|, Ctrl+K), SuperSkip (Ctrl+F), MenuBar speeds (x1..x32),
// Keyboard speeds (Ctrl+1/2/4/6/8), MouseWheel speed, EndRoll/SetSELECT locks,
// and A6-R6 regression guards (MenuBar 41-note chimes + Pause).
// Tested across:
//   Baseline A: Virgin profile (no GlobalFlag.DAT, Config.DAT [Skip]="0")
//   Baseline B: Disposable copy of forensic GlobalFlag.DAT ([Skip]="0")
//   Baseline C: Virgin profile with ENABLE SKIP = ON ([Skip]="-1")

namespace {

namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

fs::path MakeTempDir(const char *tag) {
  const auto dir = fs::temp_directory_path() /
                   (std::string("cross-days-a6r7-skip-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(dir);
  return dir;
}

void SendCtrlKey(CrossDays::CrossDaysGameRuntime &rt, SDL_Keycode key) {
  SDL_Event ev{};
  ev.type = SDL_EVENT_KEY_DOWN;
  ev.key.key = key;
  ev.key.mod = SDL_KMOD_LCTRL;
  ev.key.repeat = false;
  rt.onEvent(ev);
}

void SendWheel(CrossDays::CrossDaysGameRuntime &rt, float dy) {
  SDL_Event ev{};
  ev.type = SDL_EVENT_MOUSE_WHEEL;
  ev.wheel.y = dy;
  rt.onEvent(ev);
}

void TestMenuBarSkipUsesPersistedSuperSkipFlag(
    const fs::path &packsDir, const fs::path &ktrfPath,
    const fs::path &stylesPath, bool superSkipEnabled) {
  const fs::path tempRoot = MakeTempDir(
      superSkipEnabled ? "menubar-superskip-on" : "menubar-superskip-off");
  CrossDays::CrossDaysLaunchConfig cfg;
  cfg.packsDir = packsDir;
  cfg.documentsDir = tempRoot / "docs";
  cfg.configDir = tempRoot / "cfg";
  cfg.ktrfPath = ktrfPath;
  cfg.stylesAssPath = stylesPath;
  cfg.headlessSmoke = true;
  cfg.skipIntro = true;

  std::string err;
  CrossDays::CrossDaysPersistence configWriter(cfg.documentsDir, cfg.configDir);
  CrossDays::CrossDaysUiOptionsState persistedOptions;
  persistedOptions.superSkipEnabled = superSkipEnabled;
  Require(configWriter.SaveConfigDatAtomic(
              CrossDays::CrossDaysUiModels::OptionsToConfigDat(
                  persistedOptions),
              &err),
          "Write disposable SuperSkip Config.DAT fixture: " + err);

  Kotonoha::EngineOptions eo;
  eo.rendererOverride = "software";
  eo.persistSettings = false;
  eo.subtitleStylePath = cfg.stylesAssPath.string();
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, eo);
  struct RuntimeGuard {
    CrossDays::CrossDaysGameRuntime &runtime;
    fs::path tempRoot;
    ~RuntimeGuard() {
      runtime.Shutdown();
      std::error_code ec;
      fs::remove_all(tempRoot, ec);
    }
  } guard{rt, tempRoot};

  Require(rt.Options().superSkipEnabled == superSkipEnabled,
          "Runtime must load persisted SuperSkip option before MenuBar input");
  Require(rt.TriggerCommand("title.new_game", &err), err);
  Require(rt.TriggerCommand("bar.show", &err), err);

  CrossDays::CrossDaysUiSurfaceResolver probe(
      engine, std::shared_ptr<Kotonoha::AssetProvider>(
                  const_cast<Kotonoha::AssetProvider *>(rt.AssetProvider()),
                  [](Kotonoha::AssetProvider *) {}));
  const auto *cmap =
      probe.LoadMenuBarCmap(CrossDays::ResolutionGrid::Res1280x720);
  Require(cmap != nullptr, "Load authentic MenuBar CMAP for item-index-3 test");
  std::pair<float, float> point{-1.0f, -1.0f};
  for (int y = 0; y < cmap->Height() && point.first < 0.0f; ++y) {
    for (int x = 0; x < cmap->Width(); ++x) {
      if (cmap->HitAt(x, y) == 4) {
        point = {x + 0.5f, y + 0.5f};
        break;
      }
    }
  }
  Require(point.first >= 0.0f,
          "Authentic MenuBar CMAP must contain Skip item ID 4");
  rt.HoverLogical(point.first, point.second);
  Require(rt.HoveredCmapId() == 4,
          "Pointer must resolve to authentic MenuBar Skip item ID 4");
  rt.ClearUiSfxHistory();
  Require(rt.ClickLogical(point.first, point.second),
          "Click authentic MenuBar item index 3 / CMAP ID 4");
  Require(!rt.UiSfxHistory().empty(),
          "MenuBar Skip click must record the selected retail action");
  const std::string expectedAction =
      superSkipEnabled ? "bar.superskip" : "bar.skip";
  Require(rt.UiSfxHistory().back().action == expectedAction,
          "MenuBar item index 3 must dispatch according to persisted SuperSkip flag");
  probe.Shutdown();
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

  // =========================================================================
  // BASELINE A: Virgin profile (GlobalFlag.DAT absent, Config [Skip]="0")
  // =========================================================================
  {
    const fs::path tempRoot = MakeTempDir("baselineA");
    CrossDays::CrossDaysLaunchConfig cfg;
    cfg.packsDir = packsDir;
    cfg.documentsDir = tempRoot / "docs";
    cfg.configDir = tempRoot / "cfg";
    cfg.ktrfPath = ktrfPath;
    cfg.stylesAssPath = stylesPath;
    cfg.headlessSmoke = true;
    cfg.skipIntro = true;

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

    std::string err;
    Require(rt.Options().skipReadOnly,
            "Baseline A default MUST be skipReadOnly=true (Config [Skip]=0)");
    Require(rt.TriggerCommand("title.new_game", &err), err);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing,
            "Must enter Playing");
    Require(!rt.ScenePlayer().IsSkipAllowedNow(),
            "Baseline A scene 1 (unread) MUST have host+0x70() == false");
    Require(rt.ScenePlayer().IsSkipCommandAllowedNow(),
            "Baseline A scene 1 MUST allow Skip (>>|, Ctrl+K) per FUN_1000c9c0(3) + FUN_00414140(2)!");
    Require(rt.IsMenuBarButtonEnabled(3),
            "MenuBar btnIdx 3 (Skip >>|) MUST be enabled on unread scenes");
    for (int k = 4; k <= 8; ++k) {
      Require(!rt.IsMenuBarButtonEnabled(k),
              "Baseline A MenuBar speed button " + std::to_string(k) +
                  " MUST be disabled on unread scene");
    }

    // MenuBar speed clicks MUST fail silently on unread scenes (FUN_1000dc30)
    rt.ClearUiSfxHistory();
    Require(!rt.TriggerCommand("bar.speed.2", &err),
            "Baseline A bar.speed.2 must be blocked");
    Require(rt.UiSfxHistory().empty(),
            "Disabled MenuBar speed click must be 100% SILENT");

    // MouseWheel speed MUST NOT change rate on unread scene (FUN_00417930:254)
    SendWheel(rt, 1.0f);
    Require(rt.PlaybackSpeedIndex() == 0 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 1.0) < 1e-6,
            "MouseWheel must be blocked when host+0x70()==false");

    // Keyboard Ctrl+1/2/4/6/8 (0x8002 -> FUN_004136e0) MUST WORK even on unread!
    SendCtrlKey(rt, SDLK_4);
    Require(rt.PlaybackSpeedIndex() == 2 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 4.0) < 1e-6,
            "Ctrl+4 must set 4x speed even on unread scene (FUN_00414f40 -> FUN_004136e0)");
    const double posBefore = rt.ScenePlayer().SnapshotTelemetry().positionSeconds;
    rt.StepSimulation(0.25);
    const double posAfter = rt.ScenePlayer().SnapshotTelemetry().positionSeconds;
    Require((posAfter - posBefore) >= 0.85,
            "4x speed must visibly accelerate scene clock (~1.0s in 0.25s real dt)");

    // Ctrl+8 -> 24x (x32 button), verify audio muted >= 4x
    SendCtrlKey(rt, SDLK_8);
    Require(rt.PlaybackSpeedIndex() == 4 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 24.0) < 1e-6,
            "Ctrl+8 must set 24x speed");

    // Pause toggle + Skip releases manual pause (FUN_00413640) & advances scene!
    Require(rt.TriggerCommand("bar.pause", &err), err);
    Require(rt.ScenePlayer().IsPaused(), "Pause must work (owner-approved)");
    const std::string sc0 = rt.Bridge().ActiveScene().sceneKey;
    const double skipPos0 = rt.ScenePlayer().SnapshotTelemetry().positionSeconds;
    Require(rt.TriggerCommand("bar.skip", &err),
            "Baseline A bar.skip (>>|) MUST WORK on unread scene: " + err);
    Require(!rt.ScenePlayer().IsPaused(),
            "bar.skip must release manual pause (FUN_00413640)");
    const bool movedInSceneOrNext =
        (rt.Bridge().ActiveScene().sceneKey != sc0) ||
        (rt.ScenePlayer().SnapshotTelemetry().positionSeconds > skipPos0 + 0.5);
    Require(movedInSceneOrNext,
            "bar.skip must advance to [SkipFRAME] or [Next] on unread scene");

    // Advance until [Next] enters unread scene 01/01-00-A01 -> verify speed auto-resets to x1 (FUN_00417510:1364)!
    int skipSafety = 0;
    while (rt.Bridge().ActiveScene().sceneKey == sc0 && skipSafety < 12) {
      Require(rt.TriggerCommand("bar.skip", &err), err);
      ++skipSafety;
    }
    Require(rt.Bridge().ActiveScene().sceneKey != sc0,
            "Repeated bar.skip must advance from scene 1 to scene 2 on virgin profile");
    Require(rt.PlaybackSpeedIndex() == 0 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 1.0) < 1e-6,
            "Entering unread scene via [Next] MUST reset speed to x1 (FUN_00417510:1364-1367)");
    Require(rt.Persistence().IsScriptRead(sc0),
            "Completed scene 1 must now be marked read (natural completion, NOT fabricated)");
    Require(!rt.Persistence().IsScriptRead(rt.Bridge().ActiveScene().sceneKey),
            "Newly entered scene 2 must remain unread until completed");

    // Ctrl+K works on unread scene 2
    const std::string sc1 = rt.Bridge().ActiveScene().sceneKey;
    SendCtrlKey(rt, SDLK_K);
    Require(rt.Bridge().ActiveScene().sceneKey != sc1 ||
                rt.ScenePlayer().SnapshotTelemetry().positionSeconds > 0.5,
            "Ctrl+K must advance unread scene 2");

    // Ctrl+F SuperSkip on unread scene: skips current scene and STOPS cleanly on next unread!
    const std::string beforeSuper = rt.Bridge().ActiveScene().sceneKey;
    SendCtrlKey(rt, SDLK_F);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing,
            "SuperSkip on virgin profile must stay in Playing");
    if (rt.Bridge().ActiveScene().sceneKey != beforeSuper) {
      Require(!rt.Persistence().IsScriptRead(rt.Bridge().ActiveScene().sceneKey),
              "SuperSkip must stop at the start of the next unread scene when ENABLE SKIP is OFF");
    }

    // EndRoll's unread latch is separate from the keyboard-speed modal gate.
    // Retail 0x8002 checks +0x19c only; 0x4125c0's x1 reset is a one-shot
    // action on EndRoll entry, not a persistent keyboard-speed lock.
    rt.ScenePlayer().SetEndRollActiveForTest(true);
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(false);
    Require(rt.ScenePlayer().IsSkipBlockedByUnreadEndRoll(),
            "Unread EndRoll must flag IsSkipBlockedByUnreadEndRoll");
    Require(rt.ScenePlayer().IsSkipCommandAllowedNow(),
            "Skip/SuperSkip command gate must remain open during unread EndRoll (retail item 3 and case 6 do not use +0x430)");
    Require(rt.IsMenuBarButtonEnabled(3),
            "The normal Skip MenuBar item (index 3) must remain enabled during unread EndRoll");
    Require(rt.TriggerCommand("bar.pause", &err),
            "Pause command must remain accepted during unread EndRoll");
    Require(rt.ScenePlayer().IsPaused(),
            "Pause must take effect during unread EndRoll");
    Require(rt.TriggerCommand("bar.pause", &err),
            "Resume command must remain accepted during unread EndRoll");
    Require(!rt.ScenePlayer().IsPaused(),
            "Resume must release the pause during unread EndRoll");
    Require(rt.TriggerCommand("bar.kbd_speed.2", &err),
            "Ctrl+4 must remain accepted during unread EndRoll (retail 0x8002 gate is modal-only)");
    Require(rt.PlaybackSpeedIndex() == 2 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 4.0) < 1e-6,
            "Accepted Ctrl+4 must set the requested speed during unread EndRoll");
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
    Require(!rt.ScenePlayer().IsSkipBlockedByUnreadEndRoll(),
            "Read EndRoll must clear the unread EndRoll latch");
    rt.ScenePlayer().SetEndRollActiveForTest(false);

    // Retail 0x4209c0 dispatches [EndRoll] to 0x4125c0(true). That routine
    // queries GlobalFlag[current script] and calls HostVtable66 +0x74(0)
    // (0x4136e0) when unread, forcing the current/saved speed index to x1.
    const std::string endRollOrs =
        "[EndRoll]=\"00:01:00, 00:02:00\";\n"
        "[Next]=\"00:03:00\";\n";
    CrossDays::OrsScript endRollScript;
    CrossDays::OrsParseError endRollParseError;
    Require(CrossDays::CrossDaysOrsParser::ParseUtf8(
                endRollOrs, &endRollScript, &endRollParseError),
            "Synthetic EndRoll ORS must parse: " + endRollParseError.message);

    Require(rt.ScenePlayer().LoadParsedScript(
                "Script/TEST/ENDROLL_UNREAD.ORS", endRollScript, &err, false),
            "Load synthetic unread EndRoll scene: " + err);
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(false);
    SendCtrlKey(rt, SDLK_6); // x16 MenuBar tier / 12x engine rate.
    Require(rt.PlaybackSpeedIndex() == 3 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 12.0) < 1e-6,
            "Unread EndRoll fixture must begin at accelerated speed");
    rt.ScenePlayer().Advance(engine.GetRenderer(), 0.10);
    const auto unreadEndRollTelemetry = rt.ScenePlayer().SnapshotTelemetry();
    const auto unreadEndRollCount =
        unreadEndRollTelemetry.executedCommandCounts.count("EndRoll")
            ? unreadEndRollTelemetry.executedCommandCounts.at("EndRoll")
            : 0u;
    Require(rt.ScenePlayer().IsEndRollActive() &&
                rt.PlaybackSpeedIndex() == 0 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 1.0) < 1e-6,
            "Entering unread EndRoll must synchronously reset speed index/rate to x1 (active=" +
                std::to_string(rt.ScenePlayer().IsEndRollActive()) +
                ", count=" + std::to_string(unreadEndRollCount) +
                ", speed=" + std::to_string(rt.PlaybackSpeedIndex()) +
                ", rate=" + std::to_string(rt.ScenePlayer().PlaybackRate()) +
                ", position=" + std::to_string(unreadEndRollTelemetry.positionSeconds) +
                ")");
    SendCtrlKey(rt, SDLK_6);
    Require(rt.PlaybackSpeedIndex() == 3 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 12.0) < 1e-6,
            "Ctrl+6 remains accepted after unread EndRoll's one-shot x1 reset (retail 0x8002)");

    Require(rt.ScenePlayer().LoadParsedScript(
                "Script/TEST/ENDROLL_READ.ORS", endRollScript, &err, false),
            "Load synthetic read EndRoll scene: " + err);
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
    SendCtrlKey(rt, SDLK_6);
    Require(rt.PlaybackSpeedIndex() == 3 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 12.0) < 1e-6,
            "Read EndRoll fixture must retain selected accelerated speed before entry");
    rt.ScenePlayer().Advance(engine.GetRenderer(), 0.10);
    Require(rt.ScenePlayer().IsEndRollActive() &&
                rt.PlaybackSpeedIndex() == 3 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 12.0) < 1e-6,
            "Entering read EndRoll must not force playback speed back to x1");

    // Regression guard: MenuBar hover note still fires on enabled buttons (Pause/Skip)!
    rt.ClearMenuBarNoteHistory();
    rt.HoverLogical(175.0f * 1.6f, 25.0f * 1.6f); // Pause
    rt.HoverLogical(295.0f * 1.6f, 25.0f * 1.6f); // Skip (>>|)
    Require(rt.MenuBarNoteHistory().size() >= 2u,
            "Owner-approved MenuBar chimes must keep firing on Pause & Skip!");
  }

  // =========================================================================
  // BASELINE B: Disposable copy of forensic GlobalFlag.DAT ([Skip]="0")
  // =========================================================================
  const fs::path forensicGf(
      R"(D:\Dev\_research\CrossDays-Laboratory-20261123\GlobalFlag.DAT)");
  if (fs::exists(forensicGf)) {
    const fs::path tempRoot = MakeTempDir("baselineB");
    fs::create_directories(tempRoot / "docs" / "Save");
    fs::copy_file(forensicGf, tempRoot / "docs" / "Save" / "GlobalFlag.DAT",
                  fs::copy_options::overwrite_existing);

    CrossDays::CrossDaysLaunchConfig cfg;
    cfg.packsDir = packsDir;
    cfg.documentsDir = tempRoot / "docs";
    cfg.configDir = tempRoot / "cfg";
    cfg.ktrfPath = ktrfPath;
    cfg.stylesAssPath = stylesPath;
    cfg.headlessSmoke = true;
    cfg.skipIntro = true;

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

    std::string err;
    Require(rt.Options().skipReadOnly,
            "Baseline B must preserve retail ENABLE SKIP = OFF");
    Require(rt.TriggerCommand("title.new_game", &err), err);
    Require(rt.Persistence().IsScriptRead("01/01-00-A00"),
            "Baseline B forensic GlobalFlag.DAT must have 01/01-00-A00 read");
    Require(rt.ScenePlayer().IsSkipAllowedNow(),
            "Baseline B read scene MUST enable host+0x70()");
    for (int k = 4; k <= 8; ++k) {
      Require(rt.IsMenuBarButtonEnabled(k),
              "Baseline B MenuBar speed button " + std::to_string(k) +
                  " MUST be enabled on read scene");
    }
    Require(rt.TriggerCommand("bar.speed.3", &err),
            "Baseline B bar.speed.3 (x16 -> 12x) must succeed: " + err);
    Require(std::abs(rt.ScenePlayer().PlaybackRate() - 12.0) < 1e-6,
            "bar.speed.3 must set 12.0x rate");
    SendWheel(rt, 1.0f);
    Require(rt.PlaybackSpeedIndex() == 4 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 24.0) < 1e-6,
            "Baseline B MouseWheel up must step 12x -> 24x");
    SendWheel(rt, -1.0f);
    Require(rt.PlaybackSpeedIndex() == 3,
            "Baseline B MouseWheel down must step 24x -> 12x");

    // SuperSkip across consecutive read scenes!
    const std::string startKey = rt.Bridge().ActiveScene().sceneKey;
    Require(rt.TriggerCommand("bar.superskip", &err),
            "Baseline B SuperSkip must succeed: " + err);
    Require(rt.Bridge().ActiveScene().sceneKey != startKey,
            "Baseline B SuperSkip must jump past read scene 01/01-00-A00");
  }

  // =========================================================================
  // BASELINE C: Virgin profile with ENABLE SKIP = ON ([Skip]="-1")
  // =========================================================================
  {
    const fs::path tempRoot = MakeTempDir("baselineC");
    CrossDays::CrossDaysLaunchConfig cfg;
    cfg.packsDir = packsDir;
    cfg.documentsDir = tempRoot / "docs";
    cfg.configDir = tempRoot / "cfg";
    cfg.ktrfPath = ktrfPath;
    cfg.stylesAssPath = stylesPath;
    cfg.headlessSmoke = true;
    cfg.skipIntro = true;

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

    std::string err;
    Require(rt.TriggerCommand("title.options", &err), err);
    Require(rt.TriggerCommand("opt.skip_toggle", &err), err);
    Require(!rt.Options().skipReadOnly,
            "Baseline C ENABLE SKIP must be ON (skipReadOnly == false)");
    Require(rt.TriggerCommand("nav.close", &err), err);
    Require(rt.TriggerCommand("title.new_game", &err), err);
    Require(!rt.Persistence().IsScriptRead("01/01-00-A00"),
            "Baseline C scene 1 must still be genuinely unread in GlobalFlag");
    Require(rt.ScenePlayer().IsSkipAllowedNow(),
            "Baseline C ENABLE SKIP ON must unlock host+0x70() on unread scene");
    for (int k = 4; k <= 8; ++k) {
      Require(rt.IsMenuBarButtonEnabled(k),
              "Baseline C MenuBar speed buttons MUST be enabled on unread scene");
    }
    Require(rt.TriggerCommand("bar.speed.4", &err),
            "Baseline C bar.speed.4 (x32 -> 24x) must succeed: " + err);
    const double t0 = rt.ScenePlayer().SnapshotTelemetry().positionSeconds;
    rt.StepSimulation(0.1);
    const double t1 = rt.ScenePlayer().SnapshotTelemetry().positionSeconds;
    Require((t1 - t0) >= 2.0,
            "24x playback must advance >= 2.0s in 0.1s real dt");

    // The same command gates must hold with ENABLE SKIP=All on an actually
    // entered unread EndRoll: keyboard speed and Skip/SuperSkip commands are
    // distinct from the speed-button +0xc0/+0x70 availability composite.
    CrossDays::OrsScript allEndRollScript;
    CrossDays::OrsParseError allEndRollError;
    Require(CrossDays::CrossDaysOrsParser::ParseUtf8(
                "[EndRoll]=\"00:01:00, 00:02:00\";\n"
                "[Next]=\"00:03:00\";\n",
                &allEndRollScript, &allEndRollError),
            "ENABLE SKIP=All EndRoll fixture must parse: " +
                allEndRollError.message);
    Require(rt.ScenePlayer().LoadParsedScript(
                "Script/TEST/ENDROLL_ALL_UNREAD.ORS", allEndRollScript,
                &err, false),
            "Load ENABLE SKIP=All unread EndRoll fixture: " + err);
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(false);
    Require(rt.TriggerCommand("bar.kbd_speed.0", &err),
            "Reset to x1 before entering ENABLE SKIP=All EndRoll fixture: " + err);
    rt.ScenePlayer().Advance(engine.GetRenderer(), 1.1);
    Require(rt.ScenePlayer().IsEndRollActive(),
            "ENABLE SKIP=All fixture must enter unread EndRoll");
    Require(!rt.ScenePlayer().IsSkipAllowedNow(),
            "Unread EndRoll is vetoed by host+0xc0 even when ENABLE SKIP=All makes host+0x70 true");
    for (int k = 4; k <= 8; ++k) {
      Require(!rt.IsMenuBarButtonEnabled(k),
              "Unread EndRoll disables MenuBar speed buttons through host+0xc0");
    }
    Require(rt.ScenePlayer().IsSkipCommandAllowedNow() &&
                rt.IsMenuBarButtonEnabled(3),
            "Skip command/MenuBar item 3 must remain enabled during unread EndRoll with ENABLE SKIP=All");
    Require(rt.TriggerCommand("bar.kbd_speed.2", &err),
            "Keyboard speed command must remain accepted during unread EndRoll with ENABLE SKIP=All");
    Require(rt.PlaybackSpeedIndex() == 2,
            "Keyboard speed command must apply during ENABLE SKIP=All unread EndRoll");
    Require(rt.TriggerCommand("bar.pause", &err) && rt.ScenePlayer().IsPaused(),
            "Pause must remain available during ENABLE SKIP=All unread EndRoll");
    Require(rt.TriggerCommand("bar.pause", &err) && !rt.ScenePlayer().IsPaused(),
            "Resume must remain available during ENABLE SKIP=All unread EndRoll");

    // Toggling ENABLE SKIP OFF while on unread scene resets speed to x1 (FUN_10003e40)
    Require(rt.TriggerCommand("opt.skip_toggle", &err), err);
    Require(rt.PlaybackSpeedIndex() == 0 &&
                std::abs(rt.ScenePlayer().PlaybackRate() - 1.0) < 1e-6,
            "Disabling ENABLE SKIP on unread scene MUST reset speed to x1!");
  }

  // SystemMenu.dll MenuBar item index 3 is config-selected: SuperSkip=0
  // dispatches host+B4(2), while nonzero dispatches host+DC(1), then B4(5).
  TestMenuBarSkipUsesPersistedSuperSkipFlag(packsDir, ktrfPath, stylesPath,
                                             false);
  TestMenuBarSkipUsesPersistedSuperSkipFlag(packsDir, ktrfPath, stylesPath,
                                             true);

  std::cout << "[PASS] CrossDays.A6R7SkipSpeedParityTests (Baselines A, B, C + EndRoll + Chimes)\n";
}

} // namespace

int main() {
  try {
    RunSuite();
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDays.A6R7SkipSpeedParityTests: " << ex.what() << "\n";
    return 1;
  }
}
