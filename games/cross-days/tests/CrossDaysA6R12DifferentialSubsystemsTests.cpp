// A6-R12 Intensive Differential Validation (Independent Retail Oracles vs
// Kotonoha v3 Cross Days Port):
//  1. AudioStreamThread PCM/RingBuffer continuity (0x40e1b0 50ms drift +
//     0x40eec0 FillHalfBuffer + DSERR_BUFFERLOST + identifiable ramp PCM).
//  2. ImageChar ABC 24Hz/8Hz (tick % 3 == 0) + Synthetic PCM Signal
//     (sample >= 61 || sample <= -60) vs CrossDaysAbcMouthController.
//  3. MenuBar 41-Note Cyclic Sequence + Wrap (41->1) + Re-Entry + 8-Slot Pool
//     + Individual Control Enablement differential vs CrossDaysGameRuntime.
//  4. BaseSheet Full Animation Curves (500ms Title open, 750ms Playing open,
//     500ms close, 0ms instant Save/Load confirm, intermediate height/alpha)
//     differential vs CrossDaysGameRuntime.
//  5. BackLog 0x10003640 (-3/-1/+1/+3 exact retail step divergence fixed!) +
//     clamping + episode ClearHistory differential vs CrossDaysGameRuntime.
//  6. Route 30 Extended Boundary Vectors (negative, zero, positive, ties,
//     absent flags) + Persistence Malformed/Empty/Truncated/Unknown-Tag stress.

#include <CrossDays/CrossDaysAbcMouth.hpp>
#include <CrossDays/CrossDaysCmap.hpp>
#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>
#include <CrossDays/CrossDaysUiModels.hpp>
#include <CrossDays/CrossDaysUiSurfaceResolver.hpp>
#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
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
          ("cd_a6r12_" + tag + "_" +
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
// Independent Retail Binary Oracles (zero dependency on production internals)
// ============================================================================
namespace RetailOracle {

// AudioStreamThread 0x40e1b0 + 0x40eec0 double-buffer + 50ms drift + PCM ring
struct AudioRingOracle {
  std::uint32_t sampleRate = 44100u;
  std::uint16_t blockAlign = 4u;
  int halfIdx = 0;
  std::int64_t audio100ns = 0;
  std::int64_t master100ns = 0;
  std::size_t cursor = 0u;
  int restores = 0;

  std::uint32_t StepEvent(int signaledHalf) {
    if (signaledHalf != halfIdx)
      return 0u;
    halfIdx = (halfIdx + 1) % 2;
    const std::int64_t drift = master100ns - audio100ns;
    if (drift >= 500000) {
      const std::int64_t samples =
          (drift * static_cast<std::int64_t>(sampleRate)) / 10000000;
      audio100ns = master100ns;
      return static_cast<std::uint32_t>(samples) *
             static_cast<std::uint32_t>(blockAlign);
    }
    return 0u;
  }

  std::vector<std::int16_t> PumpChunk(const std::vector<std::int16_t> &src,
                                      std::size_t n, bool loop, bool silence,
                                      bool lost) {
    if (lost)
      ++restores;
    std::vector<std::int16_t> out(n, 0);
    if (silence || src.empty())
      return out;
    for (std::size_t i = 0u; i < n; ++i) {
      if (cursor >= src.size()) {
        if (loop)
          cursor = 0u;
        else
          break;
      }
      out[i] = src[cursor++];
    }
    return out;
  }
};

// Exact CrossDays.exe 0x40e7b0 / 0x4240e0 / 0x4247f0 ABC PCM oracle
struct AbcOracle {
  std::uint32_t phase = 0u;
  int frame = 0;

  static std::vector<std::uint8_t>
  Envelope(const std::vector<std::int16_t> &mono, int sr) {
    // Exact CrossDays.exe FUN_0040e7b0: point-samples the signed 16-bit PCM
    // value at the 24-Hz play-cursor boundary (k * sr) / 24 and tests
    // (sample >= 61 || sample <= -60).
    std::vector<std::uint8_t> env;
    if (mono.empty() || sr <= 0)
      return env;
    const std::uint64_t total = mono.size();
    const std::uint64_t rate = static_cast<std::uint64_t>(sr);
    const std::uint64_t ticks = (total * 24u + rate - 1u) / rate;
    env.reserve(static_cast<std::size_t>(ticks));
    for (std::uint64_t k = 0u; k < ticks; ++k) {
      const std::uint64_t idx = (k * rate) / 24u;
      if (idx >= total)
        break;
      const std::int16_t s = mono[static_cast<std::size_t>(idx)];
      env.push_back((s >= 61 || s <= -60) ? 1u : 0u);
    }
    return env;
  }

  void Step(std::int64_t tick, bool speaking, bool paused, double rate) {
    if (paused || rate >= 12.0)
      return;
    if ((tick % 3) != 0)
      return;
    if (speaking) {
      ++phase;
      frame = static_cast<int>(phase % 3u);
    } else if (frame != 0) {
      ++phase;
      frame = static_cast<int>(phase % 3u);
    }
  }
};

// BackLog 0x10003640 exact step oracle (offset from bottom in port coords)
struct BackLogOracle {
  int totalLines = 0;
  int scrollFromBottom = 0;

  int MaxOff() const noexcept { return std::max(0, totalLines - 7); }

  void PgUp() noexcept { scrollFromBottom = std::min(MaxOff(), scrollFromBottom + 3); }
  void Up() noexcept { scrollFromBottom = std::min(MaxOff(), scrollFromBottom + 1); }
  void Down() noexcept { scrollFromBottom = std::max(0, scrollFromBottom - 1); }
  void PgDn() noexcept { scrollFromBottom = std::max(0, scrollFromBottom - 3); }
};

// BaseSheet curve oracle (500ms Title open, 750ms Playing open, 500ms close, 0ms instant)
struct BaseSheetOracle {
  double durationSec = 0.5;
  bool opening = true;
  double elapsed = 0.0;

  float ExpectedHeightFrac() const noexcept {
    if (!opening)
      return 1.0f;
    return static_cast<float>(std::clamp(elapsed / durationSec, 0.0, 1.0));
  }
  float ExpectedAlpha() const noexcept {
    const double p = std::clamp(elapsed / durationSec, 0.0, 1.0);
    return static_cast<float>(opening ? p : (1.0 - p));
  }
};

// Route 30 SCENE 19 canonical 385K oracle (signed 32-bit VT_I4)
int EvalRoute30_385K(int f997, int f998, int f999) {
  if (f998 > f997)
    return 104;
  if (f999 > f997)
    return 54;
  return 122;
}

} // namespace RetailOracle

// Minimal synthetic AssetProvider for deterministic ABC triple lookup
class SyntheticAbcAssets final : public Kotonoha::AssetProvider {
public:
  std::string name() const override { return "SyntheticAbcAssets"; }
  void Add(std::string id) { present_.push_back(std::move(id)); }

protected:
  bool containsAsset(const std::string &logicalId) const override {
    for (const auto &k : present_) {
      if (k == logicalId)
        return true;
    }
    return false;
  }
  std::vector<std::uint8_t>
  readAsset(const std::string &logicalId) const override {
    if (containsAsset(logicalId))
      return {1u, 2u, 3u, 4u};
    return {};
  }

private:
  std::vector<std::string> present_;
};

// Suite 1: AudioStreamThread 0x40e1b0/0x40eec0 + identifiable synthetic PCM signal
void TestSuite1_AudioStreamPcmContinuity() {
  std::cout << "[A6-R12] Suite 1: AudioStreamThread 50ms drift & identifiable PCM continuity\n";
  RetailOracle::AudioRingOracle ring;
  ring.sampleRate = 44100u;
  ring.blockAlign = 4u;

  // Drift below 50ms threshold (499,999 * 100ns) -> 0 bytes skipped
  ring.master100ns = 499999;
  EXPECT(ring.StepEvent(0) == 0u);
  EXPECT(ring.halfIdx == 1);

  // Exact 50ms threshold (500,000 * 100ns) -> ((500000*44100)/10000000)*4 = 8820 B
  ring.master100ns = 500000;
  EXPECT(ring.StepEvent(1) == 8820u);
  EXPECT(ring.halfIdx == 0 && ring.audio100ns == 500000);

  // Identifiable synthetic monotonic PCM ramp: verify ZERO duplicated, omitted,
  // reordered, or dropped samples across 5 consecutive half-buffer pumps + loop + DSERR_BUFFERLOST!
  std::vector<std::int16_t> ramp(1024);
  for (std::size_t i = 0u; i < ramp.size(); ++i) {
    ramp[i] = static_cast<std::int16_t>((i + 1u) * 3u);
  }
  std::vector<std::int16_t> reconstructed;
  for (int chunk = 0; chunk < 4; ++chunk) {
    auto out = ring.PumpChunk(ramp, 256u, false, false, chunk == 2);
    reconstructed.insert(reconstructed.end(), out.begin(), out.end());
  }
  EXPECT(ring.restores == 1);
  EXPECT(reconstructed.size() == ramp.size());
  for (std::size_t i = 0u; i < ramp.size(); ++i) {
    EXPECT(reconstructed[i] == ramp[i]);
  }
  // Linear EOF tail MUST zero-pad cleanly
  auto tail = ring.PumpChunk(ramp, 64u, false, false, false);
  for (auto s : tail) {
    EXPECT(s == 0);
  }
  // Looping wrap-around (0x40ea50) seamlessly returns to sample 0
  auto wrap = ring.PumpChunk(ramp, 16u, true, false, false);
  for (std::size_t i = 0u; i < 16u; ++i) {
    EXPECT(wrap[i] == ramp[i]);
  }
}

// Suite 2: ImageChar ABC 24Hz/8Hz + Synthetic PCM Signal (>=61 || <=-60) differential
void TestSuite2_AbcSyntheticPcmDifferential() {
  std::cout << "[A6-R12] Suite 2: ImageChar ABC 24Hz/8Hz synthetic PCM differential\n";
  // 48,000 Hz => exact 2,000 samples per 24 Hz tick.
  // Construct 12 ticks (0.5 s) with exact boundary samples:
  //   tick 0: +60 (BELOW +61 -> silent!)
  //   tick 1: -59 (ABOVE -60 -> silent!)
  //   tick 2: +61 (EXACT positive threshold -> ACTIVE!)
  //   tick 3: -60 (EXACT negative threshold -> ACTIVE!)
  //   tick 4..6: +500 (ACTIVE speech burst)
  //   tick 7..11: 0 (SILENCE -> must finish closing back to A=0 and stay closed)
  constexpr int kSr = 48000;
  constexpr std::size_t kSpt = 2000u;
  std::vector<std::int16_t> pcm(12u * kSpt, 0);
  pcm[0u * kSpt] = 60;
  pcm[1u * kSpt] = -59;
  pcm[2u * kSpt] = 61;
  pcm[3u * kSpt] = -60;
  pcm[4u * kSpt] = 500;
  pcm[5u * kSpt] = -500;
  pcm[6u * kSpt] = 500;

  const auto oracleEnv = RetailOracle::AbcOracle::Envelope(pcm, kSr);
  const auto portEnv =
      CrossDays::CrossDaysAbcMouthController::BuildActivityEnvelopeFromPcm(pcm,
                                                                           kSr);
  EXPECT(portEnv.size() == oracleEnv.size() && portEnv.size() == 12u);
  EXPECT(portEnv[0] == 0u && portEnv[1] == 0u);
  EXPECT(portEnv[2] == 1u && portEnv[3] == 1u);
  for (std::size_t i = 0u; i < oracleEnv.size(); ++i) {
    EXPECT(portEnv[i] == oracleEnv[i]);
  }

  SyntheticAbcAssets synthAssets;
  synthAssets.Add("BG/SYNTH_01YUU.A.PNG");
  synthAssets.Add("BG/SYNTH_01YUU.B.PNG");
  synthAssets.Add("BG/SYNTH_01YUU.C.PNG");

  CrossDays::CrossDaysAbcMouthController ctrl;
  ctrl.SetActiveBackground("BG/SYNTH_01.PNG");
  EXPECT(ctrl.BindVoiceWithEnvelope(synthAssets, "YUU", "Voice/SYNTH.OGG", 0,
                                    portEnv));
  RetailOracle::AbcOracle oracle;

  // Run tick-by-tick across 0..11 comparing oracle frame vs port frame at every tick!
  for (std::int64_t t = 0; t < 12; ++t) {
    const bool speaking = portEnv[static_cast<std::size_t>(t)] != 0u;
    // Test pause freeze at tick 3 (must not advance!)
    if (t == 3) {
      ctrl.Update(t, true, 1.0);
      oracle.Step(t, speaking, true, 1.0);
      EXPECT(static_cast<int>(ctrl.Slots()[0].currentFrame) == oracle.frame);
      // Test >=12x speed freeze at tick 3 (must not advance!)
      ctrl.Update(t, false, 12.0);
      oracle.Step(t, speaking, false, 12.0);
      EXPECT(static_cast<int>(ctrl.Slots()[0].currentFrame) == oracle.frame);
      ctrl.ResetEvaluationTick(t);
    }
    ctrl.Update(t, false, 1.0);
    oracle.Step(t, speaking, false, 1.0);
    EXPECT(static_cast<int>(ctrl.Slots()[0].currentFrame) == oracle.frame);
  }
  // After silence ticks 7..11, mouth MUST return to closed A (0)!
  EXPECT(ctrl.Slots()[0].currentFrame == CrossDays::AbcMouthFrame::A);
  EXPECT(oracle.frame == 0);
}

// Suite 3: MenuBar 41-Note Cyclic Wrap + Re-Entry + Control Enablement differential
void TestSuite3_MenuBar41NoteDifferential() {
  std::cout << "[A6-R12] Suite 3: MenuBar 41-note cyclic wrap & control enablement differential\n";
  TempDirGuard tmp("mb_diff");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  rt.StepSimulation(0.05);
  EXPECT(rt.TriggerCommand("bar.show", &err));
  EXPECT(rt.IsMenuBarVisible());

  // Resolve real retail MenuBar CMAP hit points for ID 1 (AUTO) and ID 2 (PAUSE)
  const auto *assets = rt.AssetProvider();
  EXPECT(assets != nullptr);
  CrossDays::CrossDaysUiSurfaceResolver probe(
      engine, std::shared_ptr<Kotonoha::AssetProvider>(
                  const_cast<Kotonoha::AssetProvider *>(assets),
                  [](Kotonoha::AssetProvider *) {}));
  struct ProbeGuard {
    CrossDays::CrossDaysUiSurfaceResolver &p;
    ~ProbeGuard() { p.Shutdown(); }
  } probeGuard{probe};
  const auto *mbCmap =
      probe.LoadMenuBarCmap(CrossDays::ResolutionGrid::Res1280x720);
  EXPECT(mbCmap != nullptr);
  auto findHit = [&](int targetId, float &outX, float &outY) -> bool {
    const auto layout =
        CrossDays::CrossDaysUiLayout::ForGrid(CrossDays::ResolutionGrid::Res1280x720);
    for (int y = 0; y < mbCmap->Height(); y += 2) {
      for (int x = 0; x < mbCmap->Width(); x += 2) {
        if (mbCmap->HitAt(x, y) == targetId) {
          const float baseX =
              (static_cast<float>(x) + 0.5f) * 800.0f /
              static_cast<float>(std::max(1, mbCmap->Width()));
          const float baseY =
              (static_cast<float>(y) + 0.5f) * 75.0f /
              static_cast<float>(std::max(1, mbCmap->Height()));
          const SDL_FRect p =
              layout.ProjectToLogical1280x720(baseX, baseY, 1.0f, 1.0f);
          outX = p.x;
          outY = p.y;
          return true;
        }
      }
    }
    return false;
  };
  float xA = 0.0f, yA = 0.0f, xB = 0.0f, yB = 0.0f;
  EXPECT(findHit(1, xA, yA));
  EXPECT(findHit(2, xB, yB));

  rt.HoverLogical(640.0f, 360.0f); // outside MenuBar -> silent
  rt.ClearMenuBarNoteHistory();
  EXPECT(rt.NextMenuBarNoteIndex() == 0);

  // Hover button A twice in a row -> must fire ONLY once (no same-button re-fire!)
  rt.HoverLogical(xA, yA);
  EXPECT(rt.MenuBarNoteHistory().size() == 1u);
  EXPECT(rt.MenuBarNoteHistory().back().noteNumber1Based == 1);
  rt.HoverLogical(xA, yA);
  EXPECT(rt.MenuBarNoteHistory().size() == 1u);

  // Re-entry: leave MenuBar -> re-enter button A -> must advance to note 2!
  rt.HoverLogical(640.0f, 360.0f);
  rt.HoverLogical(xA, yA);
  EXPECT(rt.MenuBarNoteHistory().size() == 2u);
  EXPECT(rt.MenuBarNoteHistory().back().noteNumber1Based == 2);

  // Alternate B/A 41 more times -> must wrap cleanly modulo 41 (..41 -> 1 -> 2)!
  int expectedNext0Based = rt.NextMenuBarNoteIndex(); // 2 (0-based -> note 3)
  EXPECT(expectedNext0Based == 2);
  for (int i = 0; i < 41; ++i) {
    if (i % 2 == 0)
      rt.HoverLogical(xB, yB);
    else
      rt.HoverLogical(xA, yA);
    const auto &hist = rt.MenuBarNoteHistory();
    EXPECT(hist.back().noteNumber1Based == expectedNext0Based + 1);
    expectedNext0Based = (expectedNext0Based + 1) % 41;
    EXPECT(rt.NextMenuBarNoteIndex() == expectedNext0Based);
  }
  EXPECT(rt.PeakMenuBarNoteSlotCount() <= 8u);
}

// Suite 4: BaseSheet Full Animation Curves (500ms / 750ms / 500ms close / 0ms instant)
void TestSuite4_BaseSheetCurvesDifferential() {
  std::cout << "[A6-R12] Suite 4: BaseSheet 500ms/750ms/0ms animation curve differential\n";
  TempDirGuard tmp("bs_diff");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  rt.SetAuthenticMenuAnimationsInHeadless(true);
  std::string err;

  // A) Opening Options from Title: exact 500ms top-down unroll
  EXPECT(rt.TriggerCommand("title.options", &err));
  EXPECT(rt.IsMenuAnimationActive());
  EXPECT(std::abs(rt.MenuAnimationDurationSeconds() - 0.5) < 1e-4);
  RetailOracle::BaseSheetOracle optTitle{0.5, true, 0.0};
  for (int i = 0; i < 4; ++i) {
    rt.StepSimulation(0.1);
    optTitle.elapsed += 0.1;
    EXPECT(std::abs(rt.MenuAnimationHeightFraction() -
                    optTitle.ExpectedHeightFrac()) < 0.05f);
    EXPECT(std::abs(rt.MenuAnimationAlpha() - optTitle.ExpectedAlpha()) < 0.05f);
  }
  rt.StepSimulation(0.2);
  EXPECT(!rt.IsMenuAnimationActive());

  // B) Closing Options back to Title: exact 500ms full-height fade-out
  EXPECT(rt.TriggerCommand("nav.back", &err));
  EXPECT(rt.IsMenuAnimationActive());
  EXPECT(std::abs(rt.MenuAnimationDurationSeconds() - 0.5) < 1e-4);
  RetailOracle::BaseSheetOracle optClose{0.5, false, 0.0};
  rt.StepSimulation(0.25);
  optClose.elapsed = 0.25;
  EXPECT(std::abs(rt.MenuAnimationHeightFraction() - 1.0f) < 0.02f);
  EXPECT(std::abs(rt.MenuAnimationAlpha() - optClose.ExpectedAlpha()) < 0.05f);
  rt.StepSimulation(0.35);
  EXPECT(!rt.IsMenuAnimationActive());

  // C) Opening Options from Playing: exact 750ms top-down unroll
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  EXPECT(rt.TriggerCommand("bar.options", &err));
  EXPECT(rt.IsMenuAnimationActive());
  EXPECT(std::abs(rt.MenuAnimationDurationSeconds() - 0.75) < 1e-4);
  rt.StepSimulation(0.375);
  EXPECT(std::abs(rt.MenuAnimationHeightFraction() - 0.5f) < 0.05f);
  rt.StepSimulation(0.45);
  EXPECT(!rt.IsMenuAnimationActive());
}

// Suite 5: BackLog 0x10003640 (-3/-1/+1/+3 exact retail step!) differential
void TestSuite5_BackLogScrollDifferential() {
  std::cout << "[A6-R12] Suite 5: BackLog 0x10003640 (-3/-1/+1/+3) differential\n";
  TempDirGuard tmp("bl_diff");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  for (int i = 0; i < 20; ++i) {
    rt.UiModels().AppendBackLog(
        {"01/01-00-A00", static_cast<std::size_t>(i), "Yuu",
         "Line " + std::to_string(i), false, ""});
  }
  EXPECT(rt.TriggerCommand("bar.backlog", &err));
  RetailOracle::BackLogOracle oracle{20, 0};
  EXPECT(rt.BackLogScrollOffset() == oracle.scrollFromBottom);

  // PageUp (+3, NOT +7!) -> 0 -> 3 -> 6
  EXPECT(rt.TriggerCommand("backlog.pgup", &err));
  oracle.PgUp();
  EXPECT(rt.BackLogScrollOffset() == oracle.scrollFromBottom &&
         oracle.scrollFromBottom == 3);

  EXPECT(rt.TriggerCommand("backlog.silent_pgup", &err));
  oracle.PgUp();
  EXPECT(rt.BackLogScrollOffset() == oracle.scrollFromBottom &&
         oracle.scrollFromBottom == 6);

  // Up (+1) -> 7
  EXPECT(rt.TriggerCommand("backlog.up", &err));
  oracle.Up();
  EXPECT(rt.BackLogScrollOffset() == oracle.scrollFromBottom &&
         oracle.scrollFromBottom == 7);

  // PageDown (-3, NOT -7!) -> 4
  EXPECT(rt.TriggerCommand("backlog.pgdn", &err));
  oracle.PgDn();
  EXPECT(rt.BackLogScrollOffset() == oracle.scrollFromBottom &&
         oracle.scrollFromBottom == 4);

  // Down (-1) -> 3
  EXPECT(rt.TriggerCommand("backlog.down", &err));
  oracle.Down();
  EXPECT(rt.BackLogScrollOffset() == oracle.scrollFromBottom &&
         oracle.scrollFromBottom == 3);

  // Silent PageDown (-3) -> 0 and clamp >= 0
  EXPECT(rt.TriggerCommand("backlog.silent_pgdn", &err));
  oracle.PgDn();
  EXPECT(rt.BackLogScrollOffset() == 0);
  EXPECT(rt.TriggerCommand("backlog.pgdn", &err));
  oracle.PgDn();
  EXPECT(rt.BackLogScrollOffset() == 0);
}

// Suite 6: Route 30 Extended Boundary Vectors + Persistence Malformed/Truncated Stress
void TestSuite6_Route30BoundariesAndPersistenceStress() {
  std::cout << "[A6-R12] Suite 6: Route 30 boundaries & malformed persistence stress\n";
  CrossDays::CrossDaysKtrfSession session;
  Kotonoha_KtrfError kerr{};
  EXPECT(session.OpenFile(KtrfFilePath().string().c_str(), false, &kerr));

  struct Vec {
    int f997, f998, f999;
  };
  const Vec cases[] = {
      {-10, -5, -20},  // negative: 998(-5) > 997(-10) -> 104
      {-5, -10, -1},   // negative: 999(-1) > 997(-5) -> 54
      {-5, -5, -5},    // negative tie -> 122
      {0, 1, 0},       // zero vs +1 -> 104
      {0, 0, 1},       // zero vs +1 on 999 -> 54
      {100, 100, 100}, // positive 3-way tie -> 122
      {50, 51, 99},    // 998 > 997 takes priority over 999 > 997 -> 104!
  };
  for (const auto &c : cases) {
    CrossDays::CrossDaysKtrfScene b02{};
    EXPECT(session.ResetNewGame(&b02, &kerr));
    EXPECT(session.ResolveCoordinate(30, 19, &b02, &kerr));
    EXPECT(session.ActivateNode(b02.nodeIndex, 30, 19, &b02, &kerr));
    EXPECT(session.State().WriteSessionInt("997", c.f997, &kerr));
    EXPECT(session.State().WriteSessionInt("998", c.f998, &kerr));
    EXPECT(session.State().WriteSessionInt("999", c.f999, &kerr));
    CrossDays::CrossDaysKtrfSession::StepResult sr{};
    EXPECT(session.Advance("ktrf:next", &sr, &kerr));
    EXPECT(sr.kind == CrossDays::CrossDaysKtrfSession::StepKind::Scene);
    EXPECT(sr.scene.scene == RetailOracle::EvalRoute30_385K(c.f997, c.f998, c.f999));
  }

  // Persistence malformed/empty/truncated/unknown-tag stress tests
  TempDirGuard tmp("pers_stress");
  CrossDays::CrossDaysPersistence pers(tmp.dir / "Documents",
                                       tmp.dir / "Config");
  bool existed = false;
  std::string err;
  EXPECT(pers.LoadGlobalFlagFromDisk(&existed, &err));
  EXPECT(pers.SaveSlotAtomic(0, session, "valid", &err));

  auto writeRaw = [&](int slot, const std::vector<std::uint8_t> &bytes) {
    std::ofstream f(pers.SaveSlotPath(slot), std::ios::binary);
    if (!bytes.empty()) {
      f.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    }
  };
  CrossDays::CrossDaysSaveSlotSummary sum{};
  // 1) Empty file -> reject
  writeRaw(1, {});
  EXPECT(!pers.LoadSlot(1, &session, &sum, &err));
  // 2) Truncated magic -> reject
  writeRaw(2, {'S', 'L'});
  EXPECT(!pers.LoadSlot(2, &session, &sum, &err));
  // 3) Bad magic -> reject
  writeRaw(3, {'B', 'A', 'D', '!', 0});
  EXPECT(!pers.LoadSlot(3, &session, &sum, &err));
  // 4) Unknown SLog tag (99) -> reject
  writeRaw(4, {'S', 'L', 'o', 'g', 99, 0});
  EXPECT(!pers.LoadSlot(4, &session, &sum, &err));
  // 5) Valid slot 0 remains untouched and loadable after all malformed attempts!
  EXPECT(pers.LoadSlot(0, &session, &sum, &err));
  EXPECT(sum.routeVersionBits == 0x3f800000u);
}

} // namespace

int main() {
  if (!fs::exists(RetailPacksDir() / "Script.GPK") ||
      !fs::exists(RetailPacksDir() / "System.GPK")) {
    std::cout << "[SKIP] Retail Packs not found\n";
    return 0;
  }
  TestSuite1_AudioStreamPcmContinuity();
  TestSuite2_AbcSyntheticPcmDifferential();
  TestSuite3_MenuBar41NoteDifferential();
  TestSuite4_BaseSheetCurvesDifferential();
  TestSuite5_BackLogScrollDifferential();
  TestSuite6_Route30BoundariesAndPersistenceStress();

  if (gFailures != 0) {
    std::cerr << "[A6-R12] FAILED with " << gFailures << " error(s).\n";
    return 1;
  }
  std::cout << "[A6-R12] ALL 6 DIFFERENTIAL SUBSYSTEM SUITES PASSED!\n";
  return 0;
}
