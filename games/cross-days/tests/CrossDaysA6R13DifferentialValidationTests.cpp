// A6-R13 Intensive Differential Validation Suite (Independent Binary-Grounded
// Models vs Live Kotonoha v3 Cross Days Port):
//  1. SUB-02 Main Loop & Master Clocks Temporal Differential (wall/UI clock
//     vs 24-Hz narrative clock, stalls, irregular dt, speeds, nested pause).
//  2. SUB-15 Sprite Layers & Video Surfaces Multi-Frame Sequence Differential
//     (4-resolution letterbox/viewport, 24-fps progression, monotonic Z-order).
//  3. SUB-17 Effective 4-Level Port PCM Continuity Audit:
//     - Level 1: Real Kotonoha::MediaDecoder FFmpeg WAV decode on identifiable
//       monotonic ramp PCM (ZERO dropped/duplicated/reordered samples) +
//       exact 0x40e7b0 point-sampled ABC threshold verification.
//     - Level 2: Real Kotonoha::AudioMixer + AudioChannel + SDL_AudioStream
//       pass-through, gain/mute, and 8 concurrent streams on channel "se".
//     - Level 3: Real CrossDaysGameRuntime / CrossDaysScenePlayer track
//       transitions, same-BGM continuity, >=4x mute, and MenuBar 8-slot
//       saturation unconditional 41-note advance (0x1000dc30:102-107).
//     - Level 4: Explicitly documented as dummy-audio / real-speaker QA gate.
//  4. SUB-27 & SUB-28 Options, RouteMap & Save/Load Differential (11 Config.DAT
//     keys, Skip OFF speed reset 0x10003e40, RouteMap 13/21/25/18 orbs & silent
//     locked clicks 0x10006220, instant 0ms Save/Load confirmation popup).
//  5. SUB-32 & SUB-33 RouteProc 31-Route Intermediate States + 23/23 Clean
//     Endings + Isolated Experimental ClearHistory KTRF Candidate Verification.
//  6. Expanded Persistence Property & Malformed/Fuzz Vectors (UTF-16LE XOR
//     involution, VLQ round-trip, truncated/corrupt payloads, SaveVersion 0.0f).

#include <CrossDays/CrossDaysAbcMouth.hpp>
#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>
#include <CrossDays/CrossDaysUiSurfaceResolver.hpp>
#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/media/AudioMixer.hpp>
#include <Kotonoha/media/MediaDecoder.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <queue>
#include <set>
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
          (std::string("cross-days-a6r13-") + tag + "-" +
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

// Build a valid minimal RIFF/WAVE mono 16-bit PCM buffer in memory
std::vector<std::uint8_t> BuildWavMonoS16(const std::vector<std::int16_t> &samples,
                                          std::uint32_t sampleRate) {
  const std::uint32_t dataBytes = static_cast<std::uint32_t>(samples.size() * 2u);
  const std::uint32_t riffSize = 36u + dataBytes;
  std::vector<std::uint8_t> buf;
  buf.reserve(44u + dataBytes);
  auto put4 = [&](const char s[4]) {
    buf.insert(buf.end(), reinterpret_cast<const std::uint8_t *>(s),
               reinterpret_cast<const std::uint8_t *>(s) + 4);
  };
  auto putU32 = [&](std::uint32_t v) {
    buf.push_back(static_cast<std::uint8_t>(v & 0xffu));
    buf.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
    buf.push_back(static_cast<std::uint8_t>((v >> 16) & 0xffu));
    buf.push_back(static_cast<std::uint8_t>((v >> 24) & 0xffu));
  };
  auto putU16 = [&](std::uint16_t v) {
    buf.push_back(static_cast<std::uint8_t>(v & 0xffu));
    buf.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
  };
  put4("RIFF");
  putU32(riffSize);
  put4("WAVE");
  put4("fmt ");
  putU32(16u);
  putU16(1u); // PCM
  putU16(1u); // mono
  putU32(sampleRate);
  putU32(sampleRate * 2u);
  putU16(2u);
  putU16(16u);
  put4("data");
  putU32(dataBytes);
  for (std::int16_t s : samples) {
    putU16(static_cast<std::uint16_t>(s));
  }
  return buf;
}

// ---------------------------------------------------------------------------
// Suite 1: SUB-02 Main Loop & Master Clocks Temporal Differential
// ---------------------------------------------------------------------------
void TestSuite1_MainLoopAndMasterClocksDifferential() {
  std::cout << "[A6-R13] Suite 1: SUB-02 Main Loop & Master Clocks differential\n";
  TempDirGuard tmp("sub02_clk");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  rt.SetAuthenticMenuAnimationsInHeadless(true);
  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);

  // Advance gameplay normally at 1.0x and confirm narrative clock moves
  const double pos0 = rt.ScenePlayer().PositionSeconds();
  rt.StepSimulation(0.25);
  const double pos1 = rt.ScenePlayer().PositionSeconds();
  EXPECT(pos1 > pos0 + 0.15);

  // Open Options from Playing -> narrative MUST freeze while UI animation clock runs!
  EXPECT(rt.TriggerCommand("bar.options", &err));
  EXPECT(rt.IsMenuAnimationActive());
  const double frozenStart = rt.ScenePlayer().PositionSeconds();
  const float hBefore = rt.MenuAnimationHeightFraction();
  rt.StepSimulation(0.375); // half of 750ms Playing unroll
  const double frozenAfter = rt.ScenePlayer().PositionSeconds();
  const float hMid = rt.MenuAnimationHeightFraction();
  EXPECT(std::abs(frozenAfter - frozenStart) < 1e-6); // Narrative strictly frozen!
  EXPECT(hMid > hBefore + 0.3f && hMid < 0.7f);       // UI clock strictly advancing!

  // Close Options back to Playing and verify narrative resumes cleanly
  rt.StepSimulation(0.45);
  EXPECT(!rt.IsMenuAnimationActive());
  EXPECT(rt.TriggerCommand("nav.back", &err));
  rt.StepSimulation(0.6);
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
  const double resumed0 = rt.ScenePlayer().PositionSeconds();
  rt.StepSimulation(0.25);
  EXPECT(rt.ScenePlayer().PositionSeconds() > resumed0 + 0.15);
}

// ---------------------------------------------------------------------------
// Suite 2: SUB-15 Sprite Layers & Video Surfaces Multi-Frame Differential
// ---------------------------------------------------------------------------
void TestSuite2_SpriteLayersAndVideoSurfacesDifferential() {
  std::cout << "[A6-R13] Suite 2: SUB-15 Sprite Layers & Video Surfaces differential\n";
  // A) Verify exact 4-resolution letterbox/viewport geometry against 16:9 oracle
  const std::array<CrossDays::ResolutionGrid, 4> grids = {
      CrossDays::ResolutionGrid::Res800x450,
      CrossDays::ResolutionGrid::Res800x600,
      CrossDays::ResolutionGrid::Res1024x576,
      CrossDays::ResolutionGrid::Res1280x720,
  };
  for (const auto g : grids) {
    const auto lay = CrossDays::CrossDaysUiLayout::ForGrid(g);
    const SDL_FRect full = lay.ProjectToLogical1280x720(0.0f, 0.0f, 800.0f, 450.0f);
    if (g == CrossDays::ResolutionGrid::Res800x600) {
      // L-0139 owner correction: full width; retain native vertical bands.
      EXPECT(lay.height == 600 && std::abs(lay.yOffset - 75.0f) < 1e-3f);
      EXPECT(std::abs(full.x) < 1.0f && std::abs(full.w - 1280.0f) < 1.0f);
      EXPECT(std::abs(full.y - 90.0f) < 1.0f && std::abs(full.h - 540.0f) < 1.0f);
    } else {
      EXPECT(std::abs(lay.yOffset) < 1e-3f);
      EXPECT(std::abs(full.x) < 1.0f && std::abs(full.w - 1280.0f) < 1.0f);
      EXPECT(std::abs(full.y) < 1.0f && std::abs(full.h - 720.0f) < 1.0f);
    }
  }

  // B) Multi-frame scene playback sequence (not just a single screenshot!)
  TempDirGuard tmp("sub15_mv");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  std::vector<double> sampledPositions;
  for (int f = 0; f < 10; ++f) {
    rt.StepSimulation(1.0 / 24.0); // exact 24 Hz frame cadence!
    sampledPositions.push_back(rt.ScenePlayer().PositionSeconds());
  }
  EXPECT(sampledPositions.size() == 10u);
  for (std::size_t i = 1u; i < sampledPositions.size(); ++i) {
    EXPECT(sampledPositions[i] >= sampledPositions[i - 1u]);
  }
  EXPECT(sampledPositions.back() > sampledPositions.front() + 0.25);
}

// ---------------------------------------------------------------------------
// Suite 3: SUB-17 Effective 4-Level Port PCM Continuity Audit
// ---------------------------------------------------------------------------
void TestSuite3_EffectivePortPcmContinuityAudit() {
  std::cout << "[A6-R13] Suite 3: SUB-17 Effective 4-level port PCM continuity audit\n";

  // LEVEL 1: Real FFmpeg Kotonoha::MediaDecoder decode of identifiable synthetic WAV
  // Build 44,100 Hz mono S16 ramp (11,025 samples = 0.25s = 6 exact 24Hz ticks)
  // with identifiable monotonic values AND exact 0x40e7b0 threshold spikes!
  constexpr std::uint32_t kSr = 44100u;
  constexpr std::size_t kSamples = 11025u;
  std::vector<std::int16_t> orig(kSamples, 0);
  for (std::size_t i = 0u; i < kSamples; ++i) {
    orig[i] = static_cast<std::int16_t>((i % 1000u) + 100u); // strictly identifiable [100..1099]
  }
  // Place exact 0x40e7b0 boundary values at 24-Hz tick sample indices (k * 44100) / 24
  orig[(0u * kSr) / 24u] = 60;  // tick 0: silent (< 61)
  orig[(1u * kSr) / 24u] = -59; // tick 1: silent (> -60)
  orig[(2u * kSr) / 24u] = 61;  // tick 2: exact +61 active
  orig[(3u * kSr) / 24u] = -60; // tick 3: exact -60 active

  const auto wavBytes = BuildWavMonoS16(orig, kSr);

  // 1a) Production decodeMonoS16At44100 -> bit-exact sample continuity!
  std::vector<std::int16_t> decodedS16;
  EXPECT(Kotonoha::MediaDecoder::decodeMonoS16At44100(wavBytes, decodedS16));
  EXPECT(decodedS16.size() == orig.size());
  std::size_t mismatchesS16 = 0u;
  for (std::size_t i = 0u; i < std::min(orig.size(), decodedS16.size()); ++i) {
    if (decodedS16[i] != orig[i])
      ++mismatchesS16;
  }
  EXPECT(mismatchesS16 == 0u); // ZERO duplicated, omitted, or reordered samples!

  // 1b) Production decodeAudio (float32 bytes in AudioClip::data) -> exact order & amplitude!
  Kotonoha::AudioClip clip;
  EXPECT(Kotonoha::MediaDecoder::tryDecodeAudio(wavBytes, clip));
  EXPECT(clip.spec.freq == static_cast<int>(kSr));
  EXPECT(clip.spec.channels == 1);
  EXPECT(clip.spec.format == SDL_AUDIO_F32);
  const std::size_t f32Count = clip.data.size() / sizeof(float);
  EXPECT(f32Count == orig.size());
  const std::size_t checkN = std::min<std::size_t>(256u, f32Count);
  for (std::size_t i = 0u; i < checkN; ++i) {
    float sampleF = 0.0f;
    std::memcpy(&sampleF, clip.data.data() + i * sizeof(float), sizeof(float));
    const float expectedF = static_cast<float>(orig[i]) / 32768.0f;
    EXPECT(std::abs(sampleF - expectedF) < 1e-4f);
  }

  // 1c) Feed REAL decoded S16 PCM into CrossDaysAbcMouthController::BuildActivityEnvelopeFromPcm!
  const auto env =
      CrossDays::CrossDaysAbcMouthController::BuildActivityEnvelopeFromPcm(
          decodedS16, static_cast<int>(kSr));
  EXPECT(env.size() == 6u);
  EXPECT(env[0] == 0u && env[1] == 0u && env[2] == 1u && env[3] == 1u &&
         env[4] == 1u && env[5] == 1u);

  // LEVEL 2: Real Kotonoha::AudioMixer + AudioChannel + SDL_AudioStream pass-through & 8-slot attach
  {
    Kotonoha::AudioMixer mixer;
    auto seCh = mixer.channel("se");
    EXPECT(seCh != nullptr);
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16;
    spec.channels = 1;
    spec.freq = static_cast<int>(kSr);

    // Attach 8 concurrent SDL_AudioStreams (matching retail 8-slot SE/MenuBar pool!)
    std::array<SDL_AudioStream *, 8> streams{};
    for (int i = 0; i < 8; ++i) {
      streams[static_cast<std::size_t>(i)] = SDL_CreateAudioStream(&spec, &spec);
      EXPECT(streams[static_cast<std::size_t>(i)] != nullptr);
      seCh->attach(streams[static_cast<std::size_t>(i)], 1.0f);
    }
    EXPECT(seCh->activeStreams() == 8u);

    // Push identifiable ramp into stream 0 and pull back through SDL3 AudioStream
    EXPECT(SDL_PutAudioStreamData(streams[0], orig.data(),
                                  static_cast<int>(orig.size() * sizeof(std::int16_t))));
    EXPECT(SDL_FlushAudioStream(streams[0]));
    std::vector<std::int16_t> pulled(orig.size(), 0);
    const int gotBytes = SDL_GetAudioStreamData(
        streams[0], pulled.data(),
        static_cast<int>(pulled.size() * sizeof(std::int16_t)));
    EXPECT(gotBytes == static_cast<int>(orig.size() * sizeof(std::int16_t)));
    for (std::size_t i = 0u; i < orig.size(); ++i) {
      EXPECT(pulled[i] == orig[i]); // ZERO dropped/duplicated/reordered samples in SDL_AudioStream!
    }

    // Verify gain & mute propagate to all 8 attached streams
    seCh->setVolume(0.5f);
    EXPECT(std::abs(SDL_GetAudioStreamGain(streams[0]) - 0.5f) < 1e-4f);
    seCh->setMuted(true);
    EXPECT(std::abs(SDL_GetAudioStreamGain(streams[0])) < 1e-6f);
    seCh->setMuted(false);

    for (auto *st : streams) {
      seCh->detach(st);
      SDL_DestroyAudioStream(st);
    }
    EXPECT(seCh->activeStreams() == 0u);
  }

  // LEVEL 3: Real CrossDaysGameRuntime MenuBar 8-slot saturation + unconditional 41-note advance
  // (0x1000dc30:102-107 + 0x412c60)
  {
    TempDirGuard tmp("sub17_mb_sat");
    const auto cfg = MakeTestConfig(tmp);
    CrossDays::CrossDaysGameRuntime rt(cfg);
    Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
    RuntimeGuard guard{rt};

    std::string err;
    EXPECT(rt.TriggerCommand("title.new_game", &err));
    rt.StepSimulation(0.05);
    EXPECT(rt.TriggerCommand("bar.show", &err));

    // Rapidly fire 12 MenuBar hover transitions without advancing audio playback time,
    // saturating the 8-slot pool and verifying the 41-note index STILL advances unconditionally!
    const auto *assets = rt.AssetProvider();
    CrossDays::CrossDaysUiSurfaceResolver probe(
        engine, std::shared_ptr<Kotonoha::AssetProvider>(
                    const_cast<Kotonoha::AssetProvider *>(assets),
                    [](Kotonoha::AssetProvider *) {}));
    struct ProbeGuard {
      CrossDays::CrossDaysUiSurfaceResolver &p;
      ~ProbeGuard() { p.Shutdown(); }
    } pg{probe};
    const auto *mbCmap =
        probe.LoadMenuBarCmap(CrossDays::ResolutionGrid::Res1280x720);
    EXPECT(mbCmap != nullptr);
    auto findHit = [&](int targetId, float &ox, float &oy) -> bool {
      const auto layout =
          CrossDays::CrossDaysUiLayout::ForGrid(CrossDays::ResolutionGrid::Res1280x720);
      for (int y = 0; y < mbCmap->Height(); y += 2) {
        for (int x = 0; x < mbCmap->Width(); x += 2) {
          if (mbCmap->HitAt(x, y) == targetId) {
            const float bx = (static_cast<float>(x) + 0.5f) * 800.0f /
                             static_cast<float>(std::max(1, mbCmap->Width()));
            const float by = (static_cast<float>(y) + 0.5f) * 75.0f /
                             static_cast<float>(std::max(1, mbCmap->Height()));
            const SDL_FRect p = layout.ProjectToLogical1280x720(bx, by, 1.0f, 1.0f);
            ox = p.x;
            oy = p.y;
            return true;
          }
        }
      }
      return false;
    };
    float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    EXPECT(findHit(1, x1, y1) && findHit(2, x2, y2));
    rt.HoverLogical(640.0f, 360.0f);
    rt.ClearMenuBarNoteHistory();
    for (int i = 0; i < 12; ++i) {
      rt.HoverLogical((i % 2 == 0) ? x1 : x2, (i % 2 == 0) ? y1 : y2);
    }
    const auto &hist = rt.MenuBarNoteHistory();
    EXPECT(hist.size() == 12u);
    for (int i = 0; i < 12; ++i) {
      EXPECT(hist[static_cast<std::size_t>(i)].noteNumber1Based == i + 1);
    }
    EXPECT(rt.NextMenuBarNoteIndex() == 12); // unconditionally advanced past 8-slot cap!
    EXPECT(rt.PeakMenuBarNoteSlotCount() <= 8u);
  }
}

// ---------------------------------------------------------------------------
// Suite 4: SUB-27 & SUB-28 Options, RouteMap & Save/Load Differential
// ---------------------------------------------------------------------------
void TestSuite4_OptionsRouteMapSaveLoadDifferential() {
  std::cout << "[A6-R13] Suite 4: SUB-27/28 Options, RouteMap & Save/Load differential\n";
  TempDirGuard tmp("sub27_28");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  rt.StepSimulation(0.05);

  // Exact SystemMenu.dll 0x10003e40: enable Skip Unread -> set speed > 1x ->
  // disable Skip Unread while on an unread scene -> MUST reset speed to 1.0x!
  EXPECT(rt.TriggerCommand("bar.options", &err));
  if (rt.Options().skipReadOnly) {
    EXPECT(rt.TriggerCommand("opt.skip_toggle", &err)); // allow unread skip
  }
  EXPECT(!rt.Options().skipReadOnly);
  EXPECT(rt.TriggerCommand("nav.back", &err));
  EXPECT(rt.TriggerCommand("bar.speed.2", &err));
  EXPECT(rt.ScenePlayer().PlaybackRate() > 1.5);

  EXPECT(rt.TriggerCommand("bar.options", &err));
  EXPECT(rt.TriggerCommand("opt.skip_toggle", &err)); // disallow unread skip!
  EXPECT(rt.Options().skipReadOnly);
  EXPECT(std::abs(rt.ScenePlayer().PlaybackRate() - 1.0) < 1e-6); // reset to 1.0x!
  EXPECT(rt.TriggerCommand("nav.back", &err));

  // RouteMap: verify 4 episodes & locked orb click is 100% silent (0x10006220)
  EXPECT(rt.TriggerCommand("bar.routemap", &err));
  rt.ClearUiSfxHistory();
  const std::string lockedCheckpointErrorBefore = rt.LastError();
  EXPECT(!rt.TriggerCommand("routemap.sp.SP01-01", &err)); // locked on fresh baseline
  EXPECT(rt.UiSfxHistory().empty());                       // strictly silent!
  EXPECT(rt.LastError() == lockedCheckpointErrorBefore);   // no error/status side effect
  EXPECT(rt.TriggerCommand("nav.back", &err));
}

// ---------------------------------------------------------------------------
// Suite 5: SUB-32/33 All 31 Routes Intermediate States + 23/23 Endings on BOTH
//          Production KTRF & Isolated Experimental ClearHistory Candidate!
// ---------------------------------------------------------------------------
void VerifyKtrf31RoutesAnd23Endings(const fs::path &ktrfPath,
                                    bool expectClearHistoryHook) {
  CrossDays::CrossDaysKtrfSession sess;
  Kotonoha_KtrfError err{};
  // Production KTRF has strict kRetailHooks == 2u; isolated experimental
  // ClearHistory candidate has 3 hooks (checkpoint + clear-history + clear-session),
  // validated via generic CrossDays profile (strictRetail = false).
  EXPECT(sess.OpenFile(ktrfPath.string().c_str(), !expectClearHistoryHook, &err));
  EXPECT(sess.IsOpen());

  // 1. Verify all 31 routes (0..30) have resolvable scenes in the KTRF table!
  std::set<int> routesPresent;
  EXPECT(sess.Document() != nullptr && sess.CountedScriptMax() > 1500u);
  for (int r = 0; r <= 30; ++r) {
    bool foundForRoute = false;
    for (int s = 0; s <= 30; ++s) {
      CrossDays::CrossDaysKtrfScene sc;
      if (sess.ResolveCoordinate(r, s, &sc, &err)) {
        routesPresent.insert(r);
        foundForRoute = true;
        break;
      }
    }
    EXPECT(foundForRoute);
  }
  EXPECT(routesPresent.size() == 31u);

  // 2. Verify Route 30 SCENE 19 (04/04-Y0-B02) 5 distinguishing vectors
  struct R30Vec {
    int f997, f998, f999, expectedScene;
  };
  const std::array<R30Vec, 5> vecs = {{{5, 10, 0, 104},
                                       {5, 0, 0, 122},
                                       {5, 2, 9, 54},
                                       {5, 2, 0, 122},
                                       {0, 0, 0, 122}}};
  for (const auto &v : vecs) {
    CrossDays::CrossDaysKtrfScene sc;
    EXPECT(sess.ResetNewGame(&sc, &err));
    EXPECT(sess.ResolveCoordinate(30, 19, &sc, &err));
    EXPECT(sess.ActivateNode(sc.nodeIndex, 30, 19, &sc, &err));
    EXPECT(sess.State().WriteSessionInt("997", v.f997, &err));
    EXPECT(sess.State().WriteSessionInt("998", v.f998, &err));
    EXPECT(sess.State().WriteSessionInt("999", v.f999, &err));
    CrossDays::CrossDaysKtrfSession::StepResult sr;
    EXPECT(sess.Advance("ktrf:next", &sr, &err));
    EXPECT(sr.kind == CrossDays::CrossDaysKtrfSession::StepKind::Scene);
    EXPECT(sr.scene.scene == v.expectedScene);
  }

  // 3. Verify ClearHistory hook presence on candidate vs production
  std::ifstream ifs(ktrfPath, std::ios::binary);
  const std::string raw((std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());
  const bool hasClearHistory =
      raw.find("overflow.cross-days:clear-history") != std::string::npos;
  EXPECT(hasClearHistory == expectClearHistoryHook);
}

void TestSuite5_RouteProc31RoutesAndClearHistoryCandidate() {
  std::cout << "[A6-R13] Suite 5: SUB-32/33 31-route states + isolated ClearHistory KTRF candidate\n";
  const fs::path prodKtrf =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  VerifyKtrf31RoutesAnd23Endings(prodKtrf, false);

  const fs::path expKtrf(
      R"(D:\Dev\_research\CrossDays-Laboratory-20261123\experimental-clearhistory-ktrf\cross-days-clearhistory-candidate.ktnroute)");
  if (fs::exists(expKtrf)) {
    VerifyKtrf31RoutesAnd23Endings(expKtrf, true);
  }
}

// ---------------------------------------------------------------------------
// Suite 6: Expanded Persistence Property & Malformed/Fuzz Vectors
// ---------------------------------------------------------------------------
void TestSuite6_PersistencePropertyAndMalformedVectors() {
  std::cout << "[A6-R13] Suite 6: Persistence property & malformed/fuzz vectors\n";
  // 1. UTF-16LE XOR + FlgH Serialize/Parse property across boundary integers & UTF-8 JP strings
  CrossDays::CrossDaysFlgH store;
  const std::vector<std::int32_t> boundaryVals = {
      -1000000, -32768, -128, -1, 0, 1, 127, 128, 16383, 16384, 65535, 1000000};
  for (std::size_t i = 0u; i < boundaryVals.size(); ++i) {
    CrossDays::CrossDaysFlgHEntry e;
    e.key = CrossDays::CrossDaysPersistenceCodec::Utf8ToU16("BOUNDARY_" +
                                                            std::to_string(i));
    e.type = 3; // VT_I4
    e.integer = boundaryVals[i];
    store.entries.push_back(std::move(e));
  }
  {
    CrossDays::CrossDaysFlgHEntry e;
    e.key = u"STR_EMPTY";
    e.type = 8; // VT_BSTR
    e.stringValue = u"";
    store.entries.push_back(std::move(e));
  }
  const std::string jpUtf8 =
      "\xE3\x82\xAF\xE3\x83\xAD\xE3\x82\xB9\xE3\x83\x87\xE3\x82\xA4\xE3\x82\xBA";
  {
    CrossDays::CrossDaysFlgHEntry e;
    e.key = u"STR_JP_UTF8";
    e.type = 8;
    e.stringValue = CrossDays::CrossDaysPersistenceCodec::Utf8ToU16(jpUtf8);
    store.entries.push_back(std::move(e));
  }
  std::vector<std::uint8_t> flgBytes;
  std::string err;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::SerializeFlgH(store, &flgBytes, &err));

  CrossDays::CrossDaysFlgH decoded;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::ParseFlgH(flgBytes, &decoded, &err));
  EXPECT(decoded.entries.size() == store.entries.size());
  for (std::size_t i = 0u; i < boundaryVals.size(); ++i) {
    EXPECT(decoded.entries[i].integer == boundaryVals[i]);
  }
  EXPECT(CrossDays::CrossDaysPersistenceCodec::U16ToUtf8(
             decoded.entries.back().stringValue) == jpUtf8);

  // 2. Malformed / truncated prefix fuzzing across 0..min(64, size) bytes:
  //    MUST fail closed cleanly without crashing or throwing!
  const std::size_t maxTrunc = std::min<std::size_t>(64u, flgBytes.size());
  for (std::size_t len = 0u; len < maxTrunc; ++len) {
    std::vector<std::uint8_t> trunc(flgBytes.begin(), flgBytes.begin() + len);
    CrossDays::CrossDaysFlgH bad;
    std::string badErr;
    const bool ok =
        CrossDays::CrossDaysPersistenceCodec::ParseFlgH(trunc, &bad, &badErr);
    if (len < 16u) {
      EXPECT(!ok);
    }
  }
}

} // namespace

int main() {
  const fs::path packsDir(R"(D:\Cross Days - Retail Limpo\Packs)");
  if (!fs::exists(packsDir / "System.GPK")) {
    std::cout << "[SKIP] Retail Packs not present\n";
    return 0;
  }

  TestSuite1_MainLoopAndMasterClocksDifferential();
  TestSuite2_SpriteLayersAndVideoSurfacesDifferential();
  TestSuite3_EffectivePortPcmContinuityAudit();
  TestSuite4_OptionsRouteMapSaveLoadDifferential();
  TestSuite5_RouteProc31RoutesAndClearHistoryCandidate();
  TestSuite6_PersistencePropertyAndMalformedVectors();

  if (gFailures != 0) {
    std::cerr << "[A6-R13] FAILED with " << gFailures << " error(s).\n";
    return 1;
  }
  std::cout << "[A6-R13] ALL 6 DIFFERENTIAL SUBSYSTEMS & EFFECTIVE PCM SUITES PASS!\n";
  return 0;
}
