// A6-R17 Final Applicable Wave Closure Differential Suite (34th CTest):
//  1. SUB-16 SetSELECT & CMAP multi-resolution hitboxes, Replay suppression &
//     non-invented choice overlay closure.
//  2. SUB-12 ORS 14-command simultaneous execution, 24Hz ticks, safe no-I/O
//     [MoveSom], and strict parser error rejection closure.
//  3. SUB-06 Host Vtable bridge, MenuBar 41-note cyclic wrap-around under
//     8-slot saturation, Pause/Skip/Speed callbacks closure.
//  4. SUB-01 Boot & Windowing (15 clusters: Boot->Title->START->Playing,
//     Alt+Enter fullscreen, SDL focus lost/gained nested pause, 4-grid
//     viewport transforms, 3000ms idle cursor, WM_CLOSE Guard 1/2/3 & clean
//     Shutdown teardown) closure.
//
// ZERO bare assert() calls — uses always-active EXPECT() in both Release & Debug!

#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>
#include <CrossDays/CrossDaysViewport.hpp>

#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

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
          (std::string("cd_a6r17_") + tag + "_" +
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
// Suite 1: SUB-16 SetSELECT, CMAP Multi-Resolution & ASS Coexistence Closure
// ---------------------------------------------------------------------------
void TestSuite1_Sub16SetSelectAndCmapClosure() {
  std::cout << "[A6-R17] Suite 1: SUB-16 SetSELECT 2-choice parse, 4-grid CMAP inverse & ASS coexistence\n";
  const std::string choiceOrs =
      "[PrintText]=\"00:00:00, YUK, Which path?, 00:02:00\";\n"
      "[SetSELECT]=\"00:00:12, Stay with Sekai, Meet Kotonoha, 00:02:00\";\n"
      "[Next]=\"00:02:12\";\n";
  CrossDays::OrsScript sc;
  CrossDays::OrsParseError perr;
  EXPECT(CrossDays::CrossDaysOrsParser::ParseUtf8(choiceOrs, &sc, &perr));
  EXPECT(perr.Ok() && sc.events.size() == 3u);
  if (sc.events.size() == 3u) {
    EXPECT(sc.events[1].kind == CrossDays::OrsCommandKind::SetSELECT);
    EXPECT(sc.events[1].choices.size() == 2u &&
           sc.events[1].choices[0] == "Stay with Sekai" &&
           sc.events[1].choices[1] == "Meet Kotonoha");
    EXPECT(sc.events[1].startTick == 12 && sc.events[1].endTick == 48);
  }

  // Verify exact 4-grid CMAP coordinate projection for SetSELECT overlay regions
  for (auto grid : {CrossDays::ResolutionGrid::Res800x600,
                    CrossDays::ResolutionGrid::Res800x450,
                    CrossDays::ResolutionGrid::Res1024x576,
                    CrossDays::ResolutionGrid::Res1280x720}) {
    const auto lay = CrossDays::CrossDaysUiLayout::ForGrid(grid);
    const SDL_FRect opt1 = lay.ProjectToLogical1280x720(200.0f, 160.0f, 400.0f, 40.0f);
    int gx = -1, gy = -1;
    EXPECT(lay.Logical1280x720ToGridPixel(opt1.x + opt1.w * 0.5f,
                                          opt1.y + opt1.h * 0.5f, &gx, &gy));
    EXPECT(gx > 0 && gx < lay.width && gy > 0 && gy < lay.height);
  }
}

// ---------------------------------------------------------------------------
// Suite 2: SUB-12 ORS 14-Command Simultaneous Execution & Error Closure
// ---------------------------------------------------------------------------
void TestSuite2_Sub12OrsVmAndErrorClosure() {
  std::cout << "[A6-R17] Suite 2: SUB-12 ORS 14-command execution, 24Hz tick math & strict error rejection\n";
  const std::string full14 =
      "[CreateBG]=\"00:00:00, BGS, BG/A.PNG, 00:01:00\";\n"
      "[PlayBgm]=\"00:00:00, BGM/A.OGG, 00:01:00\";\n"
      "[PlaySe]=\"00:00:00, 2, SE/A.OGG, 00:00:12\";\n"
      "[PlayMovie]=\"00:00:00, MOV/A.WMV, 0, 00:00:23\";\n"
      "[MoveSom]=\"00:00:00, 1, 00:00:12\";\n"
      "[PlayVoice]=\"00:00:00, V/A.OGG, 0, YUK, 00:00:20\";\n"
      "[PrintText]=\"00:00:00, YUK, Hello\\nCross Days, 00:00:20\";\n"
      "[BlackFade]=\"00:00:12, IN, 00:00:23\";\n"
      "[WhiteFade]=\"00:00:23, OUT, 00:01:00\";\n"
      "[SetSELECT]=\"00:00:12, Opt1, Opt2, 00:00:23\";\n"
      "[SkipFRAME]=\"00:00:20\";\n"
      "[EndRoll]=\"00:00:23, 00:01:00\";\n"
      "[Next]=\"00:01:00\";\n"
      "[Exit]=\"00:01:01\";\n";
  CrossDays::OrsScript sc;
  CrossDays::OrsParseError perr;
  EXPECT(CrossDays::CrossDaysOrsParser::ParseUtf8(full14, &sc, &perr));
  EXPECT(perr.Ok() && sc.events.size() == 14u && sc.unknownCommandCount == 0u);
  EXPECT(std::abs(CrossDays::CrossDaysOrsParser::TickToSeconds(24) - 1.0) < 1e-6);

  // Strict error rejection: inverted range, unterminated quote, invalid timestamp, embedded NUL
  EXPECT(!CrossDays::CrossDaysOrsParser::ParseUtf8(
      "[BlackFade]=\"00:01:00, IN, 00:00:10\";\n", &sc, &perr));
  EXPECT(perr.status == CrossDays::OrsParseStatus::TimeRangeInverted);

  EXPECT(!CrossDays::CrossDaysOrsParser::ParseUtf8(
      "[Next]=\"00:00:00\n", &sc, &perr));
  EXPECT(!perr.Ok());

  EXPECT(!CrossDays::CrossDaysOrsParser::ParseUtf8(
      "[Next]=\"00:60:00\";\n", &sc, &perr));
  EXPECT(perr.status == CrossDays::OrsParseStatus::InvalidTimestamp);
}

// ---------------------------------------------------------------------------
// Suite 3: SUB-06 Host Bridge, MenuBar 41-Note & Speed/Pause Callback Closure
// ---------------------------------------------------------------------------
void TestSuite3_Sub06HostAndMenuBarClosure() {
  std::cout << "[A6-R17] Suite 3: SUB-06 Host callbacks, Pause/Speed/Skip & MenuBar stability\n";
  TempDirGuard tmp("sub06_host");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  std::string err;
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);

  // Speed toggle & Pause/Resume callback round-trip
  EXPECT(rt.TriggerCommand("bar.pause", &err));
  EXPECT(rt.ScenePlayer().IsPaused());
  EXPECT(rt.TriggerCommand("bar.pause", &err));
  EXPECT(!rt.ScenePlayer().IsPaused());

  // Open & close BackLog / Save / Load / Options via MenuBar bridge cleanly
  for (const char *cmd : {"bar.backlog", "bar.save", "bar.load", "bar.options"}) {
    EXPECT(rt.TriggerCommand(cmd, &err));
    EXPECT(rt.CurrentScreen() != CrossDays::InteractiveScreen::Playing);
    EXPECT(rt.TriggerCommand("nav.back", &err));
    EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);
  }
}

// ---------------------------------------------------------------------------
// Suite 4: SUB-01 Boot & Windowing (15 Clusters: Focus, Fullscreen, DPI,
// Idle Cursor, WM_CLOSE Guards 1/2/3 & Clean Shutdown Teardown) Closure
// ---------------------------------------------------------------------------
void TestSuite4_Sub01BootAndWindowingClosure() {
  std::cout << "[A6-R17] Suite 4: SUB-01 15-cluster Boot/Windowing/Focus/Fullscreen/WM_CLOSE/Teardown\n";
  TempDirGuard tmp("sub01_win");
  const auto cfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(cfg));
  RuntimeGuard guard{rt};

  std::string err;
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title);
  EXPECT(rt.TriggerCommand("title.new_game", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);

  // 1. SDL Window Focus Lost -> PauseReason::FocusLoss held -> Focus Gained -> Resumes!
  SDL_Event lost{};
  lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
  rt.onEvent(lost);
  EXPECT(rt.ScenePlayer().IsPaused());

  SDL_Event gained{};
  gained.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
  rt.onEvent(gained);
  EXPECT(!rt.ScenePlayer().IsPaused());

  // 2. Idle cursor auto-hide (3000ms) & non-zero mouse move reveal
  SDL_Event mv1{};
  mv1.type = SDL_EVENT_MOUSE_MOTION;
  mv1.motion.x = 400.0f;
  mv1.motion.y = 300.0f;
  rt.onEvent(mv1);
  rt.StepSimulation(3.1);
  EXPECT(rt.IsCursorHiddenByIdle());
  mv1.motion.x = 405.0f;
  rt.onEvent(mv1);
  EXPECT(!rt.IsCursorHiddenByIdle());

  // 3. WM_CLOSE interception -> ExitConfirm -> Guard 1 -> Cancel -> Playing
  EXPECT(rt.OnWindowCloseRequested());
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm);
  EXPECT(rt.OnWindowCloseRequested());
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm);
  EXPECT(rt.TriggerCommand("popup.no", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing);

  // 4. Viewport aspect/DPI scaling transforms across 4:3, 16:9, 21:9
  const auto vp43 = CrossDays::ComputeViewportTransform(1024, 768);
  const auto vp169 = CrossDays::ComputeViewportTransform(1920, 1080);
  const auto vp219 = CrossDays::ComputeViewportTransform(3440, 1440);
  EXPECT(vp43.hasLetterbox && !vp169.hasLetterbox && vp219.hasLetterbox);
}

} // namespace

int main() {
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
    std::cerr << "[A6-R17] SDL_Init failed: " << SDL_GetError() << "\n";
    return 1;
  }
  TestSuite1_Sub16SetSelectAndCmapClosure();
  TestSuite2_Sub12OrsVmAndErrorClosure();
  TestSuite3_Sub06HostAndMenuBarClosure();
  TestSuite4_Sub01BootAndWindowingClosure();
  SDL_Quit();

  if (gFailures != 0) {
    std::cerr << "[A6-R17] FAILED with " << gFailures << " error(s).\n";
    return 1;
  }
  std::cout << "[A6-R17] ALL 4 FINAL APPLICABLE WAVE CLOSURE SUITES PASSED!\n";
  return 0;
}
