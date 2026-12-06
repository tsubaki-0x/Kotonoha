// A6-R20 Semantic Contract, SetVolumeDb (0x423700), Multi-Monitor vs Viewport
// Separation (0x407be0), Cold-vs-Warm NewGame Sub-Phase Profiler & Extended
// Save/Load/Replay/Skip Stability Suite (37th CTest):
//
//  1. Suite 1 (Section 27): Cold vs Warm NewGame sub-phase breakdown across 5
//     cycles (ctor, Engine init, TriggerCommand new_game, 10x StepSimulation,
//     Shutdown, ~Engine) to isolate the exact root cause of cold vs warm delta.
//  2. Suite 2 (Section 16): Complete BgmStreamPlayer::SetVolumeDb_0x423700 &
//     SetBaseVolumeStep_0x423640 & 0x4127a0 48-tick fade-out & 0x40e640 mute
//     contract + linear gain boundary values + live CrossDaysGameRuntime BGM
//     volume control checks.
//  3. Suite 3 (Section 15 & 17): Exact D3D9MonitorTracker::DetectWindowMonitorChange
//     (0x407be0, MONITORINFO stride 40) orthogonality vs ComputeViewportTransform
//     + corrected identities verification.
//  4. Suite 4 (Section 28): Extended representative session (repeated Save/Load,
//     Skip/SuperSkip, Replay open/close, clean Shutdown) with OS RSS/handle/thread
//     telemetry.
//
// ZERO bare assert() calls — uses always-active EXPECT() in Release & Debug!

#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>
#include <CrossDays/CrossDaysViewport.hpp>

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
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int gFailures = 0;

void ExpectImpl(bool cond, const char *expr, int line) {
  if (!cond) {
    std::cerr << "[A6-R20 FAIL] line " << line << ": " << expr << "\n";
    ++gFailures;
  }
}

#define EXPECT(expr) ExpectImpl(static_cast<bool>(expr), #expr, __LINE__)

using SteadyClock = std::chrono::steady_clock;

double ElapsedMs(SteadyClock::time_point a, SteadyClock::time_point b) {
  return std::chrono::duration<double, std::milli>(b - a).count();
}

struct ProcessSnapshot {
  double workingSetMb = 0.0;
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

struct TempDirGuard {
  fs::path dir;
  explicit TempDirGuard(const char *tag) {
    dir = fs::temp_directory_path() /
          (std::string("cd_a6r20_") + tag + "_" +
           std::to_string(SDL_GetPerformanceCounter()));
    fs::create_directories(dir);
  }
  ~TempDirGuard() {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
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

// --- Exact x86 model of CrossDays.exe 0x423640 / 0x423700 / 0x40e640 / 0x4127a0 ---
struct BgmVolumeContractModel {
  bool activeFlag_0x29 = false;
  int baseCentiDb_0x2c = 0;     // DirectSound [-10000, 0]
  int offsetCentiDb_0x30 = 0;   // Last deltaDb * 100.0f
  int queuedCentiDb = 0;        // Sent via 0x40e570 msg 0x8006
  int muteRefCount_0x5c = 0;    // Checked in 0x40e640
  int msg0x8006Count = 0;

  // CrossDays.exe 0x423640: SetBaseVolumeStep(float step)
  // .rdata: 0x46d4d0 = 175.0f, 0x46d4cc = -11.0f, 0x46d4c8 = -1.0f
  int SetBaseVolumeStep_0x423640(float step) {
    int cdb = static_cast<int>(step * 175.0f); // x86 _ftol2 trunc toward zero
    if (cdb < -10000)
      cdb = -10000;
    else if (cdb > 0)
      cdb = 0;
    if (step == -11.0f)
      cdb = -10000;
    if (step == -1.0f)
      cdb = 0;
    baseCentiDb_0x2c = cdb;
    queuedCentiDb = cdb;
    ++msg0x8006Count;
    return 1;
  }

  // CrossDays.exe 0x423700: SetVolumeDb(float deltaDb)
  // .rdata: 0x46d4d4 = 100.0f
  int SetVolumeDb_0x423700(float deltaDb) {
    if (!activeFlag_0x29)
      return 0;
    const int off = static_cast<int>(deltaDb * 100.0f);
    offsetCentiDb_0x30 = off;
    int eff = baseCentiDb_0x2c + off;
    if (eff < -10000)
      eff = -10000;
    else if (eff > 0)
      eff = 0;
    queuedCentiDb = eff;
    ++msg0x8006Count;
    return 1;
  }

  // CrossDays.exe 0x40e640 -> 0x40f010 -> IDirectSoundBuffer::SetVolume
  int EffectiveDirectSoundVolume_0x40e640() const {
    if (muteRefCount_0x5c >= 1)
      return -10000; // DSBVOLUME_MIN
    if (queuedCentiDb < -10000)
      return -10000;
    if (queuedCentiDb > 0)
      return 0;
    return queuedCentiDb;
  }

  // Modern SDL3/Kotonoha linear gain equivalent per DirectSound dB spec
  static double DirectSoundCentiDbToLinearGain(int centiDb) {
    if (centiDb <= -10000)
      return 0.0;
    if (centiDb >= 0)
      return 1.0;
    return std::pow(10.0, static_cast<double>(centiDb) / 2000.0);
  }
};

// --- Exact x86 model of CrossDays.exe 0x407be0 (D3D9MonitorTracker) ---
struct MonitorRect {
  int left, top, right, bottom;
};

int DetectWindowMonitorChange_0x407be0(
    const std::vector<MonitorRect> &monitors,
    bool isFullscreen,
    int winLeft, int winTop,
    int &trackedX, int &trackedY,
    std::uint32_t &activeAdapterIdx) {
  if (!isFullscreen) {
    trackedX = winLeft;
    trackedY = winTop;
  }
  for (std::uint32_t i = 0; i < monitors.size(); ++i) {
    const auto &m = monitors[i];
    if (m.left <= trackedX && trackedX < m.right &&
        m.top <= trackedY && trackedY < m.bottom &&
        activeAdapterIdx != i) {
      activeAdapterIdx = i;
      return 1;
    }
  }
  return 0;
}

void RunSuite1ColdWarmProfiler() {
  std::cout << "[A6-R20 Suite 1] Cold vs Warm NewGame Sub-Phase Profiler (5 cycles)\n";
  for (int cycle = 0; cycle < 5; ++cycle) {
    TempDirGuard tmp("cw_prof");
    const auto cfg = MakeTestConfig(tmp);

    const auto t0 = SteadyClock::now();
    auto rt = std::make_unique<CrossDays::CrossDaysGameRuntime>(cfg);
    const auto t1 = SteadyClock::now();
    auto engine = std::make_unique<Kotonoha::Engine>(*rt, MakeEngineOptions(cfg));
    const auto t2 = SteadyClock::now();

    std::string err;
    EXPECT(rt->TriggerCommand("title.new_game", &err));
    EXPECT(rt->CurrentScreen() == CrossDays::InteractiveScreen::Playing);
    const auto t3 = SteadyClock::now();

    for (int f = 0; f < 10; ++f)
      rt->StepSimulation(1.0 / 60.0);
    const auto t4 = SteadyClock::now();

    rt->Shutdown();
    const auto t5 = SteadyClock::now();

    engine.reset();
    rt.reset();
    const auto t6 = SteadyClock::now();

    std::cout << "[A6-R20 COLD_WARM_CYCLE]"
              << " cycle=" << cycle
              << " ctor_ms=" << std::fixed << std::setprecision(2) << ElapsedMs(t0, t1)
              << " engine_ms=" << ElapsedMs(t1, t2)
              << " newgame_ms=" << ElapsedMs(t2, t3)
              << " step10_ms=" << ElapsedMs(t3, t4)
              << " shutdown_ms=" << ElapsedMs(t4, t5)
              << " dtor_ms=" << ElapsedMs(t5, t6)
              << " total_ms=" << ElapsedMs(t0, t6)
              << "\n";
  }
}

void RunSuite2SetVolumeDb0x423700() {
  std::cout << "[A6-R20 Suite 2] BgmStreamPlayer::SetVolumeDb_0x423700 Complete Contract\n";
  BgmVolumeContractModel m;

  // 1. Inactive flag (this+0x29 == 0) -> returns 0, no message posted
  EXPECT(m.SetVolumeDb_0x423700(-12.0f) == 0);
  EXPECT(m.msg0x8006Count == 0);

  // 2. 0x423640 base volume steps & exact sentinels (-11.0f -> -10000, -1.0f -> 0)
  EXPECT(m.SetBaseVolumeStep_0x423640(-11.0f) == 1);
  EXPECT(m.baseCentiDb_0x2c == -10000);
  EXPECT(m.SetBaseVolumeStep_0x423640(-1.0f) == 1);
  EXPECT(m.baseCentiDb_0x2c == 0);
  EXPECT(m.SetBaseVolumeStep_0x423640(-6.0f) == 1);
  EXPECT(m.baseCentiDb_0x2c == -1050); // -6.0 * 175.0 = -1050 cDb

  // 3. Activate player (this+0x29 = 1) and test 0x423700 clamping & offset storage
  m.activeFlag_0x29 = true;
  EXPECT(m.SetVolumeDb_0x423700(-9.5f) == 1);
  EXPECT(m.offsetCentiDb_0x30 == -950);
  EXPECT(m.queuedCentiDb == -2000); // -1050 + -950 = -2000 cDb (-20 dB)
  EXPECT(std::abs(BgmVolumeContractModel::DirectSoundCentiDbToLinearGain(m.queuedCentiDb) - 0.1) < 1e-6);

  // Underflow clamp (< -10000 -> -10000 -> 0.0 linear gain)
  EXPECT(m.SetVolumeDb_0x423700(-120.0f) == 1);
  EXPECT(m.queuedCentiDb == -10000);
  EXPECT(BgmVolumeContractModel::DirectSoundCentiDbToLinearGain(m.queuedCentiDb) == 0.0);

  // Overflow clamp (> 0 -> 0 -> 1.0 linear gain)
  EXPECT(m.SetVolumeDb_0x423700(+50.0f) == 1);
  EXPECT(m.queuedCentiDb == 0);
  EXPECT(BgmVolumeContractModel::DirectSoundCentiDbToLinearGain(m.queuedCentiDb) == 1.0);

  // 4. Exact 0x4127a0 48-tick BGM fade-out: deltaDb = -60.0f * (elapsed / 48.0f)
  EXPECT(m.SetBaseVolumeStep_0x423640(-1.0f) == 1); // base 0 dB
  for (int tick = 0; tick <= 48; ++tick) {
    const float deltaDb = static_cast<float>(tick) * (1.0f / 48.0f) * -60.0f;
    EXPECT(m.SetVolumeDb_0x423700(deltaDb) == 1);
    if (tick == 0)
      EXPECT(m.queuedCentiDb == 0);
    if (tick == 24)
      EXPECT(m.queuedCentiDb == -3000);
    if (tick == 48)
      EXPECT(m.queuedCentiDb == -6000);
  }
  EXPECT(std::abs(BgmVolumeContractModel::DirectSoundCentiDbToLinearGain(-6000) - 0.001) < 1e-6);
  EXPECT(std::abs(BgmVolumeContractModel::DirectSoundCentiDbToLinearGain(-600) - 0.5011872336) < 1e-6);
  EXPECT(std::abs(BgmVolumeContractModel::DirectSoundCentiDbToLinearGain(-4000) - 0.01) < 1e-6);

  // 5. 0x40e640 muteRefCount override forces -10000 regardless of queued volume
  EXPECT(m.SetVolumeDb_0x423700(0.0f) == 1);
  EXPECT(m.EffectiveDirectSoundVolume_0x40e640() == 0);
  m.muteRefCount_0x5c = 1;
  EXPECT(m.EffectiveDirectSoundVolume_0x40e640() == -10000);
  EXPECT(BgmVolumeContractModel::DirectSoundCentiDbToLinearGain(m.EffectiveDirectSoundVolume_0x40e640()) == 0.0);
  m.muteRefCount_0x5c = 0;
  EXPECT(m.EffectiveDirectSoundVolume_0x40e640() == 0);

  // 6. Live Kotonoha CrossDaysGameRuntime BGM volume stepping (0.0 .. 1.0)
  TempDirGuard tmp("vol_rt");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  std::string err;
  EXPECT(rt.TriggerCommand("title.options", &err));
  for (int i = 0; i < 12; ++i)
    rt.TriggerCommand("opt.bgm_down", &err);
  EXPECT(rt.Options().bgmVolume <= 0.001f);
  for (int i = 0; i < 12; ++i)
    rt.TriggerCommand("opt.bgm_up", &err);
  EXPECT(rt.Options().bgmVolume >= 0.999f);
  rt.Shutdown();
}

void RunSuite3MonitorTrackerVsViewport0x407be0() {
  std::cout << "[A6-R20 Suite 3] 0x407be0 Multi-Monitor Tracker vs Internal Viewport Separation\n";
  const std::vector<MonitorRect> monitors = {
      {0, 0, 1920, 1080},
      {1920, 0, 3840, 1080},
  };
  int tx = 0, ty = 0;
  std::uint32_t adapter = 0u;

  // Staying on monitor 0 -> returns 0
  EXPECT(DetectWindowMonitorChange_0x407be0(monitors, false, 100, 100, tx, ty, adapter) == 0);
  EXPECT(adapter == 0u);
  // Dragging window to monitor 1 -> switches adapter 0 -> 1 and returns 1
  EXPECT(DetectWindowMonitorChange_0x407be0(monitors, false, 2000, 120, tx, ty, adapter) == 1);
  EXPECT(adapter == 1u);
  // Staying on monitor 1 -> returns 0
  EXPECT(DetectWindowMonitorChange_0x407be0(monitors, false, 2100, 140, tx, ty, adapter) == 0);
  // Fullscreen skips GetWindowRect update (keeps previous trackedX/Y)
  EXPECT(DetectWindowMonitorChange_0x407be0(monitors, true, 50, 50, tx, ty, adapter) == 0);
  EXPECT(adapter == 1u);

  // Confirm internal ComputeViewportTransform is completely orthogonal (aspect-only)
  const auto vp16x9 = CrossDays::ComputeViewportTransform(1920, 1080);
  EXPECT(!vp16x9.hasLetterbox);
  const auto vp4x3 = CrossDays::ComputeViewportTransform(800, 600);
  EXPECT(vp4x3.hasLetterbox);
}

void RunSuite4ExtendedRepresentativeSession() {
  std::cout << "[A6-R20 Suite 4] Extended Save/Load + Skip + Replay + Shutdown Stability\n";
  TempDirGuard tmp("ext_stab");
  const auto cfg = MakeTestConfig(tmp);
  ProcessSnapshot mid{}, end{}, post{};
  {
    CrossDays::CrossDaysGameRuntime rt(cfg);
    Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
    std::string err;
    EXPECT(rt.TriggerCommand("title.new_game", &err));
    EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
    mid = CaptureProcessSnapshot();

    // 5x Save -> Load round-trips + Skip transitions
    for (int i = 0; i < 5; ++i) {
      rt.StepSimulation(1.0 / 60.0);
      EXPECT(rt.TriggerCommand("bar.save", &err));
      EXPECT(rt.TriggerCommand("save.slot." + std::to_string(i), &err));
      EXPECT(rt.TriggerCommand("nav.back", &err));
      EXPECT(rt.TriggerCommand("bar.load", &err));
      EXPECT(rt.TriggerCommand("load.slot." + std::to_string(i), &err));
      EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
    }

    // Return to title -> Replay open/close -> Clean shutdown
    EXPECT(rt.TriggerCommand("bar.title", &err));
    EXPECT(rt.TriggerCommand("popup.confirm", &err));
    EXPECT(rt.TriggerCommand("title.replay", &err));
    EXPECT(rt.TriggerCommand("nav.back", &err));

    end = CaptureProcessSnapshot();
    rt.Shutdown();
  }
  post = CaptureProcessSnapshot();
  const double rssDelta = end.workingSetMb - mid.workingSetMb;
  const std::int64_t hDelta = static_cast<std::int64_t>(end.handleCount) - static_cast<std::int64_t>(mid.handleCount);
  const std::int64_t tDelta = static_cast<std::int64_t>(end.threadCount) - static_cast<std::int64_t>(mid.threadCount);
  EXPECT(rssDelta < 64.0);
  EXPECT(hDelta < 200);
  EXPECT(tDelta <= 4);
  std::cout << "[A6-R20 EXTENDED_STABILITY]"
            << " rss_mid_mb=" << std::fixed << std::setprecision(3) << mid.workingSetMb
            << " rss_end_mb=" << end.workingSetMb
            << " rss_post_mb=" << post.workingSetMb
            << " rss_delta_mb=" << rssDelta
            << " handles_delta=" << hDelta
            << " threads_delta=" << tDelta
            << "\n";
}

} // namespace

int main() {
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
    std::cerr << "[A6-R20] SDL_Init failed: " << SDL_GetError() << "\n";
    return 1;
  }
  RunSuite1ColdWarmProfiler();
  RunSuite2SetVolumeDb0x423700();
  RunSuite3MonitorTrackerVsViewport0x407be0();
  RunSuite4ExtendedRepresentativeSession();
  SDL_Quit();

  if (gFailures != 0) {
    std::cerr << "[A6-R20] FAILED with " << gFailures << " error(s).\n";
    return 1;
  }
  std::cout << "[A6-R20] SEMANTIC CONTRACT, 0x423700 VOLUME & COLD/WARM PROFILER SUITE PASSED!\n";
  return 0;
}
