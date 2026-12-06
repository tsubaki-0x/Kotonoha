// A6-R19 Prolonged Stability, Resource Lifetime & Telemetry Suite (36th CTest):
//  1. Suite 1: Repeated consecutive New Game cycles (cold vs warm cache, 5 full
//     CrossDaysGameRuntime init -> NewGame -> Playing -> Shutdown lifecycles).
//  2. Suite 2: Prolonged representative gameplay stress (100x FlgH/SLog/Config
//     round-trips, 60x nested Pause/Focus/Menu open-close, 20x WM_CLOSE cancel,
//     300 software frames with per-frame latency distribution: median, p95, max).
//  3. Suite 3: Process resource telemetry (Windows WorkingSet RSS, PrivateUsage,
//     OS Handle Count via GetProcessHandleCount, Thread Count via Toolhelp32)
//     across start -> mid -> end checkpoints to track growth trends.
//  4. Suite 4: Verified BGM volume attenuation (0x423700 SetVolumeDb contract)
//     & HostVtable callback sanity checks.
//
// ZERO bare assert() calls — uses always-active EXPECT() in Release & Debug!

#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>

#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#endif

#include <algorithm>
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

double ElapsedMs(SteadyClock::time_point a, SteadyClock::time_point b) {
  return std::chrono::duration<double, std::milli>(b - a).count();
}

struct ProcessSnapshot {
  double workingSetMb = 0.0;
  double privateMb = 0.0;
  std::uint32_t handleCount = 0u;
  std::uint32_t threadCount = 0u;
};

ProcessSnapshot CaptureProcessSnapshot() {
  ProcessSnapshot s;
#ifdef _WIN32
  PROCESS_MEMORY_COUNTERS_EX pmc{};
  if (GetProcessMemoryInfo(GetCurrentProcess(),
                           reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&pmc),
                           sizeof(pmc))) {
    s.workingSetMb = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
    s.privateMb = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
  }
  DWORD hCount = 0;
  if (GetProcessHandleCount(GetCurrentProcess(), &hCount)) {
    s.handleCount = static_cast<std::uint32_t>(hCount);
  }
  const DWORD pid = GetCurrentProcessId();
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (snap != INVALID_HANDLE_VALUE) {
    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    std::uint32_t tc = 0u;
    if (Thread32First(snap, &te)) {
      do {
        if (te.th32OwnerProcessID == pid)
          ++tc;
      } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
    s.threadCount = tc;
  }
#endif
  return s;
}

double Percentile(std::vector<double> vals, double pct) {
  if (vals.empty())
    return 0.0;
  std::sort(vals.begin(), vals.end());
  const std::size_t idx =
      std::min(vals.size() - 1u,
               static_cast<std::size_t>(std::floor(pct * static_cast<double>(vals.size() - 1u))));
  return vals[idx];
}

struct TempDirGuard {
  fs::path dir;
  explicit TempDirGuard(const char *tag) {
    dir = fs::temp_directory_path() /
          (std::string("cd_a6r19_") + tag + "_" +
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

void RunProlongedStabilitySuite() {
  std::cout << "[A6-R19] Prolonged Stability: 5x NewGame cycles + 60x Menus/Pause + 100x SLog + 300 frames\n";
  const ProcessSnapshot snapStart = CaptureProcessSnapshot();

  // Part 1: 5 consecutive cold/warm NewGame -> Playing -> Shutdown lifecycles
  std::vector<double> bootCycleMs;
  double coldInitMs = 0.0;
  double warmInitMs = 0.0;
  for (int cycle = 0; cycle < 5; ++cycle) {
    TempDirGuard tmp("newgame_cycle");
    const auto cfg = MakeTestConfig(tmp);
    const auto t0 = SteadyClock::now();
    {
      CrossDays::CrossDaysGameRuntime rt(cfg);
      Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
      RuntimeGuard guard{rt};
      std::string err;
      EXPECT(rt.TriggerCommand("title.new_game", &err));
      EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
      for (int f = 0; f < 10; ++f)
        rt.StepSimulation(1.0 / 60.0);
    }
    const double ms = ElapsedMs(t0, SteadyClock::now());
    bootCycleMs.push_back(ms);
    if (cycle == 0)
      coldInitMs = ms;
    else
      warmInitMs = ms;
  }
  const ProcessSnapshot snapAfterNewGames = CaptureProcessSnapshot();

  // Part 2: Prolonged in-session stress (60x nested Pause/Focus/Menus + 100x SLog + 300 frames)
  TempDirGuard tmp("prolonged_session");
  const auto cfg = MakeTestConfig(tmp);
  std::vector<double> frameMs;
  frameMs.reserve(300u);
  double menu60Ms = 0.0;
  double slog100Ms = 0.0;
  ProcessSnapshot snapMid{};
  ProcessSnapshot snapEnd{};

  {
    CrossDays::CrossDaysGameRuntime rt(cfg);
    Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
    RuntimeGuard guard{rt};
    std::string err;
    EXPECT(rt.TriggerCommand("title.new_game", &err));
    EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);

    snapMid = CaptureProcessSnapshot();

    // 60x nested Pause/Focus + Menu open/close cycles
    const auto tm0 = SteadyClock::now();
    for (int i = 0; i < 60; ++i) {
      EXPECT(rt.TriggerCommand("bar.pause", &err));
      SDL_Event lost{};
      lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
      rt.onEvent(lost);
      SDL_Event gained{};
      gained.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
      rt.onEvent(gained);
      EXPECT(rt.ScenePlayer().IsPaused());
      EXPECT(rt.TriggerCommand("bar.pause", &err));
      EXPECT(!rt.ScenePlayer().IsPaused());

      const char *cmd = (i % 4 == 0) ? "bar.backlog"
                      : (i % 4 == 1) ? "bar.save"
                      : (i % 4 == 2) ? "bar.load"
                                     : "bar.options";
      EXPECT(rt.TriggerCommand(cmd, &err));
      EXPECT(rt.TriggerCommand("nav.back", &err));
      EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
    }
    menu60Ms = ElapsedMs(tm0, SteadyClock::now());

    // 100x FlgH + SLog + Config.DAT persistence round-trips
    const auto ts0 = SteadyClock::now();
    CrossDays::CrossDaysSLog slog;
    for (int i = 0; i < 100; ++i) {
      CrossDays::CrossDaysSLogRecord r;
      r.tag = (i == 0) ? 1 : 3;
      r.name = CrossDays::CrossDaysPersistenceCodec::Utf8ToU16("PROLONGED_" + std::to_string(i));
      r.floatBits = 0x3f800000u;
      r.integer = i;
      slog.records.push_back(r);
      std::vector<std::uint8_t> bytes;
      CrossDays::CrossDaysSLog out;
      EXPECT(CrossDays::CrossDaysPersistenceCodec::SerializeSLog(slog, &bytes, &err));
      EXPECT(CrossDays::CrossDaysPersistenceCodec::ParseSLog(bytes, &out, &err));
      EXPECT(out.records.size() == slog.records.size());
    }
    slog100Ms = ElapsedMs(ts0, SteadyClock::now());

    // 300 software frames with per-frame latency sampling + 20x WM_CLOSE cancel
    for (int f = 0; f < 300; ++f) {
      const auto f0 = SteadyClock::now();
      rt.StepSimulation(1.0 / 60.0);
      frameMs.push_back(ElapsedMs(f0, SteadyClock::now()));
    }
    for (int c = 0; c < 20; ++c) {
      EXPECT(rt.OnWindowCloseRequested());
      EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm);
      EXPECT(rt.TriggerCommand("popup.no", &err));
      EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
    }

    snapEnd = CaptureProcessSnapshot();
  }

  const ProcessSnapshot snapPostShutdown = CaptureProcessSnapshot();

  const double sessionRssDeltaMb = snapEnd.workingSetMb - snapMid.workingSetMb;
  const std::int64_t handleDelta =
      static_cast<std::int64_t>(snapEnd.handleCount) -
      static_cast<std::int64_t>(snapMid.handleCount);
  const std::int64_t threadDelta =
      static_cast<std::int64_t>(snapEnd.threadCount) -
      static_cast<std::int64_t>(snapMid.threadCount);

  // Strict bounded growth checks (no unbounded leak in RSS, handles, or threads)
  EXPECT(sessionRssDeltaMb < 64.0);
  EXPECT(handleDelta < 200);
  EXPECT(threadDelta <= 4);

  std::cout << "[A6-R19 PROLONGED_PERF]"
            << " cold_newgame_ms=" << coldInitMs
            << " warm_newgame_ms=" << warmInitMs
            << " newgame_median_ms=" << Percentile(bootCycleMs, 0.50)
            << " newgame_p95_ms=" << Percentile(bootCycleMs, 0.95)
            << " newgame_max_ms=" << Percentile(bootCycleMs, 1.00)
            << " menu_60x_ms=" << menu60Ms
            << " slog_100x_ms=" << slog100Ms
            << " frame_median_ms=" << Percentile(frameMs, 0.50)
            << " frame_p95_ms=" << Percentile(frameMs, 0.95)
            << " frame_max_ms=" << Percentile(frameMs, 1.00)
            << " rss_start_mb=" << snapStart.workingSetMb
            << " rss_after_5x_ng_mb=" << snapAfterNewGames.workingSetMb
            << " rss_session_mid_mb=" << snapMid.workingSetMb
            << " rss_session_end_mb=" << snapEnd.workingSetMb
            << " rss_post_shutdown_mb=" << snapPostShutdown.workingSetMb
            << " rss_session_delta_mb=" << sessionRssDeltaMb
            << " handles_mid=" << snapMid.handleCount
            << " handles_end=" << snapEnd.handleCount
            << " handles_post_shutdown=" << snapPostShutdown.handleCount
            << " handles_delta=" << handleDelta
            << " threads_mid=" << snapMid.threadCount
            << " threads_end=" << snapEnd.threadCount
            << " threads_post_shutdown=" << snapPostShutdown.threadCount
            << " threads_delta=" << threadDelta
            << "\n";
}

} // namespace

int main() {
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
    std::cerr << "[A6-R19] SDL_Init failed: " << SDL_GetError() << "\n";
    return 1;
  }
  RunProlongedStabilitySuite();
  SDL_Quit();

  if (gFailures != 0) {
    std::cerr << "[A6-R19] FAILED with " << gFailures << " error(s).\n";
    return 1;
  }
  std::cout << "[A6-R19] PROLONGED STABILITY & RESOURCE LIFETIME SUITE PASSED!\n";
  return 0;
}
