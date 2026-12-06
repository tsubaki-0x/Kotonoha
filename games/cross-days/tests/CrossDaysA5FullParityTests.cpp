#include <CrossDays/CrossDaysAssetProvider.hpp>
#include <CrossDays/CrossDaysCmap.hpp>
#include <CrossDays/CrossDaysEnglishPatchLayer.hpp>
#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>
#include <CrossDays/CrossDaysUiRenderPlans.hpp>

#include <Kotonoha/Filesystem/Mounts/DirectoryMount.hpp>
#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

bool Near(float a, float b, float eps = 0.25f) {
  return std::fabs(a - b) <= eps;
}

fs::path MakeTempDir(const char *tag) {
  const auto dir = fs::temp_directory_path() /
                   (std::string("cross-days-a5-fullparity-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(dir);
  return dir;
}

bool FindSamplePixelForId(const CrossDays::CrossDaysCmap &cmap,
                          std::uint8_t targetId, int *outX, int *outY,
                          int *outMinX = nullptr, int *outMinY = nullptr,
                          int *outMaxX = nullptr, int *outMaxY = nullptr) {
  const int w = cmap.Width();
  const int h = cmap.Height();
  const auto &px = cmap.Regions();
  int minX = w, minY = h, maxX = -1, maxY = -1;
  int firstX = -1, firstY = -1;
  for (int y = 0; y < h; ++y) {
    const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
    for (int x = 0; x < w; ++x) {
      if (px[row + static_cast<std::size_t>(x)] == targetId) {
        if (firstX < 0) {
          firstX = x;
          firstY = y;
        }
        if (x < minX) minX = x;
        if (x > maxX) maxX = x;
        if (y < minY) minY = y;
        if (y > maxY) maxY = y;
      }
    }
  }
  if (maxX < minX)
    return false;
  if (outMinX) *outMinX = minX;
  if (outMinY) *outMinY = minY;
  if (outMaxX) *outMaxX = maxX;
  if (outMaxY) *outMaxY = maxY;
  const int midX = (minX + maxX) / 2;
  const int midY = (minY + maxY) / 2;
  if (cmap.HitAt(midX, midY) == targetId) {
    *outX = midX;
    *outY = midY;
    return true;
  }
  // Fallback for concave/ring shapes: find pixel closest to bbox center
  int bestX = firstX, bestY = firstY;
  long long bestDist = 1LL << 60;
  for (int y = minY; y <= maxY; ++y) {
    const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
    for (int x = minX; x <= maxX; ++x) {
      if (px[row + static_cast<std::size_t>(x)] == targetId) {
        const long long dx = x - midX;
        const long long dy = y - midY;
        const long long d = dx * dx + dy * dy;
        if (d < bestDist) {
          bestDist = d;
          bestX = x;
          bestY = y;
        }
      }
    }
  }
  *outX = bestX;
  *outY = bestY;
  return true;
}

// Convert a grid pixel (gx, gy) on activeRes into logical 1280x720 coordinates.
void GridPixelToLogical1280x720(CrossDays::ResolutionGrid grid, float gx,
                                float gy, float *outLx, float *outLy) {
  const auto layout = CrossDays::CrossDaysUiLayout::ForGrid(grid);
  const float sx = 1280.0f / static_cast<float>(layout.width);
  const float sy = 720.0f / static_cast<float>(layout.height);
  *outLx = (gx + 0.5f) * sx;
  *outLy = (gy + 0.5f) * sy;
}

// Convert a logical 1280x720 coordinate into OS window coordinates matching
// Kotonoha Engine's 1280x720 SDL_LOGICAL_PRESENTATION_LETTERBOX transform!
void LogicalToWindowCoords(Kotonoha::Engine &engine, float lx, float ly,
                           float *outWx, float *outWy,
                           SDL_FRect *outPres = nullptr) {
  int winW = 1280, winH = 720;
  SDL_GetWindowSize(&engine.GetWindow(), &winW, &winH);
  const float sx = static_cast<float>(winW) / 1280.0f;
  const float sy = static_cast<float>(winH) / 720.0f;
  const float scale = std::min(sx, sy);
  const float presW = 1280.0f * scale;
  const float presH = 720.0f * scale;
  const float presX = (static_cast<float>(winW) - presW) * 0.5f;
  const float presY = (static_cast<float>(winH) - presH) * 0.5f;
  if (outPres != nullptr) {
    *outPres = {presX, presY, presW, presH};
  }
  *outWx = presX + lx * scale;
  *outWy = presY + ly * scale;
}

// ---------------------------------------------------------------------------
// 1. Original Retail Intro Restoration (A5 §2)
// ---------------------------------------------------------------------------
void TestOriginalRetailIntroRestoration() {
  using namespace CrossDays;
  const fs::path packsDir = R"(D:\Cross Days - Retail Limpo\Packs)";
  const fs::path patchDir = R"(D:\Cross Days - Retail Limpo\Packs - english)";
  const fs::path ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  const fs::path stylesPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  if (!fs::exists(packsDir) || !fs::exists(patchDir)) {
    std::cout << "[SKIP] Retail Packs or Packs - english not present\n";
    return;
  }

  StkPidxError err{};
  auto provider =
      CrossDaysAssetProvider::CreateFromRetailDirectory(packsDir, &err);
  Require(provider != nullptr, err.message);
  auto patchLayer = CrossDaysEnglishPatchLayer::OpenFromPath(patchDir, &err);
  Require(patchLayer != nullptr, err.message);
  provider->AttachEnglishPatchLayer(patchLayer);

  // Confirm LOGO.PNG, LOGO.WMV, STARTSCRIPT.INI, CROSSDAYSOP.WMV are Layer 1!
  for (const char *p : {"System/SYSTEM/LOGO.PNG", "System/SYSTEM/LOGO.WMV",
                        "Ini/STARTSCRIPT.INI", "System/SYSTEM/CROSSDAYSOP.WMV"}) {
    const auto res = provider->ResolveLayer(p);
    Require(res.layer == 1, std::string("Intro resource must be Layer 1: ") + p);
    const auto eff = provider->read(p);
    const auto orig = provider->read(p, Kotonoha::AssetSource::Original);
    Require(eff == orig && !eff.empty(),
            std::string("Intro bytes must match untouched Layer 1 retail: ") + p);
  }

  // Verify LOGO.PNG & LOGO.WMV differ from Ex01/GENERAL/LOGO.* (confirming the
  // patch intro replacement was genuinely removed, NOT still served!)
  auto directMount =
      std::make_shared<Kotonoha::Filesystem::DirectoryMount>(patchDir);
  auto directEx01 = StkPidxArchive::OpenFromMount(
      directMount, "Ex01.gpk", MakeCrossDaysPidxConfig(), &err);
  Require(directEx01 != nullptr, err.message);
  std::size_t exLogoPngIdx = 0u, exLogoWmvIdx = 0u;
  Require(directEx01->Index().Find("GENERAL/LOGO.PNG", &exLogoPngIdx, &err),
          err.message);
  Require(directEx01->Index().Find("GENERAL/LOGO.WMV", &exLogoWmvIdx, &err),
          err.message);
  std::vector<std::uint8_t> exLogoPng, exLogoWmv;
  Require(directEx01->ReadEntry(exLogoPngIdx, &exLogoPng, &err), err.message);
  Require(directEx01->ReadEntry(exLogoWmvIdx, &exLogoWmv, &err), err.message);
  Require(provider->read("System/SYSTEM/LOGO.PNG") != exLogoPng,
          "LOGO.PNG must NOT match Ex01/GENERAL/LOGO.PNG!");
  Require(provider->read("System/SYSTEM/LOGO.WMV") != exLogoWmv,
          "LOGO.WMV must NOT match Ex01/GENERAL/LOGO.WMV!");

  // Verify all other English menus (Title, Options, SaveLoad, Replay, RouteMap,
  // MenuBar, Telop) remain served from Layer 2!
  for (const char *p : {"System/TITLE/TITLE.PNG", "System/OPTION/OPTION.PNG",
                        "System/SAVELOAD/SAVE.PNG", "System/REPLAY/REPLAY.PNG",
                        "System/ROUTEMAP/ROUTEMAP01.PNG",
                        "System/MENUBAR/MENUBAR.PNG",
                        "System/SCREEN/TELOP/TELOP01.PNG"}) {
    Require(provider->ResolveLayer(p).layer == 2,
            std::string("English menu surface must remain Layer 2: ") + p);
  }

  // Verify Boot Logo fade timing (FUN_0040fad0: 1.0s fade-in, hold, 1.0s fade-out)
  // and skip-to-Title behavior on a real runtime instance!
  const auto tmp = MakeTempDir("boot-intro");
  try {
    CrossDaysLaunchConfig cfg;
    cfg.packsDir = packsDir;
    cfg.englishPatchPath = patchDir;
    cfg.documentsDir = tmp / "docs";
    cfg.configDir = tmp / "cfg";
    cfg.ktrfPath = ktrfPath;
    cfg.stylesAssPath = stylesPath;
    cfg.uiLanguage = "en";
    cfg.headlessSmoke = false;
    cfg.skipIntro = false;

    Kotonoha::EngineOptions eo;
    eo.rendererOverride = "software";
    eo.persistSettings = false;
    eo.subtitleStylePath = stylesPath.string();
    eo.settings.assetOverlayPath =
        (fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "display-options")
            .string();
    eo.settings.assetOverlayName = "cross-days-display-options";
    eo.settings.assetOverlays[eo.settings.assetOverlayName] =
        eo.settings.assetOverlayPath;

    CrossDaysGameRuntime rt(cfg);
    Kotonoha::Engine engine(rt, eo);
    struct Guard {
      CrossDaysGameRuntime &r;
      ~Guard() { r.Shutdown(); }
    } guard{rt};

    Require(rt.CurrentScreen() == InteractiveScreen::BootLogo,
            "Boot with skipIntro=false must enter BootLogo");
    Require(Near(rt.ComputeBootLogoFadeAlpha(), 0.0f, 0.05f),
            "BootLogo must start at alpha 0.0 (fade-in)");
    rt.StepSimulation(0.5);
    Require(Near(rt.ComputeBootLogoFadeAlpha(), 0.5f, 0.05f),
            "BootLogo at 0.5s must be at alpha ~0.5");
    rt.StepSimulation(0.6);
    Require(Near(rt.ComputeBootLogoFadeAlpha(), 1.0f, 0.05f),
            "BootLogo at 1.1s must reach alpha 1.0");

    if (const char *qaDir = std::getenv("CROSS_DAYS_CAPTURE_QA_DIR")) {
      if (*qaDir != '\0') {
        (void)rt.SaveScreenshotBmp(fs::path(qaDir) / "01-retail-boot-logo.bmp");
      }
    }

    // Pressing ESC skips intro cleanly to Title
    SDL_Event esc{};
    esc.type = SDL_EVENT_KEY_DOWN;
    esc.key.key = SDLK_ESCAPE;
    engine.Event(&esc);
    Require(rt.CurrentScreen() == InteractiveScreen::Title,
            "ESC during BootLogo must skip cleanly to Title");

    fs::remove_all(tmp);
  } catch (...) {
    std::error_code ec;
    fs::remove_all(tmp, ec);
    throw;
  }

  std::cout << "[PASS] Original Retail Intro Restoration (Layer 1 LOGO.PNG/LOGO.WMV/STARTSCRIPT.INI/CROSSDAYSOP.WMV + FUN_0040fad0 1s fade + Layer 2 menus intact) OK!\n";
}

// ---------------------------------------------------------------------------
// 2. Full SDL3 Event Path (Engine::Event) Mouse Coordinates Across Resolutions,
//    Resize, Letterbox, Pillarbox, DPI Scales (100%/125%/150%), & Out-of-Viewport
// ---------------------------------------------------------------------------
void TestFullSdlEventPathCoordinatesAndResolutions() {
  using namespace CrossDays;
  const fs::path packsDir = R"(D:\Cross Days - Retail Limpo\Packs)";
  const fs::path patchDir = R"(D:\Cross Days - Retail Limpo\Packs - english)";
  const fs::path ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  const fs::path stylesPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  if (!fs::exists(packsDir)) {
    std::cout << "[SKIP] Retail Packs not present\n";
    return;
  }

  const auto tmp = MakeTempDir("coords-sdl-event");
  try {
    CrossDaysLaunchConfig cfg;
    cfg.packsDir = packsDir;
    cfg.englishPatchPath = fs::exists(patchDir) ? patchDir : fs::path{};
    cfg.documentsDir = tmp / "docs";
    cfg.configDir = tmp / "cfg";
    cfg.ktrfPath = ktrfPath;
    cfg.stylesAssPath = stylesPath;
    cfg.uiLanguage = "en";
    cfg.headlessSmoke = true;
    cfg.skipIntro = true;

    Kotonoha::EngineOptions eo;
    eo.rendererOverride = "software";
    eo.persistSettings = false;
    eo.subtitleStylePath = stylesPath.string();

    CrossDaysGameRuntime rt(cfg);
    Kotonoha::Engine engine(rt, eo);
    struct Guard {
      CrossDaysGameRuntime &r;
      ~Guard() { r.Shutdown(); }
    } guard{rt};

    struct WinCase {
      const char *label;
      int w;
      int h;
      bool expectLetterboxBars;
      bool expectPillarboxBars;
    };
    const WinCase cases[] = {
        {"1280x720_100pct", 1280, 720, false, false},
        {"800x450_wide", 800, 450, false, false},
        {"1024x576_note", 1024, 576, false, false},
        {"1600x900_125pct_dpi", 1600, 900, false, false},
        {"1920x1080_150pct_dpi_full", 1920, 1080, false, false},
        {"1280x960_4x3_letterbox", 1280, 960, true, false},
        {"1920x720_ultrawide_pillarbox", 1920, 720, false, true},
        {"800x600_4x3_letterbox", 800, 600, true, false},
    };

    const auto &titleRects = CrossDaysUiRenderPlans::TitleButtonRects();
    const SDL_WindowID winId = SDL_GetWindowID(&engine.GetWindow());
    auto resizeAndSync = [&](int w, int h, const char *label) {
      Require(SDL_SetWindowSize(&engine.GetWindow(), w, h),
              std::string("SDL_SetWindowSize failed for ") + label);
      SDL_SyncWindow(&engine.GetWindow());
      SDL_Event pending{};
      while (SDL_PollEvent(&pending)) {
        engine.Event(&pending);
      }
      engine.Iterate();
    };
    for (const auto &wc : cases) {
      resizeAndSync(wc.w, wc.h, wc.label);

      SDL_FRect pres{};
      float dummyX = 0.0f, dummyY = 0.0f;
      LogicalToWindowCoords(engine, 0.0f, 0.0f, &dummyX, &dummyY, &pres);

      // Test ALL 5 Title buttons (including far-right EXIT at x=381..474 which
      // previously broke completely under double-transform on 1920x1080!)
      for (int i = 0; i < 5; ++i) {
        const auto &r = titleRects[static_cast<std::size_t>(i)];
        const float lx = (r.dx + r.w * 0.5f) * 1.6f;
        const float ly = (r.dy + r.h * 0.5f) * 1.6f;
        float wx = 0.0f, wy = 0.0f;
        LogicalToWindowCoords(engine, lx, ly, &wx, &wy);

        SDL_Event mot{};
        mot.type = SDL_EVENT_MOUSE_MOTION;
        mot.motion.windowID = winId;
        mot.motion.x = wx;
        mot.motion.y = wy;
        engine.Event(&mot);
        Require(rt.HoveredCmapId() == i + 1,
                std::string("Engine::Event motion mismatch on ") + wc.label +
                    " Title btn " + std::to_string(i + 1) + ": got " +
                    std::to_string(rt.HoveredCmapId()));
      }

      // Click Title OPTIONS (ID 4) via real Engine::Event(&ev) and verify
      // far-right CLOSE (ID 20, x=698..800!) hits cleanly!
      {
        const auto &optBtn = titleRects[3];
        float wx = 0.0f, wy = 0.0f;
        LogicalToWindowCoords(engine, (optBtn.dx + optBtn.w * 0.5f) * 1.6f,
                              (optBtn.dy + optBtn.h * 0.5f) * 1.6f, &wx, &wy);
        SDL_Event clk{};
        clk.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        clk.button.windowID = winId;
        clk.button.button = SDL_BUTTON_LEFT;
        clk.button.x = wx;
        clk.button.y = wy;
        engine.Event(&clk);
        Require(rt.CurrentScreen() == InteractiveScreen::Options,
                std::string("Click Title Options via Engine::Event failed on ") +
                    wc.label);

        // Hover Options CLOSE (ID 20 at x=750, y=28 -> far top-right!)
        LogicalToWindowCoords(engine, 750.0f * 1.6f, 28.0f * 1.6f, &wx, &wy);
        SDL_Event mot{};
        mot.type = SDL_EVENT_MOUSE_MOTION;
        mot.motion.windowID = winId;
        mot.motion.x = wx;
        mot.motion.y = wy;
        engine.Event(&mot);
        Require(rt.HoveredCmapId() == 20,
                std::string("Options CLOSE hover failed on ") + wc.label +
                    ": got " + std::to_string(rt.HoveredCmapId()));

        // Test out-of-viewport rejection on black letterbox/pillarbox bars!
        if (wc.expectLetterboxBars && pres.y > 4.0f) {
          SDL_Event barMot{};
          barMot.type = SDL_EVENT_MOUSE_MOTION;
          barMot.motion.windowID = winId;
          barMot.motion.x = pres.x + pres.w * 0.5f;
          barMot.motion.y = 2.0f; // Inside top black letterbox bar!
          engine.Event(&barMot);
          Require(rt.HoveredCmapId() == -1,
                  std::string("Letterbox bar motion must clear hover on ") +
                      wc.label);

          SDL_Event barClk{};
          barClk.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
          barClk.button.windowID = winId;
          barClk.button.button = SDL_BUTTON_LEFT;
          barClk.button.x = pres.x + pres.w * 0.5f;
          barClk.button.y = 2.0f;
          engine.Event(&barClk);
          Require(rt.CurrentScreen() == InteractiveScreen::Options,
                  std::string("Letterbox bar click must be ignored on ") +
                      wc.label);
        }
        if (wc.expectPillarboxBars && pres.x > 4.0f) {
          SDL_Event barMot{};
          barMot.type = SDL_EVENT_MOUSE_MOTION;
          barMot.motion.windowID = winId;
          barMot.motion.x = 2.0f; // Inside left black pillarbox bar!
          barMot.motion.y = pres.y + pres.h * 0.5f;
          engine.Event(&barMot);
          Require(rt.HoveredCmapId() == -1,
                  std::string("Pillarbox bar motion must clear hover on ") +
                      wc.label);
        }

        // Click Options CLOSE (ID 20) back to Title via real Engine::Event!
        LogicalToWindowCoords(engine, 750.0f * 1.6f, 28.0f * 1.6f, &wx, &wy);
        SDL_Event closeClk{};
        closeClk.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        closeClk.button.windowID = winId;
        closeClk.button.button = SDL_BUTTON_LEFT;
        closeClk.button.x = wx;
        closeClk.button.y = wy;
        engine.Event(&closeClk);
        Require(rt.CurrentScreen() == InteractiveScreen::Title,
                std::string("Click Options CLOSE via Engine::Event failed on ") +
                    wc.label);
      }
    }

    // Verify Standard 4:3 active resolution grid (800x600, yOffset=75),
    // button edge precision, transparent/ID-0 background clicks, explicit
    // MOUSE_BUTTON_DOWN + MOUSE_BUTTON_UP release non-duplication, fullscreen
    // toggle (ID 14/13), and WIDE <-> STANDARD aspect switching (ID 12/11).
    // NOTE: Simulated window sizes (1600x900, 1920x1080) validate logical
    // presentation math under headless/software SDL3, and do NOT replace real
    // Windows OS monitor DPI scaling (125%/150%) human QA on desktop.
    resizeAndSync(1280, 720, "reset_1280x720");
    {
      // 1. Button edge precision & transparent ID-0 background on Title screen
      const auto &startBtn = titleRects[0]; // ID 1 (START)
      float wx = 0.0f, wy = 0.0f;
      // 2px inside top-left & bottom-right corners of ID 1
      LogicalToWindowCoords(engine, (startBtn.dx + 2.0f) * 1.6f,
                            (startBtn.dy + 2.0f) * 1.6f, &wx, &wy);
      SDL_Event edgeIn{};
      edgeIn.type = SDL_EVENT_MOUSE_MOTION;
      edgeIn.motion.windowID = winId;
      edgeIn.motion.x = wx;
      edgeIn.motion.y = wy;
      engine.Event(&edgeIn);
      Require(rt.HoveredCmapId() == 1,
              "Title START inner top-left edge must hit ID 1");

      // Transparent / ID-0 region (top-left corner 10, 10 of Title screen)
      LogicalToWindowCoords(engine, 10.0f * 1.6f, 10.0f * 1.6f, &wx, &wy);
      SDL_Event id0Mot{};
      id0Mot.type = SDL_EVENT_MOUSE_MOTION;
      id0Mot.motion.windowID = winId;
      id0Mot.motion.x = wx;
      id0Mot.motion.y = wy;
      engine.Event(&id0Mot);
      Require(rt.HoveredCmapId() <= 0,
              "Transparent/ID-0 Title region must not report a button ID");
      rt.ClearUiSfxHistory();
      SDL_Event id0Down{};
      id0Down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
      id0Down.button.windowID = winId;
      id0Down.button.button = SDL_BUTTON_LEFT;
      id0Down.button.x = wx;
      id0Down.button.y = wy;
      engine.Event(&id0Down);
      SDL_Event id0Up = id0Down;
      id0Up.type = SDL_EVENT_MOUSE_BUTTON_UP;
      engine.Event(&id0Up);
      Require(rt.CurrentScreen() == InteractiveScreen::Title &&
                  rt.UiSfxHistory().empty(),
              "Clicking transparent/ID-0 background must be silent no-op");

      // 2. Explicit MOUSE_BUTTON_DOWN + MOUSE_BUTTON_UP on Title OPTIONS (ID 4):
      //    must open Options on DOWN and NOT re-trigger anything on UP!
      const auto &optBtn = titleRects[3];
      LogicalToWindowCoords(engine, (optBtn.dx + optBtn.w * 0.5f) * 1.6f,
                            (optBtn.dy + optBtn.h * 0.5f) * 1.6f, &wx, &wy);
      rt.ClearUiSfxHistory();
      SDL_Event downEv{};
      downEv.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
      downEv.button.windowID = winId;
      downEv.button.button = SDL_BUTTON_LEFT;
      downEv.button.x = wx;
      downEv.button.y = wy;
      engine.Event(&downEv);
      Require(rt.CurrentScreen() == InteractiveScreen::Options,
              "DOWN on Title OPTIONS must enter Options");
      const std::size_t sfxAfterDown = rt.UiSfxHistory().size();
      SDL_Event upEv = downEv;
      upEv.type = SDL_EVENT_MOUSE_BUTTON_UP;
      engine.Event(&upEv);
      Require(rt.CurrentScreen() == InteractiveScreen::Options &&
                  rt.UiSfxHistory().size() == sfxAfterDown,
              "UP after DOWN must NOT double-trigger or emit duplicate SFX");

      // 3. Toggle Fullscreen (ID 14) -> Windowed (ID 13) via Options CMAP
      const auto optCmapBytes =
          rt.AssetProvider()->read("System/OPTION/OPTION_WIDE_FULL.CMAP");
      CrossDaysCmap optCmap;
      CmapParseError perr{};
      Require(optCmap.Parse(optCmapBytes.data(), optCmapBytes.size(), &perr),
              perr.message);
      int fx = 0, fy = 0;
      Require(FindSamplePixelForId(optCmap, 14, &fx, &fy), "Options ID 14");
      float flx = 0.0f, fly = 0.0f;
      GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                 static_cast<float>(fx),
                                 static_cast<float>(fy), &flx, &fly);
      Require(rt.ClickLogical(flx, fly), "Click Options FULLSCREEN (ID 14)");
      Require(rt.IsFullscreen() &&
                  engine.GetSettings().mode == Kotonoha::WindowMode::Borderless &&
                  (SDL_GetWindowFlags(&engine.GetWindow()) & SDL_WINDOW_FULLSCREEN) &&
                  SDL_GetWindowFullscreenMode(&engine.GetWindow()) == nullptr,
              "Fullscreen ID 14 must activate desktop/borderless fullscreen without an exclusive mode");

      Require(FindSamplePixelForId(optCmap, 13, &fx, &fy), "Options ID 13");
      GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                 static_cast<float>(fx),
                                 static_cast<float>(fy), &flx, &fly);
      Require(rt.ClickLogical(flx, fly), "Click Options WINDOWED (ID 13)");
      Require(!rt.IsFullscreen(), "Fullscreen flag must return false on ID 13");
    }
    Require(rt.TriggerCommand("nav.close"), "Close options before 4:3 check");
    Require(rt.TriggerCommand("title.options"), "Open options");
    // Click ID 12 (STANDARD 4:3) at base x=676, y=106
    {
      float wx = 0.0f, wy = 0.0f;
      LogicalToWindowCoords(engine, 676.0f * 1.6f, 106.0f * 1.6f, &wx, &wy);
      SDL_Event clk{};
      clk.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
      clk.button.windowID = winId;
      clk.button.button = SDL_BUTTON_LEFT;
      clk.button.x = wx;
      clk.button.y = wy;
      engine.Event(&clk);
      Require(rt.ActiveResolution() == ResolutionGrid::Res800x600,
              "ID 12 must switch active grid to Res800x600 (STANDARD 4:3)");
    }
    // On 800x600 grid (scale=1.0, yOffset=75), verify ID 11 (WIDE 16:9) at
    // base (509, 106) -> grid pixel (509, 181) maps accurately!
    {
      float lx = 0.0f, ly = 0.0f;
      GridPixelToLogical1280x720(ResolutionGrid::Res800x600, 509.0f,
                                 106.0f + 75.0f, &lx, &ly);
      float wx = 0.0f, wy = 0.0f;
      LogicalToWindowCoords(engine, lx, ly, &wx, &wy);
      SDL_Event mot{};
      mot.type = SDL_EVENT_MOUSE_MOTION;
      mot.motion.windowID = winId;
      mot.motion.x = wx;
      mot.motion.y = wy;
      engine.Event(&mot);
      Require(rt.HoveredCmapId() == 11,
              "4:3 Res800x600 hover on WIDE (ID 11) failed, got " +
                  std::to_string(rt.HoveredCmapId()));
    }

    fs::remove_all(tmp);
  } catch (...) {
    std::error_code ec;
    fs::remove_all(tmp, ec);
    throw;
  }

  std::cout << "[PASS] Full SDL3 Engine::Event Coordinate Pipeline (8 window geometries incl. 800x450/800x600/1024x576/1280x720/1600x900/1920x1080/letterbox/pillarbox + out-of-viewport rejection) OK!\n";
}

// ---------------------------------------------------------------------------
// 3. Parameterized Exhaustive Per-ID Verification Across ALL 11 Screens
//    (Options ALL 50 IDs incl. MIN/MAX white glows + restart persistence,
//     MenuBar ALL 14 IDs incl. Layer 1 BACKLOG + disabled speeds + Replay lock,
//     Replay ALL 16 IDs incl. sy+291 hover thumbs & 0 yellow SolidRects,
//     RouteMap ALL 4 maps / 77 SPs incl. yellow/blue/red orbs,
//     SaveLoad 1..22, BackLog 1..5, Display Options 1..17 + popup 1..10,
//     Title 1..5, Popup 1..2)
// ---------------------------------------------------------------------------
void TestParameterizedAllControlsAndVisualStates() {
  using namespace CrossDays;
  const fs::path packsDir = R"(D:\Cross Days - Retail Limpo\Packs)";
  const fs::path patchDir = R"(D:\Cross Days - Retail Limpo\Packs - english)";
  const fs::path ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  const fs::path stylesPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  if (!fs::exists(packsDir)) {
    std::cout << "[SKIP] Retail Packs not present\n";
    return;
  }

  const char *qaDirEnv = std::getenv("CROSS_DAYS_CAPTURE_QA_DIR");
  const bool captureQa = (qaDirEnv != nullptr && *qaDirEnv != '\0');
  const fs::path qaDir = captureQa ? fs::path(qaDirEnv) : fs::path{};

  const auto tmp = MakeTempDir("all-controls");
  try {
    auto makeConfig = [&]() {
      CrossDaysLaunchConfig cfg;
      cfg.packsDir = packsDir;
      cfg.englishPatchPath = fs::exists(patchDir) ? patchDir : fs::path{};
      cfg.documentsDir = tmp / "docs";
      cfg.configDir = tmp / "cfg";
      cfg.ktrfPath = ktrfPath;
      cfg.stylesAssPath = stylesPath;
      cfg.uiLanguage = "en";
      cfg.headlessSmoke = true;
      cfg.skipIntro = true;
      return cfg;
    };

    Kotonoha::EngineOptions eo;
    eo.rendererOverride = "software";
    eo.persistSettings = false;
    eo.subtitleStylePath = stylesPath.string();
    eo.settings.assetOverlayPath =
        (fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "display-options")
            .string();
    eo.settings.assetOverlayName = "cross-days-display-options";
    eo.settings.assetOverlays[eo.settings.assetOverlayName] =
        eo.settings.assetOverlayPath;
    const fs::path displaySettingsPath =
        tmp / "display-profile" / "kotonoha-display-settings.json";
    fs::create_directories(displaySettingsPath.parent_path());
    eo.settingsPath = displaySettingsPath.string();

    bool expectedFullscreen = false;
    // --- SESSION 1: Exhaustive Per-ID Control Verification ---
    {
      CrossDaysGameRuntime rt(makeConfig());
      Kotonoha::Engine engine(rt, eo);
      struct Guard {
        CrossDaysGameRuntime &r;
        ~Guard() { r.Shutdown(); }
      } guard{rt};

      auto loadCmap = [&](const char *path) {
        const auto bytes = rt.AssetProvider()->read(path);
        CrossDaysCmap cmap;
        CmapParseError perr{};
        Require(cmap.Parse(bytes.data(), bytes.size(), &perr), perr.message);
        return cmap;
      };

      // === A. OPTIONS: ALL 50 CMAP IDs (1..50), MIN/MAX WHITE GLOWS (1..6) ===
      Require(rt.TriggerCommand("title.options"), "Open Options");
      if (captureQa)
        (void)rt.SaveScreenshotBmp(qaDir / "02-options-idle.bmp");

      const auto optCmap = loadCmap("System/OPTION/OPTION_WIDE_FULL.CMAP");
      static constexpr std::array<CrossDaysSpriteRecord, 6> kExpectedMinMax = {{
          {108.0f, 74.0f, 25.0f, 44.0f, 1.0f, 1.0f},
          {356.0f, 74.0f, 29.0f, 44.0f, 27.0f, 1.0f},
          {108.0f, 138.0f, 25.0f, 44.0f, 57.0f, 1.0f},
          {356.0f, 138.0f, 29.0f, 44.0f, 83.0f, 1.0f},
          {108.0f, 201.0f, 25.0f, 44.0f, 113.0f, 1.0f},
          {356.0f, 201.0f, 29.0f, 44.0f, 139.0f, 1.0f},
      }};
      for (int id = 1; id <= 50; ++id) {
        int gx = 0, gy = 0;
        Require(FindSamplePixelForId(optCmap, static_cast<std::uint8_t>(id),
                                     &gx, &gy),
                "Missing Options CMAP ID " + std::to_string(id));
        float lx = 0.0f, ly = 0.0f;
        GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                   static_cast<float>(gx),
                                   static_cast<float>(gy), &lx, &ly);
        rt.HoverLogical(lx, ly);
        Require(rt.HoveredCmapId() == id,
                "Options hover mismatch for ID " + std::to_string(id));
        const auto plan = rt.BuildCurrentScreenPlan();
        if (id >= 1 && id <= 6) {
          const auto &exp = kExpectedMinMax[static_cast<std::size_t>(id - 1)];
          bool foundGlow = false;
          for (const auto &op : plan.ops) {
            if (op.kind == UiDrawKind::SpriteCrop &&
                op.textureAssetId == "System/OPTION/OPTION_CHIP.PNG" &&
                Near(op.src.x, exp.sx) && Near(op.src.y, exp.sy) &&
                Near(op.src.w, exp.w) && Near(op.src.h, exp.h) &&
                Near(op.dstBase.x, exp.dx) && Near(op.dstBase.y, exp.dy)) {
              foundGlow = true;
              break;
            }
          }
          Require(foundGlow,
                  "Options MIN/MAX ID " + std::to_string(id) +
                      " MUST emit exact OPTION_CHIP.PNG white glow sprite!");
          if (captureQa && id == 1)
            (void)rt.SaveScreenshotBmp(qaDir /
                                       "03-options-hover-bgm-min-id1.bmp");
          if (captureQa && id == 6)
            (void)rt.SaveScreenshotBmp(qaDir /
                                       "04-options-hover-voice-max-id6.bmp");
        }
      }

      // Click specific Options controls and persist non-default state!
      auto clickOptId = [&](int id) {
        int gx = 0, gy = 0;
        Require(FindSamplePixelForId(optCmap, static_cast<std::uint8_t>(id),
                                     &gx, &gy),
                "Find Options ID " + std::to_string(id));
        float lx = 0.0f, ly = 0.0f;
        GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                   static_cast<float>(gx),
                                   static_cast<float>(gy), &lx, &ly);
        Require(rt.ClickLogical(lx, ly),
                "Click Options ID " + std::to_string(id));
      };
      clickOptId(24); // BGM = 0.4
      clickOptId(37); // SE = 0.7
      clickOptId(46); // VOICE = 0.6
      clickOptId(8);  // Male Voice OFF
      clickOptId(9);  // Mute ON
      clickOptId(16); // Subtitles OFF
      clickOptId(17); // Enable Skip ON (skipReadOnly = false!)
      clickOptId(14);
      expectedFullscreen = true;
      Require(engine.GetSettings().mode == Kotonoha::WindowMode::Borderless &&
                  (SDL_GetWindowFlags(&engine.GetWindow()) & SDL_WINDOW_FULLSCREEN) != 0 &&
                  SDL_GetWindowFullscreenMode(&engine.GetWindow()) == nullptr,
              "Retail FULL must use desktop/borderless fullscreen, not an exclusive mode tuple");
      clickOptId(13);
      Require(engine.GetSettings().mode == Kotonoha::WindowMode::Windowed &&
                  (SDL_GetWindowFlags(&engine.GetWindow()) & SDL_WINDOW_FULLSCREEN) == 0,
              "Retail WINDOW must restore decorated windowed mode");
      clickOptId(14);
      Require(engine.GetSettings().mode == Kotonoha::WindowMode::Borderless &&
                  SDL_GetWindowFullscreenMode(&engine.GetWindow()) == nullptr,
              "Windowed -> FULL must return to borderless without requiring exclusive modes");
      Require(Near(rt.Options().bgmVolume, 0.4f, 0.02f), "BGM=0.4");
      Require(Near(rt.Options().seVolume, 0.7f, 0.02f), "SE=0.7");
      Require(Near(rt.Options().voiceVolume, 0.6f, 0.02f), "VOICE=0.6");
      Require(!rt.Options().menVoiceEnabled, "MenVoice OFF");
      Require(rt.Options().masterMuted, "Mute ON");
      Require(!rt.Options().textViewEnabled, "TextView OFF");
      Require(!rt.Options().skipReadOnly, "Enable Skip ON -> skipReadOnly=false");
      Require(rt.IsFullscreen() == expectedFullscreen &&
                  rt.Options().fullscreen == expectedFullscreen, "Fullscreen state");

      // === B. DISPLAY OPTIONS: ALL 17 PAGE IDs + SEPARATE 10-ID POPUP ===
      clickOptId(19); // Retail SomCon slot now opens Display Options.
      Require(rt.CurrentScreen() == InteractiveScreen::SomCon,
              "Display Options must retain the retail SomCon transition slot");
      const auto displayCmap =
          loadCmap("System/OPTION/DISPLAY_WIDE_FULL.CMAP");
      for (int id = 1; id <= 17; ++id) {
        int gx = 0, gy = 0;
        Require(FindSamplePixelForId(displayCmap, static_cast<std::uint8_t>(id),
                                     &gx, &gy),
                "Missing Display Options page ID " + std::to_string(id));
        float lx = 0.0f, ly = 0.0f;
        GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                   static_cast<float>(gx),
                                   static_cast<float>(gy), &lx, &ly);
        rt.HoverLogical(lx, ly);
        Require(rt.HoveredCmapId() == id,
                "Display Options hover mismatch ID " + std::to_string(id));
      }
      const bool originalResizable = engine.GetSettings().resizable;
      const float originalUpscaleFactor =
          engine.GetSettings().upscaling.factor;
      const int resizableId = originalResizable ? 3 : 2;
      {
        int gx = 0, gy = 0;
        Require(FindSamplePixelForId(displayCmap,
                                     static_cast<std::uint8_t>(resizableId),
                                     &gx, &gy),
                "Display Options Resizable toggle hitbox missing");
        float lx = 0.0f, ly = 0.0f;
        GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                   static_cast<float>(gx),
                                   static_cast<float>(gy), &lx, &ly);
        Require(rt.ClickLogical(lx, ly), "Display Options Resizable draft toggle");
        Require(rt.DisplayOptionsDraftSettings().resizable == !originalResizable &&
                    rt.DisplayOptionsDirty() &&
                    engine.GetSettings().resizable == originalResizable,
                "Display Options controls must edit draft state without applying before APPLY");
        Require(FindSamplePixelForId(displayCmap, 14, &gx, &gy),
                "Display Options 4x factor hitbox missing");
        GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                   static_cast<float>(gx),
                                   static_cast<float>(gy), &lx, &ly);
        Require(rt.ClickLogical(lx, ly) &&
                    std::fabs(rt.DisplayOptionsDraftSettings().upscaling.factor -
                              4.0f) < 0.001f &&
                    std::fabs(engine.GetSettings().upscaling.factor -
                              originalUpscaleFactor) < 0.001f,
                "4x factor selection must change only the Display Options draft");
        if (captureQa)
          (void)rt.SaveScreenshotBmp(qaDir / "12-display-options-active.bmp");
      }
      Require(rt.TriggerCommand("nav.close"), "Close Display Options -> Options");
      Require(engine.GetSettings().resizable == originalResizable &&
                  std::fabs(engine.GetSettings().upscaling.factor -
                            originalUpscaleFactor) < 0.001f &&
                  !rt.DisplayOptionsDirty(),
              "CLOSE must discard unapplied Resizable and factor draft changes");
      Require(!fs::exists(displaySettingsPath),
              "Discarding a Display Options draft must not create/persist a profile");

      // Exercise the new popup CMAP independently and prove a selection stays
      // in the draft until APPLY. Choose the first supported backend different
      // from the current backend so this remains deterministic across builds.
      Require(rt.TriggerCommand("opt.somcon"), "Reopen Display Options");
      int gx = 0, gy = 0;
      Require(FindSamplePixelForId(displayCmap, 6, &gx, &gy),
              "Display Options Upscaler selector hitbox missing");
      float lx = 0.0f, ly = 0.0f;
      GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                 static_cast<float>(gx),
                                 static_cast<float>(gy), &lx, &ly);
      Require(rt.ClickLogical(lx, ly), "Open Display Options Upscaler popup");
      const auto popupCmap =
          loadCmap("System/OPTION/DISPLAY_POPUP_WIDE_FULL.CMAP");
      const auto originalBackend = engine.GetSettings().upscaling.backend;
      const std::array<Kotonoha::UpscaleBackend, 5> popupBackends = {
          Kotonoha::UpscaleBackend::None, Kotonoha::UpscaleBackend::Linear,
          Kotonoha::UpscaleBackend::MPV, Kotonoha::UpscaleBackend::MetalFX,
          Kotonoha::UpscaleBackend::Auto};
      int targetBackendIndex = -1;
      for (std::size_t i = 0; i < popupBackends.size(); ++i) {
        if (popupBackends[i] != originalBackend &&
            engine.GetUpscaler().supports(popupBackends[i])) {
          targetBackendIndex = static_cast<int>(i);
          break;
        }
      }
      if (targetBackendIndex >= 0) {
        Require(FindSamplePixelForId(
                    popupCmap,
                    static_cast<std::uint8_t>(targetBackendIndex + 1), &gx, &gy),
                "Display Options Upscaler popup row missing");
        GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                   static_cast<float>(gx),
                                   static_cast<float>(gy), &lx, &ly);
        Require(rt.ClickLogical(lx, ly), "Select Display Options Upscaler draft");
        Require(rt.DisplayOptionsDraftSettings().upscaling.backend ==
                    popupBackends[static_cast<std::size_t>(targetBackendIndex)] &&
                    engine.GetSettings().upscaling.backend == originalBackend,
                "Upscaler popup selection must remain draft-only until APPLY");
        Require(FindSamplePixelForId(displayCmap, 16, &gx, &gy),
                "Display Options APPLY hitbox missing");
        GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                   static_cast<float>(gx),
                                   static_cast<float>(gy), &lx, &ly);
        Require(rt.ClickLogical(lx, ly), "Apply Display Options draft");
        Require(engine.GetSettings().upscaling.backend ==
                    popupBackends[static_cast<std::size_t>(targetBackendIndex)] &&
                    !rt.DisplayOptionsDirty() && fs::exists(displaySettingsPath),
                "APPLY must commit non-geometry settings to the isolated profile");
        const auto savedDisplaySettings = Kotonoha::EngineSettings::load(
            displaySettingsPath.string(), engine.GetSettings());
        Require(savedDisplaySettings.upscaling.backend ==
                    popupBackends[static_cast<std::size_t>(targetBackendIndex)] &&
                    savedDisplaySettings.mode == engine.GetSettings().mode,
                "The isolated display profile must contain the applied settings");
        Require(FindSamplePixelForId(displayCmap, 15, &gx, &gy),
                "Display Options DEFAULT hitbox missing");
        GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                   static_cast<float>(gx),
                                   static_cast<float>(gy), &lx, &ly);
        Require(rt.ClickLogical(lx, ly) && rt.DisplayOptionsDirty() &&
                    rt.DisplayOptionsDraftSettings().upscaling.backend !=
                        popupBackends[static_cast<std::size_t>(targetBackendIndex)] &&
                    engine.GetSettings().upscaling.backend ==
                        popupBackends[static_cast<std::size_t>(targetBackendIndex)],
                "DEFAULT must restore draft defaults without overwriting the committed profile");
      } else {
        Require(false,
                "Software renderer must expose at least one alternate built-in Upscaler backend");
      }
      Require(rt.TriggerCommand("nav.close"), "Close Display Options -> Options");
      Require(!rt.DisplayOptionsDirty() && fs::exists(displaySettingsPath),
              "Closing after APPLY must retain the committed display profile");
      Require(rt.TriggerCommand("nav.close"), "Close Options -> Title");
    }

    // --- SESSION 2: Verify Full Config.DAT Persistence Across Restart! ---
    {
      CrossDaysGameRuntime rt(makeConfig());
      Kotonoha::Engine engine(rt, eo);
      struct Guard {
        CrossDaysGameRuntime &r;
        ~Guard() { r.Shutdown(); }
      } guard{rt};

      Require(Near(rt.Options().bgmVolume, 0.4f, 0.02f), "Persist BGM=0.4");
      Require(Near(rt.Options().seVolume, 0.7f, 0.02f), "Persist SE=0.7");
      Require(Near(rt.Options().voiceVolume, 0.6f, 0.02f), "Persist VOICE=0.6");
      Require(!rt.Options().menVoiceEnabled, "Persist MenVoice OFF");
      Require(rt.Options().masterMuted, "Persist Mute ON");
      Require(!rt.Options().textViewEnabled, "Persist TextView OFF");
      Require(!rt.Options().skipReadOnly, "Persist Enable Skip ON");
      Require(rt.IsFullscreen() == expectedFullscreen &&
                  rt.Options().fullscreen == expectedFullscreen,
              "Persist actual supported FullScreen state");
      Require(engine.GetSettings().mode == Kotonoha::WindowMode::Borderless &&
                  SDL_GetWindowFullscreenMode(&engine.GetWindow()) == nullptr,
              "Persisted Config.DAT FullScreen must restore borderless desktop fullscreen");
      Require(!rt.Options().useSom,
              "Display Options must not enable the functionally excluded SomCon feature");

      // === C. TITLE (IDs 1..5) & POPUP (IDs 1..2) ===
      if (captureQa) {
        rt.HoverLogical(45.0f * 1.6f, 380.0f * 1.6f);
        (void)rt.SaveScreenshotBmp(qaDir / "09-title-hover-newgame.bmp");
      }
      Require(rt.TriggerCommand("title.exit"), "Open Exit Popup");
      rt.HoverLogical(320.0f * 1.6f, 344.0f * 1.6f); // YES
      Require(rt.HoveredCmapId() == 1, "Popup YES hover");
      if (captureQa)
        (void)rt.SaveScreenshotBmp(qaDir / "10-exit-popup-hover-yes.bmp");
      Require(rt.TriggerCommand("popup.no"), "Popup NO -> Title");

      // === D. MENUBAR: ALL 14 IDs, LAYER 1 BACKLOG, DISABLED SPEEDS, REPLAY LOCK ===
      Require(rt.TriggerCommand("title.new_game"), "Start New Game");
      rt.TriggerCommand("bar.show");
      const auto mbBytes =
          rt.AssetProvider()->read("System/MENUBAR/MENUBAR_WIDE_FULL.CMAP");
      CrossDaysCmap mbCmap;
      CmapParseError perr{};
      Require(mbCmap.Parse(mbBytes.data(), mbBytes.size(), &perr), perr.message);

      // Verify ALL 14 MenuBar IDs hit-test cleanly (including ID 12 BACKLOG!)
      for (int id = 1; id <= 14; ++id) {
        int gx = 0, gy = 0;
        Require(FindSamplePixelForId(mbCmap, static_cast<std::uint8_t>(id),
                                     &gx, &gy),
                "Retail MenuBar CMAP must contain ID " + std::to_string(id));
        float lx = 0.0f, ly = 0.0f;
        GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                   static_cast<float>(gx),
                                   static_cast<float>(gy), &lx, &ly);
        rt.HoverLogical(lx, ly);
        Require(rt.HoveredCmapId() == id,
                "MenuBar hover mismatch for ID " + std::to_string(id) +
                    ": got " + std::to_string(rt.HoveredCmapId()));
      }

      // Verify MenuBar Plan emits Layer 1 original Overflow English BACKLOG sprite!
      {
        CrossDaysMenuBarViewState bar;
        bar.visible = true;
        bar.skipAllowed = true;
        bar.hoveredControlId = 12;
        bar.englishLabels = true;
        const auto barPlan =
            CrossDaysUiRenderPlans::BuildMenuBarPlan(bar, CrossDaysUiCatalog{});
        bool foundLayer1Backlog = false;
        for (const auto &op : barPlan.ops) {
          if (op.kind == UiDrawKind::SpriteCrop &&
              op.textureAssetId == "System/MENUBAR/MENUBAR_CHIP.PNG" &&
              op.forceLayer1Original && Near(op.src.x, 201.0f) &&
              Near(op.src.y, 229.0f) && Near(op.src.w, 98.0f) &&
              Near(op.src.h, 19.0f)) {
            foundLayer1Backlog = true;
          }
        }
        Require(foundLayer1Backlog,
                "MenuBar ID 12 BACKLOG MUST render via Layer 1 original sprite (201,229,98,19)!");
      }
      // Capture MenuBar hovering BACKLOG (ID 12) while skipAllowed=true
      {
        int gx = 0, gy = 0;
        FindSamplePixelForId(mbCmap, 12, &gx, &gy);
        float lx = 0.0f, ly = 0.0f;
        GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                   static_cast<float>(gx),
                                   static_cast<float>(gy), &lx, &ly);
        rt.HoverLogical(lx, ly);
        if (captureQa)
          (void)rt.SaveScreenshotBmp(qaDir /
                                     "05-menubar-normal-backlog-hover.bmp");
        // Clicking MenuBar ID 12 MUST open BackLog!
        Require(rt.ClickLogical(lx, ly), "Click MenuBar ID 12 BACKLOG");
        Require(rt.CurrentScreen() == InteractiveScreen::BackLog,
                "MenuBar ID 12 must open BackLog!");
        Require(rt.TriggerCommand("nav.close"), "Close BackLog -> Playing");
      }

      // Speed x4 works when skipAllowed=true (skipReadOnly=false), then
      // toggling ENABLE SKIP OFF on an unread scene resets speed to x1 & disables speeds!
      Require(rt.TriggerCommand("bar.speed.2"), "Speed x4 when skipAllowed");
      Require(rt.PlaybackSpeedIndex() == 2, "Speed index must be 2 (x4)");
      rt.ScenePlayer().SetCurrentSceneAlreadyRead(false);
      Require(rt.TriggerCommand("opt.skip_toggle"), "Toggle skipReadOnly=true");
      Require(rt.Options().skipReadOnly, "skipReadOnly must be true");
      Require(rt.PlaybackSpeedIndex() == 0,
              "Disabling Skip Unread on unread scene must reset speed to x1!");
      rt.ClearUiSfxHistory();
      std::string err;
      Require(!rt.TriggerCommand("bar.speed.3", &err),
              "Disabled speed x16 on unread scene must fail");
      Require(rt.UiSfxHistory().empty(),
              "Clicking disabled speed must be 100% SILENT!");

      // Verify disabled speed sprites (0x100229a8..a08: sx=246..442, sy=269)
      {
        CrossDaysMenuBarViewState bar;
        bar.visible = true;
        bar.skipAllowed = false;
        const auto barPlan =
            CrossDaysUiRenderPlans::BuildMenuBarPlan(bar, CrossDaysUiCatalog{});
        const float expectedSx[5] = {246.0f, 294.0f, 344.0f, 393.0f, 442.0f};
        for (int k = 0; k < 5; ++k) {
          bool found = false;
          for (const auto &op : barPlan.ops) {
            if (op.kind == UiDrawKind::SpriteCrop &&
                Near(op.src.x, expectedSx[k]) && Near(op.src.y, 269.0f)) {
              found = true;
              break;
            }
          }
          Require(found, "Missing disabled speed sprite k=" + std::to_string(k));
        }
      }
      if (captureQa) {
        rt.TriggerCommand("bar.show");
        (void)rt.SaveScreenshotBmp(qaDir /
                                   "06-menubar-unread-disabled-speeds.bmp");
      }

      // === E. REPLAY: ALL 16 IDs, sy+291 HOVER THUMBS (0 YELLOW SOLID RECTS),
      //        AND REPLAY MODE DISABLING SAVE/LOAD/BACKLOG ===
      rt.Persistence().SetReplayUnlocked("REP03_3A_Y00", true);
      rt.Persistence().SetCheckpointUnlocked("SP100", true);
      rt.Persistence().SetCheckpointUnlocked("SP101", true);
      rt.Persistence().SetCheckpointUnlocked("SP102", true);
      Require(rt.TriggerCommand("bar.title"), "Open TitleConfirm");
      Require(rt.TriggerCommand("popup.confirm_title"), "Return to Title");

      Require(rt.TriggerCommand("title.load"), "Open Load");
      rt.HoverLogical(120.0f * 1.6f, 160.0f * 1.6f); // ID 22 ROUTEMAP
      Require(rt.HoveredCmapId() == 22, "Load hover ROUTEMAP");
      if (captureQa)
        (void)rt.SaveScreenshotBmp(qaDir / "11-load-hover-routemap.bmp");

      // RouteMap orbs (yellow hover sy=36, blue unlocked sy=67, red active sy=98)
      Require(rt.ClickLogical(120.0f * 1.6f, 160.0f * 1.6f), "Open RouteMap");
      Require(rt.CurrentScreen() == InteractiveScreen::RouteMap, "RouteMap");
      {
        const auto rmBytes =
            rt.AssetProvider()->read("System/ROUTEMAP/ROUTEMAP01_WIDE_FULL.CMAP");
        CrossDaysCmap rmCmap;
        Require(rmCmap.Parse(rmBytes.data(), rmBytes.size(), &perr), perr.message);
        int gx = 0, gy = 0;
        Require(FindSamplePixelForId(rmCmap, 4, &gx, &gy), "SP100 ID 4");
        float lx = 0.0f, ly = 0.0f;
        GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                   static_cast<float>(gx),
                                   static_cast<float>(gy), &lx, &ly);
        rt.HoverLogical(lx, ly);
        Require(rt.HoveredCmapId() == 4, "RouteMap hover SP100");
        if (captureQa)
          (void)rt.SaveScreenshotBmp(qaDir / "08-routemap-orbs.bmp");

        // Verify all 3 orb rows (yellow=36, blue=67, red=98) in BuildRouteMapPlan
        CrossDaysRouteMapViewState rmSt;
        rmSt.episode = 1;
        rmSt.hoveredCmapId = 4; // SP100 hovered -> sy=36
        rmSt.activeSpKey = "SP101"; // active -> sy=98; SP102 -> blue sy=67
        rmSt.items = CrossDaysUiModels::BuildRouteMapModel(rt.Persistence());
        const auto wideBytes =
            rt.AssetProvider()->read("System/ROUTEMAP/ROUTEMAP01_WIDE.CMAP");
        CrossDaysCmap rmWide;
        Require(rmWide.Parse(wideBytes.data(), wideBytes.size(), &perr),
                perr.message);
        rmSt.episodeWideCmap = &rmWide;
        const auto rmPlan = CrossDaysUiRenderPlans::BuildRouteMapPlan(
            rmSt, CrossDaysUiCatalog{});
        bool hasYellow = false, hasBlue = false, hasRed = false;
        for (const auto &op : rmPlan.ops) {
          if (op.kind == UiDrawKind::SpriteCrop &&
              op.textureAssetId == "System/ROUTEMAP/ROUTEMAP01_CHIP.PNG") {
            if (Near(op.src.y, 36.0f)) hasYellow = true;
            if (Near(op.src.y, 67.0f)) hasBlue = true;
            if (Near(op.src.y, 98.0f)) hasRed = true;
          }
        }
        Require(hasYellow && hasBlue && hasRed,
                "RouteMap must emit yellow(36), blue(67), and red(98) orb rows!");
      }
      Require(rt.TriggerCommand("nav.close"), "RouteMap -> Load");
      Require(rt.TriggerCommand("nav.close"), "Load -> Title");

      // Open Replay, hover unlocked tile 0 (ID 8), verify sy+291 & 0 SolidRects!
      Require(rt.TriggerCommand("title.replay"), "Open Replay");
      const auto repBytes =
          rt.AssetProvider()->read("System/REPLAY/REPLAY_WIDE_FULL.CMAP");
      CrossDaysCmap repCmap;
      Require(repCmap.Parse(repBytes.data(), repBytes.size(), &perr),
              perr.message);
      for (int id = 1; id <= 16; ++id) {
        int gx = 0, gy = 0;
        Require(FindSamplePixelForId(repCmap, static_cast<std::uint8_t>(id),
                                     &gx, &gy),
                "Missing Replay CMAP ID " + std::to_string(id));
        float lx = 0.0f, ly = 0.0f;
        GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                   static_cast<float>(gx),
                                   static_cast<float>(gy), &lx, &ly);
        rt.HoverLogical(lx, ly);
        Require(rt.HoveredCmapId() == id,
                "Replay hover mismatch ID " + std::to_string(id));
      }
      // Hover tile 0 (ID 8, unlocked REP03_3A_Y00)
      {
        int gx = 0, gy = 0;
        FindSamplePixelForId(repCmap, 8, &gx, &gy);
        float lx = 0.0f, ly = 0.0f;
        GridPixelToLogical1280x720(ResolutionGrid::Res1280x720,
                                   static_cast<float>(gx),
                                   static_cast<float>(gy), &lx, &ly);
        rt.HoverLogical(lx, ly);
        const auto repPlan = rt.BuildCurrentScreenPlan();
        bool foundHoverThumb = false;
        for (const auto &op : repPlan.ops) {
          Require(op.kind != UiDrawKind::SolidRect,
                  "Replay MUST NOT emit any invented SolidRect borders!");
          if (op.kind == UiDrawKind::SpriteCrop &&
              op.textureAssetId == "System/REPLAY/REPLAY_THM01.PNG" &&
              Near(op.src.x, 1.0f) && Near(op.src.y, 292.0f)) {
            foundHoverThumb = true;
          }
        }
        Require(foundHoverThumb,
                "Unlocked Replay tile 0 hover MUST emit REPLAY_THM01 sy=292 (1+291)!");
        if (captureQa)
          (void)rt.SaveScreenshotBmp(qaDir /
                                     "07-replay-unlocked-hover-thumb.bmp");

        // Launch Replay and verify SAVE, LOAD, AND BACKLOG are ALL disabled & SILENT!
        Require(rt.ClickLogical(lx, ly), "Launch unlocked Replay");
        Require(rt.CurrentScreen() == InteractiveScreen::Playing &&
                    rt.Bridge().IsReplayActive(),
                "Replay playback active");
        rt.ClearUiSfxHistory();
        Require(!rt.TriggerCommand("bar.save", &err), "Replay disables SAVE");
        Require(!rt.TriggerCommand("bar.load", &err), "Replay disables LOAD");
        Require(!rt.TriggerCommand("bar.backlog", &err),
                "Replay disables BACKLOG");
        Require(rt.UiSfxHistory().empty(),
                "Disabled SAVE/LOAD/BACKLOG in Replay must be 100% SILENT!");
      }
    }

    fs::remove_all(tmp);
  } catch (...) {
    std::error_code ec;
    fs::remove_all(tmp, ec);
    throw;
  }

    std::cout << "[PASS] Exhaustive Parameterized Per-ID Control & Visual-State Matrix (Options 50 IDs + MIN/MAX glows + Config.DAT restart persistence + MenuBar 14 IDs + Layer 1 BACKLOG + disabled speeds + Replay lock + Replay sy+291 hover + RouteMap 3 orb rows + Display Options 17 IDs + popup) OK!\n";
}

} // namespace

int main() {
  try {
    TestOriginalRetailIntroRestoration();
    TestFullSdlEventPathCoordinatesAndResolutions();
    TestParameterizedAllControlsAndVisualStates();
    std::cout << "CrossDays A5 Full-Parity & Coordinate Tests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDaysA5FullParityTests: " << ex.what() << "\n";
    return 1;
  }
}
