#include <CrossDays/CrossDaysAssetProvider.hpp>
#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>
#include <CrossDays/CrossDaysUiRenderPlans.hpp>

#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

bool Near(double a, double b, double eps = 1e-4) {
  return std::fabs(a - b) <= eps;
}

fs::path MakeTempDir(const char *tag) {
  const auto dir = fs::temp_directory_path() /
                   (std::string("cross-days-a6r3-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(dir);
  return dir;
}

SDL_Event MakeKeyEvent(SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE) {
  SDL_Event ev{};
  ev.type = SDL_EVENT_KEY_DOWN;
  ev.key.key = key;
  ev.key.mod = mod;
  ev.key.down = true;
  return ev;
}

// ===========================================================================
// INDEPENDENT REFERENCE MODEL #1:
// Exact CrossDays.exe 0x47c3f8 IEEE-754 speed table & FUN_004239a0 mute rule.
// Decoded directly from the 20 raw retail PE bytes — NEVER calls production
// helpers to compute expected values!
// ===========================================================================
struct IndependentSpeedOracle {
  static std::array<double, 5> DecodeRetailSpeedTableBytes() {
    static constexpr std::uint8_t kRaw0x47c3f8[20] = {
        0x00, 0x00, 0x80, 0x3f, // 1.0f  (MenuBar x1)
        0x00, 0x00, 0x00, 0x40, // 2.0f  (MenuBar x2)
        0x00, 0x00, 0x80, 0x40, // 4.0f  (MenuBar x4)
        0x00, 0x00, 0x40, 0x41, // 12.0f (MenuBar x16 -> actual 12x!)
        0x00, 0x00, 0xc0, 0x41, // 24.0f (MenuBar x32 -> actual 24x!)
    };
    std::array<double, 5> out{};
    for (std::size_t i = 0u; i < 5u; ++i) {
      float f = 0.0f;
      std::memcpy(&f, kRaw0x47c3f8 + i * 4u, sizeof(float));
      out[i] = static_cast<double>(f);
    }
    return out;
  }

  static bool ShouldMuteSceneAudio(double speed) {
    // Exact FUN_004239a0: fcom dword ptr [4.0f] -> mute when speed >= 4.0f
    return speed >= 4.0 - 1e-6;
  }
};

// ===========================================================================
// INDEPENDENT REFERENCE MODEL #2:
// Formal Choice Fade Timeline (CrossDays.exe FUN_00428300 + FILMENGINE.INI
// [FeedTime]="24" ticks = 1.0s at 24 fps).
// ===========================================================================
struct IndependentChoiceFadeSample {
  bool visible = false;
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
  std::uint8_t a = 0;
};

IndependentChoiceFadeSample OracleChoiceFade(int animState, double elapsedSec) {
  constexpr double kFeedSec = 24.0 / 24.0; // Exact FILMENGINE.INI [FeedTime]=24
  IndependentChoiceFadeSample s{};
  if (animState == 2) {
    // Unselected / cancel / timeout: #F0F0F0 fade [0, FeedTime)
    if (elapsedSec >= kFeedSec)
      return s;
    const double t = std::clamp(elapsedSec / kFeedSec, 0.0, 1.0);
    const auto a = static_cast<std::uint8_t>(
        std::clamp(std::lround((1.0 - t) * 255.0), 0L, 255L));
    if (a == 0u)
      return s;
    s.visible = true;
    s.r = 0xF0;
    s.g = 0xF0;
    s.b = 0xF0;
    s.a = a;
    return s;
  }
  if (animState == 3) {
    // Selected: hold solid #FE4A1F [0, FeedTime), then fade [FeedTime, 2*FeedTime)
    if (elapsedSec >= 2.0 * kFeedSec)
      return s;
    std::uint8_t a = 255u;
    if (elapsedSec >= kFeedSec) {
      const double t = std::clamp((elapsedSec - kFeedSec) / kFeedSec, 0.0, 1.0);
      a = static_cast<std::uint8_t>(
          std::clamp(std::lround((1.0 - t) * 255.0), 0L, 255L));
    }
    if (a == 0u)
      return s;
    s.visible = true;
    s.r = 0xFE;
    s.g = 0x4A;
    s.b = 0x1F;
    s.a = a;
    return s;
  }
  return s;
}

// ---------------------------------------------------------------------------
// Test 1: Speed Table (0x47c3f8), 24-FPS Master Clock, & Audio Mute >= 4.0f
// ---------------------------------------------------------------------------
void TestSpeedTableClocksAndAudioMute() {
  using namespace CrossDays;
  const auto oracleSpeeds = IndependentSpeedOracle::DecodeRetailSpeedTableBytes();
  Require(Near(oracleSpeeds[0], 1.0) && Near(oracleSpeeds[1], 2.0) &&
              Near(oracleSpeeds[2], 4.0) && Near(oracleSpeeds[3], 12.0) &&
              Near(oracleSpeeds[4], 24.0),
          "Independent IEEE-754 speed table decode sanity check failed");

  for (std::size_t i = 0u; i < 5u; ++i) {
    Require(Near(CrossDaysScenePlayer::kOriginalSpeedTable[i], oracleSpeeds[i]),
            "Production kOriginalSpeedTable diverges from CrossDays.exe 0x47c3f8 at idx " +
                std::to_string(i));
  }

  struct DummyRuntime final : public Kotonoha::Runtime {
    DummyRuntime()
        : Kotonoha::Runtime("CrossDaysA6R3Test", "0.1", "cross-days-a6r3-test") {}
    void init(Kotonoha::Engine &) override {}
    void render(Kotonoha::RendererRef, float) override {}
    void update() override {}
    bool onEvent(Kotonoha::EventRef) override { return false; }
  };

  Kotonoha::EngineOptions eo;
  eo.rendererOverride = "software";
  eo.persistSettings = false;
  eo.subtitleStylePath =
      (fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass").string();
  DummyRuntime dummyRt;
  Kotonoha::Engine engine(dummyRt, eo);

  // Synthetic 60-second scene to test 1x, 2x, 4x, 12x, 24x exact clock scaling!
  const std::string orsText =
      "[PrintText]=\"00:00:00, \x97\x45\x8B\x43, Test line, 00:59:00\";\r\n"
      "[Next]=\"01:00:00\";\r\n";
  OrsScript parsed;
  OrsParseError perr;
  Require(CrossDaysOrsParser::ParseCp932Bytes(
              reinterpret_cast<const std::uint8_t *>(orsText.data()),
              orsText.size(), &parsed, &perr),
          "Failed to parse synthetic ORS");

  CrossDaysSpeakerRegistry speakers;
  CrossDaysScenePlayer player(engine, nullptr, speakers);
  std::string err;
  Require(player.LoadParsedScript("Script/test_speed.ORS", parsed, &err, false),
          err);

  // Parameterized check over all 5 speeds + return to x1/x2!
  const std::vector<int> sequence = {0, 1, 2, 3, 4, 1, 0};
  double expectedPos = 0.0;
  for (int idx : sequence) {
    const double spd = oracleSpeeds[static_cast<std::size_t>(idx)];
    player.SetPlaybackRate(spd);
    Require(Near(player.PlaybackRate(), spd),
            "SetPlaybackRate clamped or diverged at speed " +
                std::to_string(spd));
    const bool expectMute = IndependentSpeedOracle::ShouldMuteSceneAudio(spd);
    Require(player.IsAudioMutedBySpeed() == expectMute,
            "Audio mute threshold diverged at speed " + std::to_string(spd));
    const auto tel = player.SnapshotTelemetry();
    Require(tel.audioMutedBySpeed == expectMute,
            "Telemetry audioMutedBySpeed mismatch");

    const double dt = 0.25;
    player.Advance(engine.GetRenderer(), dt);
    expectedPos += dt * spd;
    Require(Near(player.PositionSeconds(), expectedPos, 1e-3),
            "24-fps master clock did not advance at exact speed " +
                std::to_string(spd));
    const auto expectedTick = static_cast<Kotonoha_SceneTick>(
        std::llround(std::floor(expectedPos * 24.0 + 1e-9)));
    Require(player.SnapshotTelemetry().masterTick24Fps == expectedTick,
            "24-fps discrete tick mismatch at speed " + std::to_string(spd));
    Require(player.SnapshotTelemetry().unexpectedBackwardAudioRegressions == 0u,
            "Speed switch caused backward audio regression!");
  }
  player.Stop(false);
}

// ---------------------------------------------------------------------------
// Test 2: Independent Formal Choice Fade Timeline (Simultaneous + Sequential)
// ---------------------------------------------------------------------------
void TestFormalChoiceFadeTimelineAgainstOracle() {
  using namespace CrossDays;
  const double samples[] = {0.0, 0.25, 0.5, 0.75, 0.99, 1.0,
                            1.25, 1.5, 1.75, 1.99, 2.0, 2.5};
  for (double t : samples) {
    CrossDaysChoiceViewState st;
    st.activeResolution = ResolutionGrid::Res1280x720;
    st.autoMode = false;
    // Slot 0 selected (State 3: hold 1s + fade 1s), Slot 1 unselected (State 2: fade 1s)
    st.slots = {
        {"OptA", 3, t, false},
        {"OptB", 2, t, false},
    };
    const auto plan = CrossDaysUiRenderPlans::BuildChoicePlan(st);
    const auto expA = OracleChoiceFade(3, t);
    const auto expB = OracleChoiceFade(2, t);
    const std::size_t expectedOps =
        (expA.visible ? 1u : 0u) + (expB.visible ? 1u : 0u);
    Require(plan.ops.size() == expectedOps,
            "Choice fade op count mismatch at t=" + std::to_string(t));

    // When both visible (t < 1.0), exact FUN_00428f10 order: unselected FIRST, selected LAST!
    if (expB.visible && expA.visible) {
      Require(plan.ops[0].text == "OptB" && plan.ops[1].text == "OptA",
              "Draw order must emit unselected before selected at t=" +
                  std::to_string(t));
      Require(plan.ops[0].color.r == expB.r && plan.ops[0].color.g == expB.g &&
                  plan.ops[0].color.b == expB.b && plan.ops[0].alpha == expB.a,
              "Unselected State 2 fade mismatch at t=" + std::to_string(t));
      Require(plan.ops[1].color.r == expA.r && plan.ops[1].color.g == expA.g &&
                  plan.ops[1].color.b == expA.b && plan.ops[1].alpha == expA.a,
              "Selected State 3 hold mismatch at t=" + std::to_string(t));
    } else if (expA.visible) {
      Require(plan.ops[0].text == "OptA" && plan.ops[0].color.r == expA.r &&
                  plan.ops[0].color.g == expA.g &&
                  plan.ops[0].color.b == expA.b && plan.ops[0].alpha == expA.a,
              "Selected State 3 sequential fade mismatch at t=" +
                  std::to_string(t));
    }
  }
}

// ---------------------------------------------------------------------------
// Test 3: Live Runtime — 19 Original Shortcuts, Focus-Loss, Choice Re-Entry,
//         Pre-Hover (FUN_00428850), Same-Tick Click+Timeout, & Replay Guards
// ---------------------------------------------------------------------------
void TestRuntimeShortcutsFocusLossAndChoiceReentry() {
  using namespace CrossDays;
  const fs::path retailPacks = R"(D:\Cross Days - Retail Limpo\Packs)";
  if (!fs::exists(retailPacks / "Ini.gpk") ||
      !fs::exists(retailPacks / "System.GPK") ||
      !fs::exists(retailPacks / "Script.GPK")) {
    std::cout << "[SKIP] Retail packs absent; skipping live runtime portion.\n";
    return;
  }

  const fs::path work = MakeTempDir("runtime");
  CrossDaysLaunchConfig cfg;
  cfg.packsDir = retailPacks;
  cfg.documentsDir = work / "docs";
  cfg.configDir = work / "cfg";
  cfg.ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  cfg.stylesAssPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  cfg.headlessSmoke = true;
  cfg.skipIntro = true;

  Kotonoha::EngineOptions eo;
  eo.rendererOverride = "software";
  eo.persistSettings = false;
  eo.subtitleStylePath = cfg.stylesAssPath.string();
  CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, eo);
  struct Guard {
    CrossDaysGameRuntime &r;
    fs::path w;
    ~Guard() {
      r.Shutdown();
      std::error_code ec;
      fs::remove_all(w, ec);
    }
  } guard{rt, work};
  Require(rt.CurrentScreen() == InteractiveScreen::Title,
          "Expected Title screen with --skip-intro");

  std::string err;
  Require(rt.TriggerCommand("title.new_game", &err), err);
  Require(rt.CurrentScreen() == InteractiveScreen::Playing,
          "Expected Playing screen after New Game");

  // 3A. Bare SPACE toggles PAUSE (0x8001), NOT Skip!
  Require(!rt.ScenePlayer().IsPaused(), "Scene should start unpaused");
  Require(rt.onEvent(MakeKeyEvent(SDLK_SPACE)), "SPACE should be handled");
  Require(rt.ScenePlayer().IsPaused(),
          "Exact CrossDays.exe 0x412010: bare SPACE must PAUSE, not Skip!");
  Require(rt.onEvent(MakeKeyEvent(SDLK_SPACE)), "SPACE resume should work");
  Require(!rt.ScenePlayer().IsPaused(), "Second SPACE must resume playback");

  // Ctrl+P also toggles PAUSE (0x8001)
  Require(rt.onEvent(MakeKeyEvent(SDLK_P, SDL_KMOD_LCTRL)),
          "Ctrl+P should pause");
  Require(rt.ScenePlayer().IsPaused(), "Ctrl+P must pause");
  Require(rt.onEvent(MakeKeyEvent(SDLK_P, SDL_KMOD_LCTRL)),
          "Ctrl+P should resume");
  Require(!rt.ScenePlayer().IsPaused(), "Ctrl+P must resume");

  // 3B. Invented bare keys (S, L, B, 1, 2 without Ctrl) MUST NOT trigger!
  Require(!rt.onEvent(MakeKeyEvent(SDLK_S)),
          "Bare S must NOT open Save (original is Ctrl+S)");
  Require(!rt.onEvent(MakeKeyEvent(SDLK_L)),
          "Bare L must NOT open Load (original is Ctrl+L)");
  Require(!rt.onEvent(MakeKeyEvent(SDLK_B)),
          "Bare B must NOT open BackLog (original is Ctrl+B)");
  Require(!rt.onEvent(MakeKeyEvent(SDLK_1)),
          "Bare 1 must NOT trigger action without active choice");
  Require(rt.CurrentScreen() == InteractiveScreen::Playing,
          "Invented bare keys must leave screen on Playing");

  // 3C. Exact Ctrl+ shortcuts (0x412010 / 0x41523c)!
  // Enable Skip Unread so speeds & skip can be exercised cleanly.
  Require(rt.TriggerCommand("opt.skip_toggle", &err), err);
  Require(rt.onEvent(MakeKeyEvent(SDLK_4, SDL_KMOD_LCTRL)), "Ctrl+4 speed x4");
  Require(Near(rt.ScenePlayer().PlaybackRate(), 4.0) &&
              rt.ScenePlayer().IsAudioMutedBySpeed(),
          "Ctrl+4 must set 4.0x and mute scene audio");
  Require(rt.onEvent(MakeKeyEvent(SDLK_6, SDL_KMOD_LCTRL)), "Ctrl+6 speed x16->12x");
  Require(Near(rt.ScenePlayer().PlaybackRate(), 12.0) &&
              rt.ScenePlayer().IsAudioMutedBySpeed(),
          "Ctrl+6 must set exact retail 12.0x (NOT 16.0x) and mute audio");
  Require(rt.onEvent(MakeKeyEvent(SDLK_8, SDL_KMOD_LCTRL)), "Ctrl+8 speed x32->24x");
  Require(Near(rt.ScenePlayer().PlaybackRate(), 24.0) &&
              rt.ScenePlayer().IsAudioMutedBySpeed(),
          "Ctrl+8 must set exact retail 24.0x (NOT 32.0x) and mute audio");
  Require(rt.onEvent(MakeKeyEvent(SDLK_2, SDL_KMOD_LCTRL)), "Ctrl+2 speed x2");
  Require(Near(rt.ScenePlayer().PlaybackRate(), 2.0) &&
              !rt.ScenePlayer().IsAudioMutedBySpeed(),
          "Ctrl+2 must set 2.0x and unmute scene audio");
  Require(rt.onEvent(MakeKeyEvent(SDLK_1, SDL_KMOD_LCTRL)), "Ctrl+1 speed x1");
  Require(Near(rt.ScenePlayer().PlaybackRate(), 1.0), "Ctrl+1 must set 1.0x");

  const bool subBefore = rt.Options().textViewEnabled;
  Require(rt.onEvent(MakeKeyEvent(SDLK_C, SDL_KMOD_LCTRL)), "Ctrl+C captions");
  Require(rt.Options().textViewEnabled == !subBefore,
          "Ctrl+C must toggle TextView/Subtitles");
  Require(rt.onEvent(MakeKeyEvent(SDLK_C, SDL_KMOD_LCTRL)), "Ctrl+C restore");

  Require(rt.onEvent(MakeKeyEvent(SDLK_A, SDL_KMOD_LCTRL)), "Ctrl+A AUTO");
  Require(rt.IsAutoMode(), "Ctrl+A must toggle AUTO on");
  Require(rt.onEvent(MakeKeyEvent(SDLK_A, SDL_KMOD_LCTRL)), "Ctrl+A off");
  Require(!rt.IsAutoMode(), "Ctrl+A must toggle AUTO off");

  // Modal screens via Ctrl+S, Ctrl+L, Ctrl+B, Ctrl+O, Ctrl+M, Ctrl+T, Ctrl+E
  struct ShortcutModal {
    SDL_Keycode key;
    InteractiveScreen expected;
  };
  const ShortcutModal modals[] = {
      {SDLK_S, InteractiveScreen::Save},
      {SDLK_L, InteractiveScreen::Load},
      {SDLK_B, InteractiveScreen::BackLog},
      {SDLK_O, InteractiveScreen::Options},
      {SDLK_M, InteractiveScreen::RouteMap},
      {SDLK_T, InteractiveScreen::TitleConfirm},
      // A6-R8 proof (FUN_00414f40:94-98 + SystemMenu.dll setSystemInit(7)):
      // Ctrl+E opens SomCon (DAT_10025138); Ctrl+Q opens ExitConfirm (menu 9)!
      {SDLK_E, InteractiveScreen::SomCon},
      {SDLK_Q, InteractiveScreen::ExitConfirm},
  };
  for (const auto &m : modals) {
    Require(rt.onEvent(MakeKeyEvent(m.key, SDL_KMOD_LCTRL)),
            "Ctrl modal shortcut failed");
    Require(rt.CurrentScreen() == m.expected,
            "Ctrl modal shortcut navigated to wrong screen");
    Require(rt.TriggerCommand("nav.back", &err), err);
    Require(rt.CurrentScreen() == InteractiveScreen::Playing,
            "Failed to return to Playing from modal");
  }

  // 3D. Window Focus-Loss auto-pause & Focus-Gained resume (0x8010/0x8011)
  SDL_Event fl{};
  fl.type = SDL_EVENT_WINDOW_FOCUS_LOST;
  rt.onEvent(fl);
  Require(rt.ScenePlayer().IsPaused(),
          "Window focus loss must pause gameplay cleanly");
  const double posPaused = rt.ScenePlayer().PositionSeconds();
  rt.StepSimulation(0.5);
  Require(Near(rt.ScenePlayer().PositionSeconds(), posPaused, 1e-6),
          "Clock must NOT advance while paused by focus loss");
  SDL_Event fg{};
  fg.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
  rt.onEvent(fg);
  Require(!rt.ScenePlayer().IsPaused(),
          "Window focus gained must resume gameplay cleanly");

  // 3E. Choice activation immediate cursor pre-hover (FUN_00428850 + Slot 60)
  //     AND re-entry generation check (§7.2) on 01/01-00-A03 (2-option choice)!
  CrossDaysKtrfScene a03{};
  Kotonoha_KtrfError kerr{};
  Require(rt.Session().ResolveSceneKey("01/01-00-A03", &a03, &kerr),
          kerr.message);
  GameplayBridgeAdvanceReport rep{};
  Require(rt.Bridge().LoadAtCoordinate(a03.nodeIndex, a03.route, a03.scene,
                                       &rep, &err),
          err);
  Require(rep.scene.sceneKey == "01/01-00-A03",
          "Expected 01/01-00-A03, got " + rep.scene.sceneKey);
  rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
  // Pre-position mouse over RIGHT choice half BEFORE choice activates!
  rt.HoverLogical(960.0f, 680.0f);
  // Seek just before SetSELECT (47s+13/24 = 47.5416s) then advance into it
  rt.ScenePlayer().Seek(engine.GetRenderer(), 47.4);
  rt.StepSimulation(0.3);
  Require(rt.IsChoiceOverlayActive(),
          "Choice on 01/01-00-A03 should activate");
  Require(rt.ChoiceHoveredIndex() == 1,
          "Exact FUN_00428850: cursor already on right half must pre-hover option 1 on Frame 1!");

  // Decide option 1, then verify RE-ENTRY into the EXACT SAME (script, ordinal)
  // via Seek(0) -> Advance activates cleanly again (sceneLoadGeneration_ fix!)
  Require(rt.TriggerCommand("choice.1", &err), err);
  Require(rt.IsChoiceOverlayDecided() && rt.ChoiceLastDecision() == 1,
          "First decision should record option 1");
  const std::uint64_t genBefore = rt.ScenePlayer().SceneLoadGeneration();
  rt.ScenePlayer().Seek(engine.GetRenderer(), 47.4);
  Require(rt.ScenePlayer().SceneLoadGeneration() > genBefore,
          "Seek must bump sceneLoadGeneration_");
  rt.HoverLogical(320.0f, 680.0f); // Pre-hover LEFT option on re-entry!
  rt.StepSimulation(0.3);
  Require(rt.IsChoiceOverlayActive() && !rt.IsChoiceOverlayDecided(),
          "§7.2 RE-ENTRY BUG: re-entering same (script, ordinal) MUST re-activate choice!");
  Require(rt.ChoiceHoveredIndex() == 0,
          "Pre-hover on re-entry must highlight option 0!");

  // 3F. Same-tick click + timeout guard: click option 0 right before advancing
  //     past endTick (51s+13/24 = 51.5416s) -> MUST keep decision 0 & 1 SFX!
  rt.ClearUiSfxHistory();
  Require(rt.TriggerCommand("choice.0", &err), err);
  rt.StepSimulation(5.0); // crosses endTick immediately after click
  Require(rt.ChoiceLastDecision() == 0,
          "Same-tick/post-click timeout MUST NOT overwrite manual decision 0!");
  int selectSfxCount = 0;
  int cancelSfxCount = 0;
  for (const auto &rec : rt.UiSfxHistory()) {
    if (rec.kind == UiSfxKind::Select)
      ++selectSfxCount;
    if (rec.kind == UiSfxKind::Cancel)
      ++cancelSfxCount;
  }
  Require(selectSfxCount == 1 && cancelSfxCount == 0,
          "Expected exactly 1 SeSelect and 0 SeCancel on manual confirm");

  // 3G. Replay mode suppresses Ctrl+S, Ctrl+L, Ctrl+B, Ctrl+M (0x414f70!)
  Require(rt.TriggerCommand("bar.title", &err), err);
  Require(rt.TriggerCommand("popup.confirm_title", &err), err);
  const auto &repKeys = CrossDaysUiModels::CanonicalReplayKeys();
  Require(!repKeys.empty(), "CanonicalReplayKeys must not be empty");
  rt.Persistence().SetReplayUnlocked(repKeys[0], true);
  Require(rt.TriggerCommand("replay.play." + repKeys[0], &err), err);
  Require(rt.Bridge().IsReplayActive(), "Replay must be active");
  Require(!rt.onEvent(MakeKeyEvent(SDLK_S, SDL_KMOD_LCTRL)),
          "Ctrl+S must be blocked in Replay");
  Require(!rt.onEvent(MakeKeyEvent(SDLK_L, SDL_KMOD_LCTRL)),
          "Ctrl+L must be blocked in Replay");
  Require(!rt.onEvent(MakeKeyEvent(SDLK_B, SDL_KMOD_LCTRL)),
          "Ctrl+B must be blocked in Replay");
  Require(!rt.onEvent(MakeKeyEvent(SDLK_M, SDL_KMOD_LCTRL)),
          "Ctrl+M must be blocked in Replay");
  Require(rt.onEvent(MakeKeyEvent(SDLK_O, SDL_KMOD_LCTRL)),
          "Ctrl+O must remain allowed in Replay");
  Require(rt.CurrentScreen() == InteractiveScreen::Options,
          "Ctrl+O should open Options in Replay");
}

// ---------------------------------------------------------------------------
// Test 4: Independent KTRF 03/03-04-H00 Retail Quirk (session_bool[397])
// ---------------------------------------------------------------------------
void Test0304H00Bool397Branch() {
  using namespace CrossDays;
  const fs::path ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  CrossDaysKtrfSession sess;
  Kotonoha_KtrfError kerr{};
  Require(sess.OpenFile(ktrfPath.string().c_str(), true, &kerr), kerr.message);

  CrossDaysKtrfScene sc{};
  Require(sess.ResolveSceneKey("03/03-04-H00", &sc, &kerr), kerr.message);

  // Locate exact runtime session variable name for bool 397 cleanly
  std::string bool397Sym;
  for (const auto &[k, v] : sess.State().ExportSessionIntegers()) {
    if (k == "397" || k.find("397") != std::string::npos) {
      bool397Sym = k;
      break;
    }
  }
  Require(!bool397Sym.empty(),
          "Session bool 397 symbol not found in cross-days.ktnroute");

  auto evalWith = [&](bool b397, int choiceVal) -> std::string {
    CrossDaysKtrfSession s2;
    Require(s2.OpenFile(ktrfPath.string().c_str(), true, &kerr), kerr.message);
    CrossDaysKtrfScene cur{};
    Require(s2.ActivateNode(sc.nodeIndex, sc.route, sc.scene, &cur, &kerr),
            kerr.message);
    Require(s2.State().WriteSessionInt(bool397Sym, b397 ? 1 : 0, &kerr),
            kerr.message);
    int accepted = 0;
    if (choiceVal < 0) {
      (void)s2.CommitChoiceTimeout(&accepted, &kerr);
    } else {
      (void)s2.CommitChoice(choiceVal, &accepted, &kerr);
    }
    CrossDaysKtrfSession::StepResult sr{};
    Require(s2.Advance("ktrf:next", &sr, &kerr), kerr.message);
    return sr.scene.sceneKey;
  };
  const std::string f_c0 = evalWith(false, 0);
  const std::string f_c1 = evalWith(false, 1);
  const std::string f_cm = evalWith(false, -1);
  const std::string t_c0 = evalWith(true, 0);
  const std::string t_c1 = evalWith(true, 1);
  const std::string t_cm = evalWith(true, -1);
  Require(f_c0 == "03/03-04-H02" && f_c1 == "03/03-04-H02" &&
              f_cm == "03/03-04-H02",
          "03/03-04-H00 with bool[397]=0 must route to 03/03-04-H02 regardless of choice!");
  Require(t_c0 == "03/03-04-I20" && t_c1 == "03/03-04-I20" &&
              t_cm == "03/03-04-I20",
          "03/03-04-H00 with bool[397]=1 must route to 03/03-04-I20 regardless of choice!");
}

} // namespace

int main() {
  try {
    TestSpeedTableClocksAndAudioMute();
    std::cout << "[PASS] TestSpeedTableClocksAndAudioMute\n";
    TestFormalChoiceFadeTimelineAgainstOracle();
    std::cout << "[PASS] TestFormalChoiceFadeTimelineAgainstOracle\n";
    TestRuntimeShortcutsFocusLossAndChoiceReentry();
    std::cout << "[PASS] TestRuntimeShortcutsFocusLossAndChoiceReentry\n";
    Test0304H00Bool397Branch();
    std::cout << "[PASS] Test0304H00Bool397Branch\n";
    std::cout << "[OK] All A6-R3 Core Parity & Independent Reference Model tests passed!\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] " << ex.what() << "\n";
    return 1;
  }
}
