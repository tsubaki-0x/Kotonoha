#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>
#include <CrossDays/CrossDaysUiModels.hpp>
#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

int gFailures = 0;

void Check(bool cond, const char *expr, int line) {
  if (!cond) {
    std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
    ++gFailures;
  }
}

#define EXPECT(cond) Check((cond), #cond, __LINE__)

struct TempDirGuard {
  fs::path dir;
  explicit TempDirGuard(const std::string &tag) {
    dir = fs::temp_directory_path() /
          ("cd_a6r10_" + tag + "_" + std::to_string(SDL_GetPerformanceCounter()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
  }
  ~TempDirGuard() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};

struct RuntimeGuard {
  CrossDays::CrossDaysGameRuntime &rt;
  ~RuntimeGuard() { rt.Shutdown(); }
};

fs::path RetailPacksDir() {
  return fs::path(R"(D:\Cross Days - Retail Limpo\Packs)");
}

fs::path EnglishPatchDir() {
  return fs::path(R"(D:\Cross Days - Retail Limpo\Packs - english)");
}

CrossDays::CrossDaysLaunchConfig MakeTestConfig(const TempDirGuard &tmp) {
  CrossDays::CrossDaysLaunchConfig cfg;
  cfg.packsDir = RetailPacksDir();
  cfg.documentsDir = tmp.dir / "Documents";
  cfg.configDir = tmp.dir / "Config";
  cfg.ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  cfg.stylesAssPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  cfg.headlessSmoke = true;
  cfg.skipIntro = true;
  cfg.initialResolution = CrossDays::ResolutionGrid::Res1280x720;
  return cfg;
}

Kotonoha::EngineOptions MakeEngineOptions(const CrossDays::CrossDaysLaunchConfig &cfg) {
  Kotonoha::EngineOptions eo;
  eo.rendererOverride = "software";
  eo.persistSettings = false;
  eo.subtitleStylePath = cfg.stylesAssPath.string();
  return eo;
}

CrossDays::OrsScript MakeSomConSyntheticScript() {
  CrossDays::OrsScript sc;

  CrossDays::OrsEvent bg;
  bg.ordinal = 0u;
  bg.lineNumber = 1u;
  bg.kind = CrossDays::OrsCommandKind::CreateBG;
  bg.rawCommand = "CreateBG";
  bg.modeTag = "BGS";
  bg.resourcePath = "01-00/01-00-A00-001.PNG";
  bg.startTick = 0;
  bg.endTick = 300;
  bg.hasStartTick = true;
  bg.hasEndTick = true;
  sc.events.push_back(bg);

  CrossDays::OrsEvent som;
  som.ordinal = 1u;
  som.lineNumber = 2u;
  som.kind = CrossDays::OrsCommandKind::MoveSom;
  som.rawCommand = "MoveSom";
  som.hasNumericParam = true;
  som.numericParam = 3;
  som.startTick = 24;   // 1.0s
  som.endTick = 240;    // 10.0s
  som.hasStartTick = true;
  som.hasEndTick = true;
  sc.events.push_back(som);

  CrossDays::OrsEvent nxt;
  nxt.ordinal = 2u;
  nxt.lineNumber = 3u;
  nxt.kind = CrossDays::OrsCommandKind::Next;
  nxt.rawCommand = "Next";
  nxt.startTick = 300;
  nxt.hasStartTick = true;
  sc.events.push_back(nxt);
  return sc;
}

void TestSomConPauseResumeAndSeek() {
  TempDirGuard tmp("somcon");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));

  auto &sp = rt.ScenePlayer();
  const auto synth = MakeSomConSyntheticScript();

  // 1. Graceful no-hardware isolation (ZERO physical USB/COM I/O).
  sp.SetSomEnabled(true);
  sp.SetSomHardwareConnected(false);
  EXPECT(sp.LoadParsedScript("Script/SYNTH/SOMCON.ORS", synth, &err, false));
  sp.Advance(engine.GetRenderer(), 1.5);
  {
    const auto t = sp.SnapshotTelemetry();
    EXPECT(!t.somActive);
    EXPECT(!t.somSuspendedByPause);
  }

  // 2. Software-only SomCon FSM (CrossDays.exe 0x412de0 / 0x411cb0 / 0x411d30 /
  //    0x412e10 / 0x4140a0): Pause suspends, nested Pause preserves suspension,
  //    Resume restores, Seek clears, and tick >= endTick expires cleanly!
  sp.SetSomHardwareConnected(true);
  EXPECT(sp.LoadParsedScript("Script/SYNTH/SOMCON.ORS", synth, &err, false));
  sp.Advance(engine.GetRenderer(), 1.5);
  {
    const auto t = sp.SnapshotTelemetry();
    EXPECT(t.somActive);
    EXPECT(!t.somSuspendedByPause);
    EXPECT(t.somIntensity == 3);
    EXPECT(t.somPwm > 0u);
  }
  sp.AcquirePauseHold(CrossDays::CrossDaysScenePlayer::PauseReason::Manual);
  {
    const auto t = sp.SnapshotTelemetry();
    EXPECT(!t.somActive);
    EXPECT(t.somSuspendedByPause);
    EXPECT(t.somIntensity == 3);
    EXPECT(t.somPwm > 0u);
  }
  sp.AcquirePauseHold(CrossDays::CrossDaysScenePlayer::PauseReason::ModalOverlay);
  sp.ReleasePauseHold(CrossDays::CrossDaysScenePlayer::PauseReason::ModalOverlay);
  {
    const auto t = sp.SnapshotTelemetry();
    EXPECT(!t.somActive);
    EXPECT(t.somSuspendedByPause);
  }
  sp.ReleasePauseHold(CrossDays::CrossDaysScenePlayer::PauseReason::Manual);
  {
    const auto t = sp.SnapshotTelemetry();
    EXPECT(t.somActive);
    EXPECT(!t.somSuspendedByPause);
  }
  sp.Seek(engine.GetRenderer(), 0.0);
  {
    const auto t = sp.SnapshotTelemetry();
    EXPECT(!t.somActive);
    EXPECT(!t.somSuspendedByPause);
    EXPECT(t.somIntensity == 0);
    EXPECT(t.somPwm == 0u);
  }
  sp.Advance(engine.GetRenderer(), 1.5);
  EXPECT(sp.SnapshotTelemetry().somActive);
  sp.Advance(engine.GetRenderer(), 9.0);
  {
    const auto t = sp.SnapshotTelemetry();
    EXPECT(!t.somActive);
    EXPECT(!t.somSuspendedByPause);
    EXPECT(t.somIntensity == 0);
  }
}

void TestBackSecondPressDuringFadeInFromBlack() {
  TempDirGuard tmp("back_fadein");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  rt.SetAuthenticFadeTransitionsInHeadless(true);
  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  for (int i = 0; i < 60; ++i)
    rt.StepSimulation(0.05);
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
  const std::string scene0 = rt.Bridge().ActiveScene().sceneKey;

  // Skip to scene 1 so Back has a valid previous scene!
  EXPECT(rt.TriggerCommand("bar.skip", &err));
  for (int i = 0; i < 60; ++i)
    rt.StepSimulation(0.05);
  const std::string scene1 = rt.Bridge().ActiveScene().sceneKey;
  EXPECT(scene1 != scene0);

  // Advance > 4s mid-scene so Back window is disarmed
  for (int i = 0; i < 90; ++i)
    rt.StepSimulation(0.05);
  EXPECT(!rt.IsBackDoublePressArmed());

  // 1st Back -> 1000ms FadeOut -> 100ms BlackHold -> FadeInFromBlack (unlocked!)
  EXPECT(rt.TriggerCommand("bar.back", &err));
  EXPECT(rt.ActiveGameplayTransitionPhase() ==
         CrossDays::GameplayTransitionPhase::FadeOutToBlack);
  for (int i = 0; i < 20; ++i)
    rt.StepSimulation(0.05);
  EXPECT(rt.ActiveGameplayTransitionPhase() ==
         CrossDays::GameplayTransitionPhase::BlackHoldInit);
  for (int i = 0; i < 3; ++i)
    rt.StepSimulation(0.05);
  EXPECT(rt.ActiveGameplayTransitionPhase() ==
         CrossDays::GameplayTransitionPhase::FadeInFromBlack);
  EXPECT(rt.IsBackDoublePressArmed());
  EXPECT(rt.Bridge().ActiveScene().sceneKey == scene1);

  // 2nd Back pressed DURING 1000ms FadeInFromBlack (within 72-tick / 3.0s window)!
  EXPECT(rt.TriggerCommand("bar.back", &err));
  EXPECT(rt.ActiveGameplayTransitionPhase() ==
         CrossDays::GameplayTransitionPhase::FadeOutToBlack);
  for (int i = 0; i < 60; ++i)
    rt.StepSimulation(0.05);
  EXPECT(rt.Bridge().ActiveScene().sceneKey == scene0);
  EXPECT(!rt.ScenePlayer().IsPaused());
}

void TestSLogClearHistoryAndPersistenceContracts() {
  TempDirGuard tmp("slog_persist");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));

  CrossDays::BackLogEntry entry;
  entry.sceneKey = "01/01-00-A00";
  entry.textUtf8 = "Test BackLog entry";
  rt.UiModels().AppendBackLog(entry);
  EXPECT(!rt.UiModels().BackLog().empty());

  Kotonoha_KtrfError kerr{};
  EXPECT(rt.Session().State().WriteSessionInt("Yuu_Feel", 77, &kerr));
  CrossDays::CrossDaysSLogRecord tag3;
  tag3.tag = 3;
  tag3.name = u"01/01-00-A00";
  std::vector<CrossDays::CrossDaysSLogRecord> hist = {tag3};
  EXPECT(rt.Persistence().SaveSlotAtomic(0, rt.Session(), "TestLabel", &err,
                                         hist));

  const auto slots = rt.Persistence().ListSaveSlots(4);
  EXPECT(slots[0].occupied);
  EXPECT(slots[0].routeVersionBits == 0x3f800000u);
  EXPECT(slots[0].historyRecordCount == 1u);

  // Exact CrossDays.exe 0x41bbe0: ClearHistory clears ONLY visual BackLog,
  // preserving tag=1, tag=3 delta history on disk, and session flags!
  rt.UiModels().ClearBackLog();
  EXPECT(rt.UiModels().BackLog().empty());
  std::int64_t feel = 0;
  EXPECT(rt.Session().State().ReadSessionInt("Yuu_Feel", &feel, &kerr));
  EXPECT(feel == 77);

  CrossDays::CrossDaysSaveSlotSummary sum{};
  EXPECT(rt.Persistence().LoadSlot(0, &rt.Session(), &sum, &err));
  EXPECT(sum.historyRecordCount == 1u);
  EXPECT(sum.routeVersionBits == 0x3f800000u);

  // Config.DAT FullInstall roundtrip ("-1" for full HDD local --packs install)
  const auto cfgDat =
      CrossDays::CrossDaysUiModels::OptionsToConfigDat(rt.Options());
  const auto it = cfgDat.values.find("FullInstall");
  EXPECT(it != cfgDat.values.end() && it->second == "-1");
}

void TestCursorIdleFullMatrix() {
  TempDirGuard tmp("cursor_matrix");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  std::string err;
  EXPECT(!rt.IsCursorIdleTrackingEnabled());
  rt.StepSimulation(4.0);
  EXPECT(!rt.IsCursorHiddenByIdle());

  EXPECT(rt.TriggerCommand("title.new_game", &err));
  EXPECT(rt.IsCursorIdleTrackingEnabled());
  SDL_Event mv{};
  mv.type = SDL_EVENT_MOUSE_MOTION;
  mv.motion.x = 640.0f;
  mv.motion.y = 360.0f;
  (void)rt.onEvent(mv);
  rt.StepSimulation(2.5);
  EXPECT(!rt.IsCursorHiddenByIdle());
  // Zero-delta WM_MOUSEMOVE must NOT reset 3000ms idle timer (0x436210)!
  (void)rt.onEvent(mv);
  rt.StepSimulation(0.6);
  EXPECT(rt.IsCursorHiddenByIdle());

  EXPECT(rt.TriggerCommand("bar.options", &err));
  EXPECT(!rt.IsCursorHiddenByIdle());
  EXPECT(!rt.IsCursorIdleTrackingEnabled());
}

} // namespace

int main() {
  if (!fs::exists(RetailPacksDir() / "Script.GPK") ||
      !fs::exists(RetailPacksDir() / "System.GPK")) {
    std::cout << "[SKIP] Retail Packs not found\n";
    return 0;
  }
  TestSomConPauseResumeAndSeek();
  TestBackSecondPressDuringFadeInFromBlack();
  TestSLogClearHistoryAndPersistenceContracts();
  TestCursorIdleFullMatrix();
  if (gFailures > 0) {
    std::cerr << "[FAIL] CrossDaysA6R10ArchitectureAndParityTests: "
              << gFailures << " failure(s)\n";
    return 1;
  }
  std::cout << "[PASS] CrossDaysA6R10ArchitectureAndParityTests (all 4 suites)\n";
  return 0;
}
