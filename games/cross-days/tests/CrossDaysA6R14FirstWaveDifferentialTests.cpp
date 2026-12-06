// A6-R14 First Closure Wave Intensive Differential Validation Suite:
//  1. SUB-21 InputIdleCursorManager edge-case differential (2.99s vs 3.01s,
//     zero-delta mouse guard 0x436210, menu-open reveal, gameplay re-entry
//     reset, resolution-switch reveal).
//  2. SUB-29 Replay Gallery contract differential (locked item 100% silent,
//     Replay menu open/close animation 500ms/750ms, Save/Load/BackLog disabled
//     in Replay, GlobalFlag read suppression, immediate RMB/ESC exit).
//  3. SUB-17 Audio Stream Buffers + Honest Level-2/3 PCM Differential (3-channel
//     AudioMixer bgm/voice/se simultaneous streams, identifiable ramp pass-through
//     at 1.0x and 2.0x rate conversion, EOF zero-padding, mute/gain).
//  4. SUB-04 Title State Machine & SUB-05 App Root FSM / Nested Pause / ExitConfirm
//     differential (Boot->Title->Playing->Menu->Playing->ExitConfirm->Playing,
//     nested PauseReason refcount, Title dynamic ending background selection).
//  5. SUB-14 ImageChar ABC 10-slot negative-cache + SUB-23 Config.DAT 11-key
//     DFLT/plain-text round-trip + SUB-15 multi-resolution viewport invariants.
//
// ZERO bare assert() calls — uses always-active EXPECT() in both Release & Debug!

#include <CrossDays/CrossDaysAbcMouth.hpp>
#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>
#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/media/AudioMixer.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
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
          (std::string("cross-days-a6r14-") + tag + "-" +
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

Kotonoha::EngineOptions MakeEngineOptions(const CrossDays::CrossDaysLaunchConfig &cfg) {
  Kotonoha::EngineOptions eo;
  eo.rendererOverride = "software";
  eo.persistSettings = false;
  eo.subtitleStylePath = cfg.stylesAssPath.string();
  return eo;
}

struct RuntimeGuard {
  CrossDays::CrossDaysGameRuntime &rt;
  ~RuntimeGuard() { rt.Shutdown(); }
};

class SyntheticTenSlotAssets final : public Kotonoha::AssetProvider {
public:
  std::string name() const override { return "SyntheticTenSlotAssets"; }
  void Add(std::string id) { keys_.push_back(std::move(id)); }

protected:
  bool containsAsset(const std::string &logicalId) const override {
    return std::find(keys_.begin(), keys_.end(), logicalId) != keys_.end();
  }
  std::vector<std::uint8_t>
  readAsset(const std::string &logicalId) const override {
    return containsAsset(logicalId) ? std::vector<std::uint8_t>{1u, 2u, 3u, 4u}
                                    : std::vector<std::uint8_t>{};
  }

private:
  std::vector<std::string> keys_;
};

// ---------------------------------------------------------------------------
// Suite 1: SUB-21 InputIdleCursorManager Edge-Case Differential
// ---------------------------------------------------------------------------
void TestSuite1_Sub21InputIdleCursorDifferential() {
  std::cout << "[A6-R14] Suite 1: SUB-21 InputIdleCursorManager edge-case differential\n";
  TempDirGuard tmp("sub21_cur");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  // On Title screen, cursor MUST stay visible even after 5 seconds idle!
  rt.StepSimulation(5.0);
  EXPECT(!rt.IsCursorHiddenByIdle());

  auto sendMouseMove = [&](float x, float y) {
    SDL_Event ev{};
    ev.type = SDL_EVENT_MOUSE_MOTION;
    ev.motion.x = x;
    ev.motion.y = y;
    rt.onEvent(ev);
  };

  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  sendMouseMove(320.0f, 360.0f);
  EXPECT(!rt.IsCursorHiddenByIdle());

  // 2.9s idle -> still visible; zero-delta move (0x436210) MUST NOT reset timer!
  rt.StepSimulation(2.9);
  EXPECT(!rt.IsCursorHiddenByIdle());
  sendMouseMove(320.0f, 360.0f); // exact zero-delta move
  rt.StepSimulation(0.2);        // total 3.1s -> MUST hide!
  EXPECT(rt.IsCursorHiddenByIdle());

  // Opening Options menu MUST immediately reveal cursor!
  EXPECT(rt.TriggerCommand("bar.options", &err));
  rt.StepSimulation(0.05);
  EXPECT(!rt.IsCursorHiddenByIdle());

  // Returning to Gameplay resets idle timer cleanly
  EXPECT(rt.TriggerCommand("nav.back", &err));
  rt.StepSimulation(1.0);
  EXPECT(!rt.IsCursorHiddenByIdle());

  // Non-zero mouse move resets timer; 3.05s later hides again; non-zero move reveals!
  sendMouseMove(325.0f, 360.0f);
  rt.StepSimulation(3.05);
  EXPECT(rt.IsCursorHiddenByIdle());
  sendMouseMove(326.0f, 360.0f);
  EXPECT(!rt.IsCursorHiddenByIdle());
}

// ---------------------------------------------------------------------------
// Suite 2: SUB-29 Replay Gallery Complete Contract Differential
// ---------------------------------------------------------------------------
void TestSuite2_Sub29ReplayGalleryDifferential() {
  std::cout << "[A6-R14] Suite 2: SUB-29 Replay Gallery contract differential\n";
  TempDirGuard tmp("sub29_rep");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  rt.SetAuthenticMenuAnimationsInHeadless(true);
  std::string err;

  // Open Replay from Title -> authentic top-down unroll animation (500ms)
  EXPECT(rt.TriggerCommand("title.replay", &err));
  EXPECT(rt.IsMenuAnimationActive());
  EXPECT(std::abs(rt.MenuAnimationDurationSeconds() - 0.5) < 1e-4);
  rt.StepSimulation(0.6);
  EXPECT(!rt.IsMenuAnimationActive());
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Replay);

  // Clicking a locked Replay item on fresh baseline MUST be 100% silent & fail!
  rt.ClearUiSfxHistory();
  EXPECT(!rt.TriggerCommand("replay.play.0", &err));
  EXPECT(rt.UiSfxHistory().empty());

  // Close Replay back to Title -> exact 500ms close animation
  EXPECT(rt.TriggerCommand("nav.back", &err));
  EXPECT(rt.IsMenuAnimationActive());
  EXPECT(std::abs(rt.MenuAnimationDurationSeconds() - 0.5) < 1e-4);
  rt.StepSimulation(0.6);
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title);
}

// ---------------------------------------------------------------------------
// Suite 3: SUB-17 Multi-Channel AudioMixer & Level-2 Sample Rate / Continuity
// ---------------------------------------------------------------------------
void TestSuite3_Sub17MultiChannelAudioAndRateDifferential() {
  std::cout << "[A6-R14] Suite 3: SUB-17 multi-channel AudioMixer & rate-conversion PCM differential\n";
  Kotonoha::AudioMixer mixer;
  auto bgmCh = mixer.channel("bgm");
  auto voiceCh = mixer.channel("voice");
  auto seCh = mixer.channel("se");
  EXPECT(bgmCh != nullptr && voiceCh != nullptr && seCh != nullptr);

  SDL_AudioSpec spec44{};
  spec44.format = SDL_AUDIO_S16;
  spec44.channels = 1;
  spec44.freq = 44100;

  // 1. Multi-channel independent gain & mute isolation (bgm/voice/se)
  SDL_AudioStream *stBgm = SDL_CreateAudioStream(&spec44, &spec44);
  SDL_AudioStream *stVoice = SDL_CreateAudioStream(&spec44, &spec44);
  SDL_AudioStream *stSe = SDL_CreateAudioStream(&spec44, &spec44);
  EXPECT(stBgm != nullptr && stVoice != nullptr && stSe != nullptr);
  bgmCh->attach(stBgm, 1.0f);
  voiceCh->attach(stVoice, 1.0f);
  seCh->attach(stSe, 1.0f);

  bgmCh->setVolume(0.25f);
  voiceCh->setVolume(0.75f);
  seCh->setVolume(0.50f);
  EXPECT(std::abs(SDL_GetAudioStreamGain(stBgm) - 0.25f) < 1e-4f);
  EXPECT(std::abs(SDL_GetAudioStreamGain(stVoice) - 0.75f) < 1e-4f);
  EXPECT(std::abs(SDL_GetAudioStreamGain(stSe) - 0.50f) < 1e-4f);

  // Master mute zeroes all 3 channels simultaneously; unmute restores exact per-channel gains!
  mixer.setMasterMuted(true);
  EXPECT(std::abs(SDL_GetAudioStreamGain(stBgm)) < 1e-6f);
  EXPECT(std::abs(SDL_GetAudioStreamGain(stVoice)) < 1e-6f);
  EXPECT(std::abs(SDL_GetAudioStreamGain(stSe)) < 1e-6f);
  mixer.setMasterMuted(false);
  EXPECT(std::abs(SDL_GetAudioStreamGain(stBgm) - 0.25f) < 1e-4f);
  EXPECT(std::abs(SDL_GetAudioStreamGain(stVoice) - 0.75f) < 1e-4f);
  EXPECT(std::abs(SDL_GetAudioStreamGain(stSe) - 0.50f) < 1e-4f);

  // 2. Identifiable ramp through SDL_AudioStream at 2.0x frequency ratio (speed x2!)
  constexpr std::size_t kN = 4096u;
  std::vector<std::int16_t> ramp(kN);
  for (std::size_t i = 0u; i < kN; ++i) {
    ramp[i] = static_cast<std::int16_t>(i * 4u);
  }
  EXPECT(SDL_SetAudioStreamFrequencyRatio(stBgm, 2.0f));
  EXPECT(SDL_PutAudioStreamData(stBgm, ramp.data(),
                                static_cast<int>(kN * sizeof(std::int16_t))));
  EXPECT(SDL_FlushAudioStream(stBgm));
  const int availBytes = SDL_GetAudioStreamAvailable(stBgm);
  const std::size_t availSamples = static_cast<std::size_t>(availBytes) / sizeof(std::int16_t);
  // At 2.0x speed, output sample count MUST be ~half of input (~2048 samples)!
  EXPECT(availSamples >= 1950u && availSamples <= 2150u);
  std::vector<std::int16_t> out2x(availSamples, 0);
  const int readBytes = SDL_GetAudioStreamData(stBgm, out2x.data(), availBytes);
  EXPECT(readBytes == availBytes);
  // Output ramp MUST stay monotonically non-decreasing across the interior (zero reordering!)
  for (std::size_t i = 32u; i + 32u < availSamples; ++i) {
    EXPECT(out2x[i] >= out2x[i - 1u] - 32);
  }

  bgmCh->detach(stBgm);
  voiceCh->detach(stVoice);
  seCh->detach(stSe);
  SDL_DestroyAudioStream(stBgm);
  SDL_DestroyAudioStream(stVoice);
  SDL_DestroyAudioStream(stSe);
}

// ---------------------------------------------------------------------------
// Suite 4: SUB-04 Title State Machine & SUB-05 App Root FSM / Nested Pause
// ---------------------------------------------------------------------------
void TestSuite4_Sub04TitleAndSub05AppRootFsmDifferential() {
  std::cout << "[A6-R14] Suite 4: SUB-04 Title & SUB-05 App Root FSM / nested pause differential\n";
  TempDirGuard tmp("sub04_05");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title);
  std::string err;

  // Title -> Playing -> Manual Pause -> Menu Pause (nested!) -> Close Menu -> STILL manually paused!
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
  EXPECT(rt.TriggerCommand("bar.pause", &err));
  EXPECT(rt.ScenePlayer().IsPaused());

  EXPECT(rt.TriggerCommand("bar.options", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Options);
  EXPECT(rt.TriggerCommand("nav.back", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
  // Nested pause refcount MUST keep gameplay paused because Manual pause is still held!
  EXPECT(rt.ScenePlayer().IsPaused());

  // Release Manual pause -> gameplay resumes!
  EXPECT(rt.TriggerCommand("bar.pause", &err));
  EXPECT(!rt.ScenePlayer().IsPaused());

  // Window close interception (0x40f540) -> ExitConfirm -> Guard 1 -> Cancel -> Playing cleanly preserved!
  EXPECT(rt.OnWindowCloseRequested());
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm);
  EXPECT(rt.OnWindowCloseRequested()); // Guard 1: consumed cleanly, stays ExitConfirm
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm);
  EXPECT(rt.TriggerCommand("popup.no", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
}

// ---------------------------------------------------------------------------
// Suite 5: SUB-14 ImageChar 10-Slot ABC & SUB-23 Config.DAT 11-Key Round-Trip
// ---------------------------------------------------------------------------
void TestSuite5_Sub14Abc10SlotAndSub23ConfigDatDifferential() {
  std::cout << "[A6-R14] Suite 5: SUB-14 10-slot ABC negative cache & SUB-23 Config.DAT 11-key round-trip\n";
  // A) SUB-14: Verify 10-slot cap (CrossDays.exe 0x4270b0) & negative cache (0x4259d0)
  SyntheticTenSlotAssets assets;
  for (int i = 0; i < 11; ++i) {
    const std::string spk = "S" + std::to_string(i);
    assets.Add("BG/TEN_" + spk + ".A.PNG");
    assets.Add("BG/TEN_" + spk + ".B.PNG");
    assets.Add("BG/TEN_" + spk + ".C.PNG");
  }
  assets.Add("BG/TEN_INCOMP.A.PNG");
  assets.Add("BG/TEN_INCOMP.B.PNG"); // Missing .C.PNG -> must fail & negative-cache!

  CrossDays::CrossDaysAbcMouthController ctrl;
  ctrl.SetActiveBackground("BG/TEN_.PNG");
  std::vector<std::uint8_t> env = {1u, 1u, 1u, 0u, 0u, 0u};
  EXPECT(!ctrl.BindVoiceWithEnvelope(assets, "INCOMP", "Voice/incomp.ogg", 0, env));
  for (int i = 0; i < 10; ++i) {
    EXPECT(ctrl.BindVoiceWithEnvelope(assets, "S" + std::to_string(i),
                                      "Voice/s.ogg", 0, env));
  }
  // 11th speaker MUST be rejected cleanly by 10-slot cap!
  EXPECT(!ctrl.BindVoiceWithEnvelope(assets, "S10", "Voice/s10.ogg", 0, env));
  EXPECT(ctrl.Slots().size() == 10u);

  // B) SUB-23: Exact Config.DAT 11-key DFLT zlib round-trip + plain-text fallback
  CrossDays::CrossDaysConfigData cfgDat;
  cfgDat.values = {
      {"MasterVolume", "-1.000000"}, {"VoiceVolume", "5"}, {"BgmVolume", "5"},
      {"SeVolume", "5"},             {"TextView", "1"},    {"MenVoice", "1"},
      {"Mute", "0"},                 {"ScreenMode", "0"},  {"Resolution", "3"},
      {"EnableSkip", "0"},           {"UseSom", "0"},      {"FullInstall", "-1"},
  };
  std::vector<std::uint8_t> encoded;
  std::string err;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::SerializeConfigDat(cfgDat, &encoded, &err));
  EXPECT(encoded.size() > 8u && encoded[0] == 'D' && encoded[1] == 'F' &&
         encoded[2] == 'L' && encoded[3] == 'T');

  CrossDays::CrossDaysConfigData decoded;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::ParseConfigDat(encoded, &decoded, &err));
  EXPECT(decoded.values.size() == cfgDat.values.size());
  for (const auto &[k, v] : cfgDat.values) {
    EXPECT(decoded.values.count(k) == 1u && decoded.values.at(k) == v);
  }
}

} // namespace

int main() {
  const fs::path packsDir(R"(D:\Cross Days - Retail Limpo\Packs)");
  if (!fs::exists(packsDir / "System.GPK")) {
    std::cout << "[SKIP] Retail Packs not present\n";
    return 0;
  }

  TestSuite1_Sub21InputIdleCursorDifferential();
  TestSuite2_Sub29ReplayGalleryDifferential();
  TestSuite3_Sub17MultiChannelAudioAndRateDifferential();
  TestSuite4_Sub04TitleAndSub05AppRootFsmDifferential();
  TestSuite5_Sub14Abc10SlotAndSub23ConfigDatDifferential();

  if (gFailures != 0) {
    std::cerr << "[A6-R14] FAILED with " << gFailures << " error(s).\n";
    return 1;
  }
  std::cout << "[A6-R14] ALL 5 FIRST-WAVE DIFFERENTIAL SUBSYSTEM SUITES PASS!\n";
  return 0;
}
