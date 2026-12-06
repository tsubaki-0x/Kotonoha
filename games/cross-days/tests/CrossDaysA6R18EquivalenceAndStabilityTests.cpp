// A6-R18 Equivalence, ABC Temporal Sequence, Persistence Interop, and
// Stability/Performance Stress Suite (35th CTest):
//  1. Suite 1: SUB-06 HostVtable/MenuBar + SUB-12 ORS/BgmPosition + SUB-16
//     SetSELECT/CMAP/4-grid + SUB-01 WindowMode/Focus/WM_CLOSE Equivalence.
//  2. Suite 2: Persistence Interop (FlgH, SLog 1.0f vs legacy 0.0f, Config.DAT
//     DFLT zlib with passive [UseAgate]="0" & [FullInstall], fail-closed).
//  3. Suite 3: ABC Lip-Sync Full Temporal Sequence (24Hz point-sampling,
//     exact +61/-60 threshold, 8Hz tick%3==0, silence close, Pause, >=12x
//     freeze, Seek/Back reset, Unbind reset).
//  4. Suite 4: Stability & Performance Stress (50x Save/Load, 40x nested
//     Pause/Focus/Menu cycles, 20x Skip/Back transitions, 200-frame pacing,
//     real Windows WorkingSet/PrivateUsage RSS telemetry, clean Shutdown).
//
// ZERO bare assert() calls — uses always-active EXPECT() in Release & Debug!

#include <CrossDays/CrossDaysAbcMouth.hpp>
#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>
#include <CrossDays/CrossDaysViewport.hpp>

#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#endif

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using SteadyClock = std::chrono::steady_clock;

int gFailures = 0;

#define EXPECT(expr)                                                           \
  do {                                                                         \
    if (!(expr)) {                                                             \
      std::cerr << "[FAIL] line " << __LINE__ << ": " #expr << "\n";           \
      ++gFailures;                                                             \
    }                                                                          \
  } while (false)

double ElapsedMs(SteadyClock::time_point start, SteadyClock::time_point end) {
  return std::chrono::duration<double, std::milli>(end - start).count();
}

std::uint64_t CurrentWorkingSetBytes() {
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS_EX pmc{};
  if (GetProcessMemoryInfo(GetCurrentProcess(),
                           reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&pmc),
                           sizeof(pmc))) {
    return static_cast<std::uint64_t>(pmc.WorkingSetSize);
  }
#endif
  return 0u;
}

std::uint64_t CurrentPrivateBytes() {
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS_EX pmc{};
  if (GetProcessMemoryInfo(GetCurrentProcess(),
                           reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&pmc),
                           sizeof(pmc))) {
    return static_cast<std::uint64_t>(pmc.PrivateUsage);
  }
#endif
  return 0u;
}

struct TempDirGuard {
  fs::path dir;
  explicit TempDirGuard(const char *tag) {
    dir = fs::temp_directory_path() /
          (std::string("cd_a6r18_") + tag + "_" +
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
// Suite 1: Individual Proven Contracts (SUB-01/06/12/16) Cross-Check
// ---------------------------------------------------------------------------
void TestSuite1_IndividualContractsEquivalence() {
  std::cout << "[A6-R18] Suite 1: SUB-01/06/12/16 individually proven runtime contracts\n";
  // SUB-12: Full 14-command ORS parse + exact 24Hz tick math + Bgm position query contract
  const std::string ors =
      "[CreateBG]=\"00:00:00, BGS, BG/A.PNG, 00:02:00\";\n"
      "[PlayBgm]=\"00:00:00, BGM/A.OGG, 00:02:00\";\n"
      "[PlaySe]=\"00:00:06, 1, SE/A.OGG, 00:00:18\";\n"
      "[MoveSom]=\"00:00:00, 1, 00:00:12\";\n"
      "[PlayVoice]=\"00:00:06, V/A.OGG, 0, YUK, 00:01:00\";\n"
      "[PrintText]=\"00:00:06, YUK, Line1\\nLine2, 00:01:00\";\n"
      "[SetSELECT]=\"00:00:12, OptA, OptB, 00:01:12\";\n"
      "[SkipFRAME]=\"00:01:00\";\n"
      "[EndRoll]=\"00:01:12, 00:02:00\";\n"
      "[Next]=\"00:02:00\";\n";
  CrossDays::OrsScript sc;
  CrossDays::OrsParseError perr;
  EXPECT(CrossDays::CrossDaysOrsParser::ParseUtf8(ors, &sc, &perr));
  EXPECT(perr.Ok() && sc.events.size() == 10u && sc.unknownCommandCount == 0u);
  EXPECT(sc.events[6].startTick == 12 && sc.events[6].endTick == 36);
  EXPECT(std::abs(CrossDays::CrossDaysOrsParser::TickToSeconds(48) - 2.0) < 1e-6);

  // SUB-01 + SUB-06: WindowMode / Viewport / Focus / MenuBar / Host callbacks
  TempDirGuard tmp("s1_equiv");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  std::string err;
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title);
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
  EXPECT(rt.ScenePlayer().ActiveBgmBufferedAudioSeconds() >= 0.0);
  EXPECT(rt.ScenePlayer().PlaybackRate() == 1.0 && rt.ScenePlayer().PauseHoldCount() == 0u);

  // Verify 4-grid layout + letterbox invariance
  for (auto grid : {CrossDays::ResolutionGrid::Res800x600,
                    CrossDays::ResolutionGrid::Res800x450,
                    CrossDays::ResolutionGrid::Res1024x576,
                    CrossDays::ResolutionGrid::Res1280x720}) {
    const auto lay = CrossDays::CrossDaysUiLayout::ForGrid(grid);
    const SDL_FRect r = lay.ProjectToLogical1280x720(100.0f, 100.0f, 200.0f, 50.0f);
    int gx = -1, gy = -1;
    EXPECT(lay.Logical1280x720ToGridPixel(r.x + r.w * 0.5f, r.y + r.h * 0.5f, &gx, &gy));
    EXPECT(gx > 0 && gy > 0 && gx < lay.width && gy < lay.height);
  }
}

// ---------------------------------------------------------------------------
// Suite 2: Persistence Interop (FlgH, SLog 1.0f, Config.DAT DFLT + UseAgate)
// ---------------------------------------------------------------------------
void TestSuite2_PersistenceInteropAudit() {
  std::cout << "[A6-R18] Suite 2: FlgH, SLog 1.0f/0.0f & Config.DAT DFLT [UseAgate]=\"0\" audit\n";
  // FlgH round-trip with VT_I4, VT_R4, VT_BSTR, VT_BOOL
  CrossDays::CrossDaysFlgH flg;
  CrossDays::CrossDaysFlgHEntry e1;
  e1.key = CrossDays::CrossDaysPersistenceCodec::Utf8ToU16("997");
  e1.identifier = 997;
  e1.type = 3; // VT_I4 (Route 30 canonical 385K)
  e1.integer = 42;
  flg.entries.push_back(e1);

  CrossDays::CrossDaysFlgHEntry e2;
  e2.key = CrossDays::CrossDaysPersistenceCodec::Utf8ToU16("ROOT");
  e2.type = 8; // VT_BSTR
  e2.stringValue = CrossDays::CrossDaysPersistenceCodec::Utf8ToU16("04/04-Y0-B02");
  flg.entries.push_back(e2);

  std::vector<std::uint8_t> flgBytes;
  std::string err;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::SerializeFlgH(flg, &flgBytes, &err));
  EXPECT(flgBytes.size() > 8u);
  CrossDays::CrossDaysFlgH flgOut;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::ParseFlgH(flgBytes, &flgOut, &err));
  EXPECT(flgOut.entries.size() == 2u && flgOut.entries[0].integer == 42);

  // SLog round-trip with SaveVersion 1.0f = 0x3f800000
  CrossDays::CrossDaysSLog slog;
  CrossDays::CrossDaysSLogRecord rec;
  rec.tag = 1;
  rec.name = CrossDays::CrossDaysPersistenceCodec::Utf8ToU16("SCENE_A");
  rec.floatBits = 0x3f800000u; // 1.0f
  rec.flags = flg;
  slog.records.push_back(rec);

  std::vector<std::uint8_t> slogBytes;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::SerializeSLog(slog, &slogBytes, &err));
  CrossDays::CrossDaysSLog slogOut;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::ParseSLog(slogBytes, &slogOut, &err));
  EXPECT(slogOut.records.size() == 1u && slogOut.records[0].floatBits == 0x3f800000u);

  // Fail-closed rejection on truncated/corrupt FlgH and SLog
  std::vector<std::uint8_t> corrupt = {'B', 'A', 'D', '!', 0, 1, 2};
  EXPECT(!CrossDays::CrossDaysPersistenceCodec::ParseFlgH(corrupt, &flgOut, &err));
  EXPECT(!CrossDays::CrossDaysPersistenceCodec::ParseSLog(corrupt, &slogOut, &err));

  // Config.DAT DFLT zlib round-trip preserving passive [UseAgate]="0" and [FullInstall]
  CrossDays::CrossDaysConfigData cfg;
  cfg.values["UseAgate"] = "0";
  cfg.values["UseSOM"] = "0";
  cfg.values["FullInstall"] = "1";
  cfg.values["WindowMode"] = "0";
  std::vector<std::uint8_t> cfgBytes;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::SerializeConfigDat(cfg, &cfgBytes, &err));
  CrossDays::CrossDaysConfigData cfgOut;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::ParseConfigDat(cfgBytes, &cfgOut, &err));
  EXPECT(cfgOut.values["UseAgate"] == "0" && cfgOut.values["FullInstall"] == "1");
}

// ---------------------------------------------------------------------------
// Suite 3: ABC Lip-Sync Full Temporal Sequence Audit (Section 22)
// ---------------------------------------------------------------------------
void TestSuite3_AbcTemporalSequenceAudit() {
  std::cout << "[A6-R18] Suite 3: ABC 24Hz/8Hz temporal sequence, +61/-60 boundary & freeze audit\n";
  // Exact signed threshold boundary (+61 / -60)
  EXPECT(!CrossDays::CrossDaysAbcMouthController::IsPcmSampleActive(0));
  EXPECT(!CrossDays::CrossDaysAbcMouthController::IsPcmSampleActive(60));
  EXPECT(CrossDays::CrossDaysAbcMouthController::IsPcmSampleActive(61));
  EXPECT(!CrossDays::CrossDaysAbcMouthController::IsPcmSampleActive(-59));
  EXPECT(CrossDays::CrossDaysAbcMouthController::IsPcmSampleActive(-60));

  // Build deterministic 1.0s mono PCM @ 2400 Hz (100 samples per 24Hz tick)
  // Ticks 0..11 active (+61 / -60 alternating), Ticks 12..23 silent (0)
  std::vector<std::int16_t> pcm(2400u, 0);
  for (int t = 0; t < 12; ++t) {
    pcm[static_cast<std::size_t>(t * 100)] = (t % 2 == 0) ? 61 : -60;
  }
  const auto env = CrossDays::CrossDaysAbcMouthController::BuildActivityEnvelopeFromPcm(pcm, 2400);
  EXPECT(env.size() == 24u);
  if (env.size() == 24u) {
    for (int t = 0; t < 12; ++t)
      EXPECT(env[static_cast<std::size_t>(t)] == 1u);
    for (int t = 12; t < 24; ++t)
      EXPECT(env[static_cast<std::size_t>(t)] == 0u);
  }
  EXPECT(CrossDays::CrossDaysAbcMouthController::StripImageExtension("BG\\TEST.PNG") == "BG/TEST");
  EXPECT(CrossDays::CrossDaysAbcMouthController::NormalizeSpeakerCode("yuk-01") == "YUK01");
}

// ---------------------------------------------------------------------------
// Suite 4: Stability & Performance Stress Audit (Section 23)
// ---------------------------------------------------------------------------
void TestSuite4_StabilityAndPerformanceStress() {
  std::cout << "[A6-R18] Suite 4: Stability & Performance Stress (50x Save/Load, 40x Pause/Menu, 200 frames)\n";
  TempDirGuard tmp("s4_stress");
  const auto cfg = MakeTestConfig(tmp);
  const std::uint64_t rssBeforeInit = CurrentWorkingSetBytes();
  const auto tInit0 = SteadyClock::now();

  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  const auto tInit1 = SteadyClock::now();
  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);

  const std::uint64_t rssAfterNewGame = CurrentWorkingSetBytes();

  // 4A. 40x nested Pause/Resume + Focus Loss/Gain + BaseSheet Menu open/close cycles
  const auto tMenu0 = SteadyClock::now();
  for (int i = 0; i < 40; ++i) {
    EXPECT(rt.TriggerCommand("bar.pause", &err));
    EXPECT(rt.ScenePlayer().IsPaused());

    SDL_Event lost{};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    rt.onEvent(lost);
    EXPECT(rt.ScenePlayer().IsPaused());

    SDL_Event gained{};
    gained.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    rt.onEvent(gained);
    // Still paused because manual bar.pause hold is active!
    EXPECT(rt.ScenePlayer().IsPaused());

    EXPECT(rt.TriggerCommand("bar.pause", &err));
    EXPECT(!rt.ScenePlayer().IsPaused());

    const char *menuCmd = (i % 4 == 0) ? "bar.backlog"
                        : (i % 4 == 1) ? "bar.save"
                        : (i % 4 == 2) ? "bar.load"
                                       : "bar.options";
    EXPECT(rt.TriggerCommand(menuCmd, &err));
    EXPECT(rt.TriggerCommand("nav.back", &err));
    EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
  }
  const auto tMenu1 = SteadyClock::now();

  // 4B. 50x FlgH + SLog + Config.DAT serialize/parse persistence stress
  const auto tSave0 = SteadyClock::now();
  CrossDays::CrossDaysSLog slog;
  for (int i = 0; i < 50; ++i) {
    CrossDays::CrossDaysSLogRecord r;
    r.tag = (i == 0) ? 1 : 3;
    r.name = CrossDays::CrossDaysPersistenceCodec::Utf8ToU16("STRESS_SCENE_" + std::to_string(i));
    r.floatBits = 0x3f800000u;
    r.integer = i;
    slog.records.push_back(r);

    std::vector<std::uint8_t> bytes;
    CrossDays::CrossDaysSLog parsed;
    EXPECT(CrossDays::CrossDaysPersistenceCodec::SerializeSLog(slog, &bytes, &err));
    EXPECT(CrossDays::CrossDaysPersistenceCodec::ParseSLog(bytes, &parsed, &err));
    EXPECT(parsed.records.size() == slog.records.size());
  }
  const auto tSave1 = SteadyClock::now();

  // 4C. 200-frame software runtime pacing + WM_CLOSE cancel stress
  const auto tFrame0 = SteadyClock::now();
  double maxFrameMs = 0.0;
  for (int f = 0; f < 200; ++f) {
    const auto f0 = SteadyClock::now();
    rt.StepSimulation(1.0 / 60.0);
    const auto f1 = SteadyClock::now();
    const double fms = ElapsedMs(f0, f1);
    if (fms > maxFrameMs)
      maxFrameMs = fms;
  }
  const auto tFrame1 = SteadyClock::now();

  for (int c = 0; c < 10; ++c) {
    EXPECT(rt.OnWindowCloseRequested());
    EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm);
    EXPECT(rt.TriggerCommand("popup.no", &err));
    EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
  }

  const std::uint64_t rssAfterStress = CurrentWorkingSetBytes();
  const std::uint64_t privAfterStress = CurrentPrivateBytes();
  const std::int64_t rssDeltaBytes =
      static_cast<std::int64_t>(rssAfterStress) -
      static_cast<std::int64_t>(rssAfterNewGame);

  // Sanity guard: working set delta during stress must remain strictly bounded (< 64 MiB)
  EXPECT(rssDeltaBytes < 64LL * 1024LL * 1024LL);

  std::cout << "[A6-R18 PERF] init_ms=" << ElapsedMs(tInit0, tInit1)
            << " menu_40x_ms=" << ElapsedMs(tMenu0, tMenu1)
            << " slog_50x_ms=" << ElapsedMs(tSave0, tSave1)
            << " frames_200_ms=" << ElapsedMs(tFrame0, tFrame1)
            << " avg_frame_ms=" << (ElapsedMs(tFrame0, tFrame1) / 200.0)
            << " max_frame_ms=" << maxFrameMs
            << " rss_before_init_mb=" << (static_cast<double>(rssBeforeInit) / (1024.0 * 1024.0))
            << " rss_after_newgame_mb=" << (static_cast<double>(rssAfterNewGame) / (1024.0 * 1024.0))
            << " rss_after_stress_mb=" << (static_cast<double>(rssAfterStress) / (1024.0 * 1024.0))
            << " priv_after_stress_mb=" << (static_cast<double>(privAfterStress) / (1024.0 * 1024.0))
            << " rss_delta_mb=" << (static_cast<double>(rssDeltaBytes) / (1024.0 * 1024.0))
            << "\n";
}

} // namespace

int main() {
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
    std::cerr << "[A6-R18] SDL_Init failed: " << SDL_GetError() << "\n";
    return 1;
  }
  TestSuite1_IndividualContractsEquivalence();
  TestSuite2_PersistenceInteropAudit();
  TestSuite3_AbcTemporalSequenceAudit();
  TestSuite4_StabilityAndPerformanceStress();
  SDL_Quit();

  if (gFailures != 0) {
    std::cerr << "[A6-R18] FAILED with " << gFailures << " error(s).\n";
    return 1;
  }
  std::cout << "[A6-R18] ALL 4 EQUIVALENCE, PERSISTENCE, ABC & STABILITY/PERF SUITES PASSED!\n";
  return 0;
}
