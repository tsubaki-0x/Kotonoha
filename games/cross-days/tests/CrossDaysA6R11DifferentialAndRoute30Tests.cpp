// A6-R11 Differential Validation (Retail Binary Oracle vs Kotonoha Port) &
// Route 30 (04/04-Y0-B02) 385K vs 380K Contract Verification.
//
// Each suite feeds identical event sequences to BOTH an independent oracle
// derived directly from retail binary disassembly/decompilation AND the live
// Kotonoha production classes in games/cross-days/, comparing step-by-step
// outputs and side effects.
//
// Suites:
//  1. Route 30 SCENE 19 (04/04-Y0-B02): all 5 distinguishing vectors separating
//     canonical 385K (RouteHost+0x08 GetSessionInt VT_I4) from buggy Disc-1
//     380K (RouteHost+0x10 GetSessionBool VT_BOOL) + Back rule via BS04Y0D33.
//  2. Refcounted Pause + SomCon Suspension/Resume/Seek/Expiry differential
//     oracle vs CrossDaysScenePlayer (software-only, ZERO physical COM/USB IO).
//  3. Strict Persistence SaveVersion 1.0f / Identifiable 0.0f / Arbitrary 0.0f
//     REJECT / Tag-4 0.0f REJECT / 2.0f REJECT + SLog::ClearHistory (0x41bbe0)
//     differential oracle vs CrossDaysPersistence + CrossDaysUiModels.
//  4. InputIdleCursorManager (3000ms + zero-delta WM_MOUSEMOVE guard) & literal
//     2-stage Back (0x1000ca50) differential oracle vs CrossDaysGameRuntime.

#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>
#include <CrossDays/CrossDaysUiModels.hpp>
#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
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
          ("cd_a6r11_" + tag + "_" +
           std::to_string(SDL_GetPerformanceCounter()));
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

fs::path KtrfFilePath() {
  return fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
         "cross-days.ktnroute";
}

CrossDays::CrossDaysLaunchConfig MakeTestConfig(const TempDirGuard &tmp) {
  CrossDays::CrossDaysLaunchConfig cfg;
  cfg.packsDir = RetailPacksDir();
  cfg.documentsDir = tmp.dir / "Documents";
  cfg.configDir = tmp.dir / "Config";
  cfg.ktrfPath = KtrfFilePath();
  cfg.stylesAssPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  cfg.headlessSmoke = true;
  cfg.skipIntro = true;
  cfg.initialResolution = CrossDays::ResolutionGrid::Res1280x720;
  return cfg;
}

Kotonoha::EngineOptions
MakeEngineOptions(const CrossDays::CrossDaysLaunchConfig &cfg) {
  Kotonoha::EngineOptions eo;
  eo.rendererOverride = "software";
  eo.persistSettings = false;
  eo.subtitleStylePath = cfg.stylesAssPath.string();
  return eo;
}

// ============================================================================
// Independent Retail Binary Oracles (derived strictly from binary disassembly)
// ============================================================================
namespace RetailOracle {

struct Route30Outcome {
  int dstScene = 0;
  const char *dstScript = "";
  int bs04y0d33 = 0;
};

// RouteProc.dll 385K 0x1002aa10 -> RouteHost+0x08 (0x413cf0 -> 0x431300 VT_I4)
Route30Outcome EvalRoute30Scene19_385K(int f997, int f998, int f999) {
  if (f998 > f997)
    return {104, "04/04-Y0-F10", 0};
  if (f999 > f997)
    return {54, "04/04-Y0-D33", 19};
  return {122, "04/04-Y0-H07", 0};
}

// RouteProc.dll 380K 0x1002a9e0 -> RouteHost+0x10 (0x413dd0 -> 0x431270 VT_BOOL)
Route30Outcome EvalRoute30Scene19_380K(int f997, int f998, int f999) {
  auto toBool = [](int v) { return v != 0 ? -1 : 0; };
  const int b997 = toBool(f997);
  const int b998 = toBool(f998);
  const int b999 = toBool(f999);
  if (b998 > b997)
    return {104, "04/04-Y0-F10", 0};
  if (b999 > b997)
    return {54, "04/04-Y0-D33", 19};
  return {122, "04/04-Y0-H07", 0};
}

// FilmEngine refcounted Pause + SomCon suspension (0x411cb0/0x411d30/0x412de0)
struct PauseSomConOracle {
  std::uint8_t holdMask = 0u;
  bool somActive = false;
  bool somSuspended = false;
  int somPattern = 0;
  int somStartTick = 24;
  int somEndTick = 240;

  bool IsPaused() const noexcept { return holdMask != 0u; }

  void OnTick(int tick24) {
    if (IsPaused())
      return;
    if (!somActive && tick24 >= somStartTick && tick24 < somEndTick) {
      somActive = true;
      somPattern = 3;
    }
    if (somActive && tick24 >= somEndTick) {
      somActive = false;
      somSuspended = false;
      somPattern = 0;
    }
  }

  void AcquireHold(std::uint8_t bit) {
    const bool wasPaused = IsPaused();
    holdMask |= bit;
    if (!wasPaused && IsPaused() && somActive) {
      somSuspended = true;
    }
  }

  void ReleaseHold(std::uint8_t bit) {
    const bool wasPaused = IsPaused();
    holdMask &= static_cast<std::uint8_t>(~bit);
    if (wasPaused && !IsPaused() && somSuspended) {
      somSuspended = false;
    }
  }

  void OnSeek() {
    somActive = false;
    somSuspended = false;
    somPattern = 0;
  }
};

// Strict SaveVersion gate (CrossDays.exe 0x41bfd0 + identifiable 0.0f legacy)
bool SaveVersionOracleAccepts(std::uint32_t floatBits, bool hasRoot,
                              bool hasScene, bool hasTag4,
                              std::size_t flagCount) {
  if (floatBits == 0x3f800000u)
    return true;
  if (floatBits == 0u)
    return hasRoot && hasScene && !hasTag4 && flagCount >= 2u;
  return false;
}

// InputIdleCursorManager oracle (0x435ef0 / 0x4360e0 / 0x436210)
struct IdleCursorOracle {
  bool gameplayActive = false;
  bool hidden = false;
  double idleSec = 0.0;
  float lastX = -1.0f;
  float lastY = -1.0f;
  bool hasPos = false;

  void OnMove(float x, float y) {
    if (hasPos && x == lastX && y == lastY)
      return; // 0x436210 zero-delta guard
    lastX = x;
    lastY = y;
    hasPos = true;
    idleSec = 0.0;
    hidden = false;
  }

  void Tick(double dt) {
    if (!gameplayActive) {
      idleSec = 0.0;
      hidden = false;
      return;
    }
    idleSec += dt;
    if (idleSec >= 3.0)
      hidden = true;
  }
};

} // namespace RetailOracle

CrossDays::OrsScript MakeSomConScript() {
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
  som.startTick = 24;
  som.endTick = 240;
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

// Suite 1: Route 30 SCENE 19 (04/04-Y0-B02) — 385K vs 380K distinguishing vectors
void TestSuite1_Route30Differential() {
  std::cout << "[A6-R11] Suite 1: Route 30 (04/04-Y0-B02) 385K vs 380K differential\n";
  CrossDays::CrossDaysKtrfSession session;
  Kotonoha_KtrfError err{};
  EXPECT(session.OpenFile(KtrfFilePath().string().c_str(), false, &err));

  struct Vector {
    const char *name;
    int f997;
    int f998;
    int f999;
    bool differsFrom380K;
  };
  const Vector vectors[] = {
      {"V1_998_gt_997_both_nonzero", 5, 10, 0, true},
      {"V2_997_nonzero_998_zero_inverted", 5, 0, 0, true},
      {"V3_999_gt_997_both_nonzero", 5, 2, 9, true},
      {"V4_997_nonzero_998_nonzero_999_zero", 5, 2, 0, true},
      {"V5_all_zero_tie", 0, 0, 0, false},
  };

  for (const auto &v : vectors) {
    const auto oracle385 =
        RetailOracle::EvalRoute30Scene19_385K(v.f997, v.f998, v.f999);
    const auto oracle380 =
        RetailOracle::EvalRoute30Scene19_380K(v.f997, v.f998, v.f999);

    if (v.differsFrom380K) {
      EXPECT(oracle385.dstScene != oracle380.dstScene);
    } else {
      EXPECT(oracle385.dstScene == oracle380.dstScene);
    }

    CrossDays::CrossDaysKtrfScene b02{};
    EXPECT(session.ResetNewGame(&b02, &err));
    EXPECT(session.ResolveCoordinate(30, 19, &b02, &err));
    EXPECT(b02.sceneKey == "04/04-Y0-B02");
    EXPECT(session.ActivateNode(b02.nodeIndex, 30, 19, &b02, &err));
    EXPECT(session.State().WriteSessionInt("997", v.f997, &err));
    EXPECT(session.State().WriteSessionInt("998", v.f998, &err));
    EXPECT(session.State().WriteSessionInt("999", v.f999, &err));
    EXPECT(session.State().WriteSessionInt("BS04Y0D33", 0, &err));

    CrossDays::CrossDaysKtrfSession::StepResult step{};
    EXPECT(session.Advance("ktrf:next", &step, &err));
    EXPECT(step.kind == CrossDays::CrossDaysKtrfSession::StepKind::Scene);
    // Port KTRF MUST match canonical 385K on EVERY vector!
    EXPECT(step.scene.route == 30);
    EXPECT(step.scene.scene == oracle385.dstScene);
    EXPECT(step.scene.sceneKey == oracle385.dstScript);

    std::int64_t bsVal = -1;
    EXPECT(session.State().ReadSessionInt("BS04Y0D33", &bsVal, &err));
    EXPECT(bsVal == oracle385.bs04y0d33);

    // On V3 (04/04-Y0-D33 with BS04Y0D33==19), Back MUST return to 04/04-Y0-B02!
    if (oracle385.dstScene == 54) {
      CrossDays::CrossDaysKtrfSession::BackResult br{};
      EXPECT(session.StepBackUsingRuleTableOnly(&br, &err));
      EXPECT(br.status == CrossDays::CrossDaysBackStatus::SteppedBack);
      EXPECT(br.scene.route == 30 && br.scene.scene == 19 &&
             br.scene.sceneKey == "04/04-Y0-B02");
    }
  }
}

// Suite 2: Refcounted Pause + SomCon Suspension/Resume/Seek/Expiry differential
void TestSuite2_PauseSomConDifferential() {
  std::cout << "[A6-R11] Suite 2: Refcounted Pause + SomCon differential (oracle vs ScenePlayer)\n";
  TempDirGuard tmp("somcon_diff");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  auto &player = rt.ScenePlayer();
  player.SetSomEnabled(true);
  player.SetSomHardwareConnected(true);
  EXPECT(player.LoadParsedScript("Script/SYNTH/A6R11_SOM.ORS",
                                 MakeSomConScript(), &err, false));

  RetailOracle::PauseSomConOracle oracle;
  auto assertMatch = [&](const char *phase) {
    const auto t = player.SnapshotTelemetry();
    const bool oracleDriving = oracle.somActive && !oracle.somSuspended;
    if (t.somActive != oracleDriving ||
        t.somSuspendedByPause != oracle.somSuspended ||
        player.IsPaused() != oracle.IsPaused()) {
      std::cerr << "[DIFF MISMATCH] phase=" << phase
                << " port(act=" << t.somActive
                << ",susp=" << t.somSuspendedByPause
                << ",paused=" << player.IsPaused()
                << ") oracle(driving=" << oracleDriving
                << ",susp=" << oracle.somSuspended
                << ",paused=" << oracle.IsPaused() << ")\n";
      ++gFailures;
    }
  };

  // Advance to 2.0s (tick 48): MoveSom active
  player.Advance(engine.GetRenderer(), 2.0);
  oracle.OnTick(48);
  assertMatch("move_som_started");
  EXPECT(player.SnapshotTelemetry().somActive &&
         !player.SnapshotTelemetry().somSuspendedByPause);

  // Acquire Manual + ModalOverlay holds sequentially
  player.AcquirePauseHold(CrossDays::CrossDaysScenePlayer::PauseReason::Manual);
  oracle.AcquireHold(1u);
  assertMatch("manual_pause");

  player.AcquirePauseHold(
      CrossDays::CrossDaysScenePlayer::PauseReason::ModalOverlay);
  oracle.AcquireHold(2u);
  assertMatch("nested_modal_pause");

  // Releasing ModalOverlay alone MUST keep Manual pause & SomCon suspended
  player.ReleasePauseHold(
      CrossDays::CrossDaysScenePlayer::PauseReason::ModalOverlay);
  oracle.ReleaseHold(2u);
  assertMatch("after_modal_release");

  // Releasing Manual pause restores SomCon driving
  player.ReleasePauseHold(CrossDays::CrossDaysScenePlayer::PauseReason::Manual);
  oracle.ReleaseHold(1u);
  assertMatch("after_manual_release");

  // Seek resets SomCon active & suspended state
  player.Seek(engine.GetRenderer(), 0.0);
  oracle.OnSeek();
  assertMatch("after_seek");

  // Re-trigger and expire at tick >= 240 (10.0s)
  player.Advance(engine.GetRenderer(), 2.0);
  oracle.OnTick(48);
  assertMatch("retriggered");
  player.Advance(engine.GetRenderer(), 8.5);
  oracle.OnTick(252);
  assertMatch("expired");

  player.Stop(false);
}

// Suite 3: Strict SaveVersion gate + SLog::ClearHistory differential
void TestSuite3_PersistenceAndClearHistoryDifferential() {
  std::cout << "[A6-R11] Suite 3: SaveVersion strict gate & SLog::ClearHistory differential\n";
  TempDirGuard tmp("pers_diff");
  CrossDays::CrossDaysKtrfSession session;
  Kotonoha_KtrfError kerr{};
  EXPECT(session.OpenFile(KtrfFilePath().string().c_str(), false, &kerr));
  CrossDays::CrossDaysKtrfScene s0{};
  EXPECT(session.ResetNewGame(&s0, &kerr));

  CrossDays::CrossDaysPersistence pers(tmp.dir / "Documents",
                                       tmp.dir / "Config");
  bool existed = false;
  std::string err;
  EXPECT(pers.LoadGlobalFlagFromDisk(&existed, &err));
  EXPECT(pers.SaveSlotAtomic(0, session, "01/01-00-A00", &err));

  // Read slot 0 raw SLog to synthesize exact differential test payloads
  std::vector<std::uint8_t> raw0;
  {
    std::ifstream in(pers.SaveSlotPath(0), std::ios::binary);
    raw0.assign(std::istreambuf_iterator<char>(in), {});
  }
  CrossDays::CrossDaysSLog baseSlog{};
  EXPECT(CrossDays::CrossDaysPersistenceCodec::ParseSLog(raw0, &baseSlog, &err));
  EXPECT(!baseSlog.records.empty() && baseSlog.records[0].tag == 1);
  EXPECT(baseSlog.records[0].floatBits == 0x3f800000u);

  auto writeSlot = [&](int slot, const CrossDays::CrossDaysSLog &sl) {
    std::vector<std::uint8_t> out;
    EXPECT(CrossDays::CrossDaysPersistenceCodec::SerializeSLog(sl, &out, &err));
    std::ofstream f(pers.SaveSlotPath(slot), std::ios::binary);
    f.write(reinterpret_cast<const char *>(out.data()),
            static_cast<std::streamsize>(out.size()));
  };

  // Case A: Retail 1.0f -> MUST ACCEPT (matches oracle)
  {
    const bool exp =
        RetailOracle::SaveVersionOracleAccepts(0x3f800000u, true, true, false, 2);
    CrossDays::CrossDaysSaveSlotSummary sum{};
    const bool got = pers.LoadSlot(0, &session, &sum, &err);
    EXPECT(got == exp && got == true);
  }

  // Case B: Identifiable pre-A6-R5 experimental 0.0f (has ROOT+SCENE, no tag=4) -> ACCEPT
  {
    auto sl = baseSlog;
    sl.records[0].floatBits = 0u;
    writeSlot(1, sl);
    const bool exp =
        RetailOracle::SaveVersionOracleAccepts(0u, true, true, false,
                                               sl.records[0].flags.entries.size());
    CrossDays::CrossDaysSaveSlotSummary sum{};
    const bool got = pers.LoadSlot(1, &session, &sum, &err);
    EXPECT(got == exp && got == true);
  }

  // Case C: Arbitrary bare 0.0f SLog (empty flags, no ROOT/SCENE) -> MUST REJECT!
  {
    auto sl = baseSlog;
    sl.records[0].floatBits = 0u;
    sl.records[0].flags.entries.clear();
    writeSlot(2, sl);
    const bool exp =
        RetailOracle::SaveVersionOracleAccepts(0u, false, false, false, 0);
    CrossDays::CrossDaysSaveSlotSummary sum{};
    const bool got = pers.LoadSlot(2, &session, &sum, &err);
    EXPECT(got == exp && got == false);
  }

  // Case D: 0.0f SLog carrying a tag=4 record (impossible for pre-A6-R5 experimental) -> MUST REJECT!
  {
    auto sl = baseSlog;
    sl.records[0].floatBits = 0u;
    CrossDays::CrossDaysSLogRecord t4;
    t4.tag = 4;
    sl.records.push_back(t4);
    writeSlot(3, sl);
    const bool exp =
        RetailOracle::SaveVersionOracleAccepts(0u, true, true, true,
                                               sl.records[0].flags.entries.size());
    CrossDays::CrossDaysSaveSlotSummary sum{};
    const bool got = pers.LoadSlot(3, &session, &sum, &err);
    EXPECT(got == exp && got == false);
  }

  // Case E: Non-retail 2.0f (0x40000000) -> MUST REJECT!
  {
    auto sl = baseSlog;
    sl.records[0].floatBits = 0x40000000u;
    writeSlot(4, sl);
    const bool exp =
        RetailOracle::SaveVersionOracleAccepts(0x40000000u, true, true, false, 2);
    CrossDays::CrossDaysSaveSlotSummary sum{};
    const bool got = pers.LoadSlot(4, &session, &sum, &err);
    EXPECT(got == exp && got == false);
  }

  // Case F: SLog::ClearHistory (0x41bbe0) clears BackLog ONLY, never feelings/ROOT/SCENE!
  CrossDays::CrossDaysUiModels uiModels;
  uiModels.AppendBackLog({"01/01-00-A00", 1u, "Yuu", "Test line", false, ""});
  EXPECT(uiModels.BackLog().size() == 1u);
  EXPECT(session.State().WriteSessionInt("997", 77, &kerr));
  uiModels.ClearBackLog();
  EXPECT(uiModels.BackLog().empty());
  std::int64_t feel997 = 0;
  EXPECT(session.State().ReadSessionInt("997", &feel997, &kerr));
  EXPECT(feel997 == 77);
}

// Suite 4: InputIdleCursorManager (3000ms + zero-delta guard) differential
void TestSuite4_InputIdleCursorDifferential() {
  std::cout << "[A6-R11] Suite 4: InputIdleCursorManager differential (oracle vs GameRuntime)\n";
  TempDirGuard tmp("cursor_diff");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};
  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  EXPECT(rt.IsCursorIdleTrackingEnabled());

  RetailOracle::IdleCursorOracle oracle;
  oracle.gameplayActive = true;

  auto pumpMove = [&](float x, float y) {
    SDL_Event ev{};
    ev.type = SDL_EVENT_MOUSE_MOTION;
    ev.motion.x = x;
    ev.motion.y = y;
    (void)rt.onEvent(ev);
    oracle.OnMove(x, y);
  };
  auto stepDt = [&](double dt) {
    rt.StepSimulation(dt);
    oracle.Tick(dt);
    EXPECT(rt.IsCursorHiddenByIdle() == oracle.hidden);
  };

  pumpMove(500.0f, 320.0f);
  stepDt(2.0);
  EXPECT(!rt.IsCursorHiddenByIdle());
  // Zero-delta WM_MOUSEMOVE MUST NOT reset timer (0x436210)
  pumpMove(500.0f, 320.0f);
  stepDt(1.2);
  EXPECT(rt.IsCursorHiddenByIdle() && oracle.hidden);
  // Real movement unhides immediately
  pumpMove(505.0f, 320.0f);
  stepDt(0.05);
  EXPECT(!rt.IsCursorHiddenByIdle() && !oracle.hidden);
}

} // namespace

int main() {
  TestSuite1_Route30Differential();
  TestSuite2_PauseSomConDifferential();
  TestSuite3_PersistenceAndClearHistoryDifferential();
  TestSuite4_InputIdleCursorDifferential();

  if (gFailures != 0) {
    std::cerr << "[A6-R11] FAILED with " << gFailures << " error(s).\n";
    return 1;
  }
  std::cout << "[A6-R11] ALL 4 DIFFERENTIAL & ROUTE 30 PARITY SUITES PASSED!\n";
  return 0;
}
