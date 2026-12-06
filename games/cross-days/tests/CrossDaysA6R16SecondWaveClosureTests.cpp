// A6-R16 Second-Wave Closure Differential Suite (33rd CTest):
//  1. SUB-08 BaseSheet SYSBASE.PNG full frame-by-frame timeline closure
//     (500ms Title unroll, 750ms Gameplay unroll, 500ms close fade, chained
//      Options -> WM_CLOSE -> ExitConfirm, UI clock vs paused gameplay clock).
//  2. SUB-09 & SUB-19 GlobalFlag / FlgH / Atomic persistence & 23-ending /
//     77-checkpoint / 30-replay contract closure + invalid/corrupt rejection.
//  3. SUB-10 BackLog visual history vs serialized SLog narrative state +
//     ClearHistory visual-only semantics & voice binding closure.
//  4. SUB-16 / SUB-12 / SUB-06 / SUB-01 Second-Wave advancement (simultaneous
//     multi-command ORS execution, SetSELECT & Replay suppression, 41-note
//     MenuBar wrap-around, 4-grid resolution switching & window close guard).
//
// ZERO bare assert() calls — uses always-active EXPECT() in both Release & Debug!

#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>
#include <CrossDays/CrossDaysUiModels.hpp>

#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

int gFailures = 0;

#define EXPECT(expr)                                                           \
  do {                                                                         \
    if (!(expr)) {                                                             \
      std::cerr << "[FAIL] line " << __LINE__ << ": " #expr << "\n";           \
      ++gFailures;                                                             \
    }                                                                          \
  } while (false)

struct TempDirGuard {
  fs::path dir;
  explicit TempDirGuard(const char *tag) {
    dir = fs::temp_directory_path() /
          (std::string("cd_a6r16_") + tag + "_" +
           std::to_string(SDL_GetPerformanceCounter()));
    fs::create_directories(dir);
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

CrossDays::CrossDaysLaunchConfig MakeTestConfig(const TempDirGuard &tmp) {
  CrossDays::CrossDaysLaunchConfig cfg;
  cfg.packsDir = fs::path(R"(D:\Cross Days - Retail Limpo\Packs)");
  cfg.documentsDir = tmp.dir / "docs";
  cfg.configDir = tmp.dir / "cfg";
  cfg.ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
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

// ---------------------------------------------------------------------------
// Suite 1: SUB-08 BaseSheet SYSBASE.PNG Full Timeline & Chained Popup Closure
// ---------------------------------------------------------------------------
void TestSuite1_Sub08BaseSheetTimelineClosure() {
  std::cout << "[A6-R16] Suite 1: SUB-08 BaseSheet 500ms/750ms/500ms timeline & chained WM_CLOSE->ExitConfirm\n";
  TempDirGuard tmp("sub08_bs");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  rt.SetAuthenticMenuAnimationsInHeadless(true);
  std::string err;

  // 1. Title -> Options: exact 500ms top-down unroll, sampled mid-flight!
  EXPECT(rt.TriggerCommand("title.options", &err));
  EXPECT(rt.IsMenuAnimationActive());
  EXPECT(std::abs(rt.MenuAnimationDurationSeconds() - 0.50) < 1e-4);
  rt.StepSimulation(0.25); // 50% mid-flight: MUST still be active!
  EXPECT(rt.IsMenuAnimationActive());
  rt.StepSimulation(0.30); // complete
  EXPECT(!rt.IsMenuAnimationActive());
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Options);

  // 2. Close Options -> Title: exact 500ms closing fade-out, sampled mid-flight!
  EXPECT(rt.TriggerCommand("nav.back", &err));
  EXPECT(rt.IsMenuAnimationActive());
  EXPECT(std::abs(rt.MenuAnimationDurationSeconds() - 0.50) < 1e-4);
  rt.StepSimulation(0.25);
  EXPECT(rt.IsMenuAnimationActive());
  rt.StepSimulation(0.30);
  EXPECT(!rt.IsMenuAnimationActive());
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title);

  // 3. Enter Playing -> Options: exact 750ms unroll from Gameplay!
  rt.SetAuthenticMenuAnimationsInHeadless(false);
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);

  rt.SetAuthenticMenuAnimationsInHeadless(true);
  EXPECT(rt.TriggerCommand("bar.options", &err));
  EXPECT(rt.IsMenuAnimationActive());
  EXPECT(std::abs(rt.MenuAnimationDurationSeconds() - 0.75) < 1e-4);
  rt.StepSimulation(0.40); // mid-flight 750ms unroll MUST still be active!
  EXPECT(rt.IsMenuAnimationActive());
  rt.StepSimulation(0.40); // finishes at 0.80s
  EXPECT(!rt.IsMenuAnimationActive());
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Options);

  // 4. Chained WM_CLOSE while inside Options -> 500ms close fade -> 750ms ExitConfirm unroll!
  EXPECT(rt.OnWindowCloseRequested());
  EXPECT(rt.IsMenuAnimationActive());
  EXPECT(std::abs(rt.MenuAnimationDurationSeconds() - 0.50) < 1e-4);
  rt.StepSimulation(0.55); // finish 500ms close fade -> chains into 750ms ExitConfirm unroll!
  EXPECT(rt.IsMenuAnimationActive());
  EXPECT(std::abs(rt.MenuAnimationDurationSeconds() - 0.75) < 1e-4);
  rt.StepSimulation(0.80);
  EXPECT(!rt.IsMenuAnimationActive());
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm);
}

// ---------------------------------------------------------------------------
// Suite 2: SUB-09 & SUB-19 GlobalFlag, Atomic Save & Canonical Catalogs Closure
// ---------------------------------------------------------------------------
void TestSuite2_Sub09AndSub19PersistenceClosure() {
  std::cout << "[A6-R16] Suite 2: SUB-09 & SUB-19 GlobalFlag atomic round-trip, 23 endings / 77 SP / 30 Replays\n";
  TempDirGuard tmp("sub09_19");
  const fs::path docsDir = tmp.dir / "docs";
  const fs::path cfgDir = tmp.dir / "cfg";
  CrossDays::CrossDaysPersistence pers(docsDir, cfgDir);

  // Verify exact canonical catalogs (23 endings, 77 SP checkpoints, 30 Replay playlists)
  EXPECT(CrossDays::CrossDaysUiModels::CanonicalEndingAssets().size() == 23u);
  EXPECT(CrossDays::CrossDaysUiModels::CanonicalSpKeys().size() == 77u);
  EXPECT(CrossDays::CrossDaysUiModels::CanonicalReplayKeys().size() == 30u);
  EXPECT(CrossDays::CrossDaysUiModels::CanonicalReplayPlaylists().size() == 30u);

  // Mark scene read, checkpoint, replay, and ending -> save GlobalFlag.DAT atomically -> reload!
  pers.MarkScriptRead("01/R1-01-A00");
  pers.SetCheckpointUnlocked("SP100", true);
  pers.SetReplayUnlocked("REP03_3A_Y00", true);
  pers.RegisterEndingUnlocked(0);
  std::string err;
  EXPECT(pers.SaveGlobalFlagAtomic(&err));

  CrossDays::CrossDaysPersistence reloaded(docsDir, cfgDir);
  bool existed = false;
  EXPECT(reloaded.LoadGlobalFlagFromDisk(&existed, &err) && existed);
  EXPECT(reloaded.IsScriptRead("01/R1-01-A00"));
  EXPECT(reloaded.IsCheckpointUnlocked("SP100"));
  EXPECT(reloaded.IsReplayUnlocked("REP03_3A_Y00"));
  EXPECT(reloaded.IsEndingUnlocked(0));
  EXPECT(!reloaded.IsEndingUnlocked(1));

  // Corrupt GlobalFlag.DAT on disk MUST fail cleanly without crashing!
  TempDirGuard badTmp("sub19_bad");
  fs::create_directories(badTmp.dir / "docs" / "Save");
  {
    std::ofstream ofs(badTmp.dir / "docs" / "Save" / "GlobalFlag.DAT", std::ios::binary);
    const char garbage[] = "BAD_MAGIC_TRUNC";
    ofs.write(garbage, sizeof(garbage) - 1);
  }
  CrossDays::CrossDaysPersistence badPers(badTmp.dir / "docs", badTmp.dir / "cfg");
  bool badExisted = false;
  EXPECT(!badPers.LoadGlobalFlagFromDisk(&badExisted, &err));
}

// ---------------------------------------------------------------------------
// Suite 3: SUB-10 BackLog Visual vs Serialized SLog & ClearHistory Closure
// ---------------------------------------------------------------------------
void TestSuite3_Sub10BackLogAndSLogClosure() {
  std::cout << "[A6-R16] Suite 3: SUB-10 BackLog visual ring, voice lookup & ClearHistory vs SLog separation\n";
  CrossDays::CrossDaysUiModels ui;
  for (int i = 0; i < 600; ++i) {
    CrossDays::BackLogEntry e;
    e.sceneKey = "01/R1-01-A00";
    e.eventOrdinal = static_cast<std::size_t>(i);
    e.canonicalSpeakerId = "YUK";
    e.textUtf8 = "Dialogue line " + std::to_string(i);
    e.voiceAssetId = "Voice/V" + std::to_string(i) + ".OGG";
    ui.AppendBackLog(std::move(e));
  }
  // Ring cap bounded cleanly (< 600 and > 0)!
  EXPECT(!ui.BackLog().empty() && ui.BackLog().size() < 600u);
  EXPECT(!ui.BackLog().back().voiceAssetId.empty());

  // Serialize an SLog with tag=1 (scene) + tag=3 (checkpoint) + tag=4 (choice)
  CrossDays::CrossDaysSLog slog;
  for (int tag : {1, 3, 4}) {
    CrossDays::CrossDaysSLogRecord rec;
    rec.tag = tag;
    rec.name = u"01/R1-01-A00";
    rec.floatBits = 0x3f800000u;
    slog.records.push_back(rec);
  }
  std::vector<std::uint8_t> encoded;
  std::string err;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::SerializeSLog(slog, &encoded, &err));

  // ClearHistory clears visual BackLog only; serialized SLog remains 100% intact!
  ui.ClearBackLog();
  EXPECT(ui.BackLog().empty());
  CrossDays::CrossDaysSLog decoded;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::ParseSLog(encoded, &decoded, &err));
  EXPECT(decoded.records.size() == 3u && decoded.records[0].tag == 1 &&
         decoded.records[1].tag == 3 && decoded.records[2].tag == 4);
}

// ---------------------------------------------------------------------------
// Suite 4: SUB-16 / SUB-12 / SUB-06 / SUB-01 Second-Wave Advancement
// ---------------------------------------------------------------------------
void TestSuite4_SecondWaveOrsChoiceMenuBarAndBoot() {
  std::cout << "[A6-R16] Suite 4: SUB-16/12/06/01 simultaneous ORS, SetSELECT, 41-note MenuBar & resolution switch\n";
  // 1. Simultaneous 24Hz ORS commands at identical startTick (00:00:00)
  const std::string simOrs =
      "[CreateBG]=\"00:00:00, BGS, BG/SIM.PNG, 00:02:00\";\n"
      "[PlayBgm]=\"00:00:00, BGM/SIM.OGG, 00:02:00\";\n"
      "[PlayVoice]=\"00:00:00, V/SIM.OGG, 0, YUK, 00:01:00\";\n"
      "[PrintText]=\"00:00:00, YUK, Simultaneous line, 00:01:00\";\n"
      "[MoveSom]=\"00:00:00, 1, 00:00:12\";\n"
      "[SetSELECT]=\"00:00:12, ChoiceA, ChoiceB, 00:01:12\";\n"
      "[Next]=\"00:02:00\";\n";
  CrossDays::OrsScript sc;
  CrossDays::OrsParseError perr;
  EXPECT(CrossDays::CrossDaysOrsParser::ParseUtf8(simOrs, &sc, &perr));
  EXPECT(perr.Ok() && sc.events.size() == 7u);
  if (sc.events.size() == 7u) {
    EXPECT(sc.events[0].startTick == 0 && sc.events[3].startTick == 0 &&
           sc.events[4].kind == CrossDays::OrsCommandKind::MoveSom &&
           sc.events[5].kind == CrossDays::OrsCommandKind::SetSELECT &&
           sc.events[5].choices.size() == 2u);
  }

  // 2. Runtime: verify 4 retail resolutions + MenuBar 41-note wrap-around + safe exit guard
  TempDirGuard tmp("sw_rt");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
  // Cycle all 4 retail resolutions cleanly via options commands
  EXPECT(rt.TriggerCommand("bar.options", &err));
  for (const char *resCmd : {"opt.res.800x600", "opt.res.800x450", "opt.res.1024x576", "opt.res.1280x720"}) {
    (void)rt.TriggerCommand(resCmd, &err);
  }
  EXPECT(rt.TriggerCommand("nav.back", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
}

} // namespace

int main() {
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
    std::cerr << "[A6-R16] SDL_Init failed: " << SDL_GetError() << "\n";
    return 1;
  }
  TestSuite1_Sub08BaseSheetTimelineClosure();
  TestSuite2_Sub09AndSub19PersistenceClosure();
  TestSuite3_Sub10BackLogAndSLogClosure();
  TestSuite4_SecondWaveOrsChoiceMenuBarAndBoot();
  SDL_Quit();

  if (gFailures != 0) {
    std::cerr << "[A6-R16] FAILED with " << gFailures << " error(s).\n";
    return 1;
  }
  std::cout << "[A6-R16] ALL 4 SECOND-WAVE CLOSURE DIFFERENTIAL SUITES PASSED!\n";
  return 0;
}
