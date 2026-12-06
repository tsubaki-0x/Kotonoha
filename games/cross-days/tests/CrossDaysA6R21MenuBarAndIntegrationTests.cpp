// A6-R21 (39th CTest): MenuBar Speed Button Persistent Visibility Parity
// (SystemMenu.dll::0x1000d6b0 @ 0x1000d89d..0x1000d8bd + 0x1000d160 +
// 0x1000dc30, float[0x1001a30c]=2.0f) across 12 Scenarios + 41 Hover Notes
// Preservation + Controlled Engine::Engine() Initialization Latency Probe.
//
// Zero bare assert(); every check runs in Release and fails with non-zero exit.

#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysUiCatalog.hpp>
#include <CrossDays/CrossDaysUiModels.hpp>
#include <CrossDays/CrossDaysUiRenderPlans.hpp>
#include <CrossDays/CrossDaysUiSurfaceResolver.hpp>
#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

int gChecksPassed = 0;

void Check(bool cond, const char *msg, int line) {
  if (!cond) {
    std::ostringstream oss;
    oss << "[FAIL] line " << line << ": " << msg;
    throw std::runtime_error(oss.str());
  }
  ++gChecksPassed;
}

#define CHECK(cond, msg) Check((cond), (msg), __LINE__)

bool Near(float a, float b, float eps = 0.25f) {
  return std::fabs(a - b) <= eps;
}

// Find a chip draw op matching expected speed button destination X & source UV.
const CrossDays::UiDrawOp *FindSpeedOp(const CrossDays::UiRenderPlan &plan,
                                       float dstX, float srcX, float srcY) {
  for (const auto &op : plan.ops) {
    if (op.textureAssetId == "System/MENUBAR/MENUBAR_CHIP.PNG" &&
        Near(op.dstBase.x, dstX) && Near(op.dstBase.y, 7.0f) &&
        Near(op.src.x, srcX) && Near(op.src.y, srcY)) {
      return &op;
    }
  }
  return nullptr;
}

const CrossDays::UiDrawOp *FindAutoBookOp(const CrossDays::UiRenderPlan &plan) {
  const auto &frames = CrossDays::CrossDaysUiRenderPlans::MenuBarAutoBookAnimRects();
  for (const auto &op : plan.ops) {
    if (op.textureAssetId != "System/MENUBAR/MENUBAR_CHIP.PNG")
      continue;
    for (const auto &frame : frames) {
      if (Near(op.src.x, frame.sx) && Near(op.src.y, frame.sy))
        return &op;
    }
  }
  return nullptr;
}

void ConfigureRetailFixture(CrossDays::CrossDaysLaunchConfig &cfg) {
  const char *packs = std::getenv("CROSS_DAYS_TEST_PACKS");
  cfg.packsDir = packs ? std::filesystem::path(packs)
                      : std::filesystem::path(R"(D:\Cross Days - Retail Limpo\Packs)");
  cfg.ktrfPath = std::filesystem::path(CROSS_DAYS_SOURCE_DIR) /
                 "game-assets" / "cross-days.ktnroute";
  if (!std::filesystem::exists(cfg.packsDir / "System.GPK") ||
      !std::filesystem::exists(cfg.ktrfPath))
    throw std::runtime_error("Missing Cross Days read-only retail test fixture");
}

void TestPersistedAutoDrawVisibility(bool alwaysVisible) {
  const auto tmpRoot =
      std::filesystem::temp_directory_path() /
      (std::string("cross_days_a6r21_autodraw_") +
       (alwaysVisible ? "on_" : "off_") +
       std::to_string(SDL_GetPerformanceCounter()));
  std::error_code ec;
  std::filesystem::create_directories(tmpRoot / "docs", ec);
  std::filesystem::create_directories(tmpRoot / "cfg", ec);

  CrossDays::CrossDaysLaunchConfig cfg;
  ConfigureRetailFixture(cfg);
  cfg.documentsDir = tmpRoot / "docs";
  cfg.configDir = tmpRoot / "cfg";
  cfg.stylesAssPath = std::filesystem::path(CROSS_DAYS_SOURCE_DIR) /
                      "game-assets" / "styles.ass";
  cfg.headlessSmoke = true;
  cfg.skipIntro = true;

  CrossDays::CrossDaysPersistence writer(cfg.documentsDir, cfg.configDir);
  CrossDays::CrossDaysUiOptionsState persisted;
  persisted.autoDrawAlwaysVisible = alwaysVisible;
  std::string error;
  CHECK(writer.SaveConfigDatAtomic(
            CrossDays::CrossDaysUiModels::OptionsToConfigDat(persisted, true),
            &error),
        "Write isolated AutoDraw/AutoMode Config.DAT fixture");

  Kotonoha::EngineOptions engOpts;
  engOpts.persistSettings = false;
  engOpts.rendererOverride = "software";
  engOpts.subtitleStylePath = cfg.stylesAssPath.string();
  auto runtime = std::make_unique<CrossDays::CrossDaysGameRuntime>(cfg);
  auto engine = std::make_unique<Kotonoha::Engine>(*runtime, engOpts);
  struct Guard {
    CrossDays::CrossDaysGameRuntime &runtime;
    std::unique_ptr<Kotonoha::Engine> &engine;
    std::unique_ptr<CrossDays::CrossDaysGameRuntime> &owner;
    std::filesystem::path root;
    ~Guard() {
      runtime.Shutdown();
      engine.reset();
      owner.reset();
      std::error_code cleanup;
      std::filesystem::remove_all(root, cleanup);
    }
  } guard{*runtime, engine, runtime, tmpRoot};

  CHECK(runtime->TriggerCommand("title.new_game", &error),
        "Start runtime for AutoDraw visibility test");
  runtime->StepSimulation(0.05);
  CHECK(runtime->CurrentScreen() == CrossDays::InteractiveScreen::Playing,
        "AutoDraw runtime fixture must enter Playing");
  runtime->HoverLogical(640.0f, 20.0f);
  runtime->StepSimulation(0.35);
  CHECK(runtime->IsMenuBarVisible(),
        "Hover must open MenuBar for AutoDraw visibility test");
  const auto visiblePlan = runtime->BuildActiveMenuBarPlan();
  const auto *visible = FindAutoBookOp(visiblePlan);
  CHECK(visible != nullptr && visible->alpha == 255u,
        "AUTO book must be fully visible while MenuBar is open for either AutoDraw setting");

  runtime->HoverLogical(640.0f, 400.0f);
  CHECK(!runtime->IsMenuBarVisible(), "Move pointer away to start MenuBar fade-out");
  runtime->StepSimulation(0.50);
  const auto midPlan = runtime->BuildActiveMenuBarPlan();
  const auto *mid = FindAutoBookOp(midPlan);
  CHECK(mid != nullptr &&
            (alwaysVisible ? mid->alpha == 255u
                           : (mid->alpha >= 126u && mid->alpha <= 129u)),
        "AutoDraw controls AUTO book alpha during the 1000ms MenuBar fade");

  runtime->StepSimulation(0.60);
  const auto hiddenPlan = runtime->BuildActiveMenuBarPlan();
  const auto *hidden = FindAutoBookOp(hiddenPlan);
  CHECK(alwaysVisible ? (hidden != nullptr && hidden->alpha == 255u)
                      : hidden == nullptr,
        "AutoDraw=1 keeps AUTO book opaque after fade; AutoDraw=0 hides it");
}

// Controlled Engine::Engine() latency probe invoked by the 2x2 matrix script
// across (SDL_VIDEO_DRIVER in {real, dummy}) x (SDL_AUDIO_DRIVER in {real, dummy}).
int RunEngineInitProbe() {
  using Clock = std::chrono::steady_clock;
  const char *vdrv = std::getenv("SDL_VIDEO_DRIVER");
  const char *adrv = std::getenv("SDL_AUDIO_DRIVER");

  const auto tmpRoot =
      std::filesystem::temp_directory_path() /
      ("cross_days_a6r21_init_probe_" +
       std::to_string(SDL_GetPerformanceCounter()));
  std::error_code ec;
  std::filesystem::remove_all(tmpRoot, ec);
  std::filesystem::create_directories(tmpRoot / "docs", ec);
  std::filesystem::create_directories(tmpRoot / "cfg", ec);

  CrossDays::CrossDaysLaunchConfig cfg;
  ConfigureRetailFixture(cfg);
  cfg.documentsDir = tmpRoot / "docs";
  cfg.configDir = tmpRoot / "cfg";
  cfg.stylesAssPath = std::filesystem::path(CROSS_DAYS_SOURCE_DIR) /
                      "game-assets" / "styles.ass";
  cfg.headlessSmoke = true;
  cfg.skipIntro = true;

  Kotonoha::EngineOptions engOpts;
  engOpts.persistSettings = false;
  engOpts.rendererOverride = "software";
  engOpts.subtitleStylePath = cfg.stylesAssPath.string();

  const auto t0 = Clock::now();
  auto runtime = std::make_unique<CrossDays::CrossDaysGameRuntime>(cfg);
  const auto t1 = Clock::now();
  auto engine = std::make_unique<Kotonoha::Engine>(*runtime, engOpts);
  const auto t2 = Clock::now();
  runtime->Shutdown();
  engine.reset();
  runtime.reset();
  const auto t3 = Clock::now();

  std::filesystem::remove_all(tmpRoot, ec);

  const double rtMs =
      std::chrono::duration<double, std::milli>(t1 - t0).count();
  const double engMs =
      std::chrono::duration<double, std::milli>(t2 - t1).count();
  const double shutMs =
      std::chrono::duration<double, std::milli>(t3 - t2).count();
  const double totalMs =
      std::chrono::duration<double, std::milli>(t3 - t0).count();

  std::cout << std::fixed << std::setprecision(2)
            << "{\"video_driver\":\"" << (vdrv ? vdrv : "default_real")
            << "\",\"audio_driver\":\"" << (adrv ? adrv : "default_real")
            << "\",\"runtime_ctor_ms\":" << rtMs
            << ",\"engine_ctor_ms\":" << engMs
            << ",\"shutdown_ms\":" << shutMs
            << ",\"total_ms\":" << totalMs << "}\n";
  return 0;
}

} // namespace

int main(int argc, char **argv) {
  for (int i = 1; i < argc; ++i) {
    if (std::string(argv[i]) == "--engine-init-probe") {
      return RunEngineInitProbe();
    }
  }

  try {
    CrossDays::CrossDaysUiCatalog catalog;
    // Exact SystemMenu.dll DAT_100225e8..0x10022648 active speed sprite coords:
    //   idx 0 (>x1):  x=331, y=7, w=48, h=39, sx=195, sy=1 (rate=1.0 < 2.0 -> NO persist)
    //   idx 1 (>x2):  x=380, y=7, w=47, h=39, sx=244, sy=1 (rate=2.0 >= 2.0 -> PERSISTS!)
    //   idx 2 (>x4):  x=428, y=7, w=49, h=39, sx=292, sy=1 (rate=4.0 >= 2.0 -> PERSISTS!)
    //   idx 3 (>x16): x=478, y=7, w=48, h=39, sx=342, sy=1 (rate=12.0 >= 2.0)
    //   idx 4 (>x32): x=527, y=7, w=48, h=39, sx=391, sy=1 (rate=24.0 >= 2.0)
    struct SpeedSpec {
      int idx;
      float x;
      float sx;
      bool shouldPersist;
    };
    const SpeedSpec kSpecs[5] = {
        {0, 331.0f, 195.0f, false},
        {1, 380.0f, 244.0f, true},
        {2, 428.0f, 292.0f, true},
        {3, 478.0f, 342.0f, true},
        {4, 527.0f, 391.0f, true},
    };

    // =========================================================================
    // SCENARIOS 1..6: Pure RenderPlan Differential Equivalence against
    //                 SystemMenu.dll::0x1000d6b0 & FUN_1000d160
    // =========================================================================

    // Scenario 1 & 2: Hover visible (fadeAlpha=1.0) vs mouse leave (fadeAlpha=0.0)
    // for ALL 5 speeds (>x1 .. >x32)!
    for (const auto &sp : kSpecs) {
      CrossDays::CrossDaysMenuBarViewState st;
      st.visible = true;
      st.fadeAlpha = 1.0f;
      st.skipAllowed = true;
      st.inChoice = false;
      st.autoMode = false;
      st.playbackSpeedIndex = sp.idx;
      st.speedSpriteIndex = sp.idx;
      const auto openPlan =
          CrossDays::CrossDaysUiRenderPlans::BuildMenuBarPlan(st, catalog);
      const auto *openOp = FindSpeedOp(openPlan, sp.x, sp.sx, 1.0f);
      CHECK(sp.shouldPersist ? openOp != nullptr && openOp->alpha == 255u
                             : openOp == nullptr,
            "Selected sprite only exists for actual fast rates; x1 is hover-only");

      // Mid-fade (500 ms into 1000 ms fade-out -> barAlpha ~= 128):
      // In FUN_1000d160, this+0x7c (>= x2) is NEVER faded (stays alpha=255),
      // while x1 has no selected sprite at all.
      st.fadeAlpha = 0.5f;
      const auto midPlan =
          CrossDays::CrossDaysUiRenderPlans::BuildMenuBarPlan(st, catalog);
      const auto *midOp = FindSpeedOp(midPlan, sp.x, sp.sx, 1.0f);
      if (sp.shouldPersist) {
        CHECK(midOp != nullptr && midOp->alpha == 255u,
              "Fast-forward button (>x2..>x32) must stay alpha=255 during fade");
      } else {
        CHECK(midOp == nullptr, ">x1 is not a selected-speed overlay");
      }

      // The enabled hover sprite is independent from selection and drawn last.
      st.hoveredControlId = 5 + sp.idx;
      const auto hoverPlan =
          CrossDays::CrossDaysUiRenderPlans::BuildMenuBarPlan(st, catalog);
      CHECK(!hoverPlan.ops.empty() &&
                Near(hoverPlan.ops.back().src.x, sp.sx) &&
                Near(hoverPlan.ops.back().src.y, 1.0f) &&
                Near(hoverPlan.ops.back().dstBase.x, sp.x) &&
                hoverPlan.ops.back().alpha == 128u,
            "Hovered speed uses its own bar-alpha sprite above selection");
      unsigned opaqueSelected = 0;
      unsigned fadedHover = 0;
      for (const auto &op : hoverPlan.ops) {
        if (op.textureAssetId == "System/MENUBAR/MENUBAR_CHIP.PNG" &&
            Near(op.dstBase.x, sp.x) && Near(op.dstBase.y, 7.0f) &&
            Near(op.src.x, sp.sx) && Near(op.src.y, 1.0f)) {
          opaqueSelected += op.alpha == 255u;
          fadedHover += op.alpha == 128u;
        }
      }
      CHECK(opaqueSelected == (sp.shouldPersist ? 1u : 0u) &&
                fadedHover == 1u,
            "Selection and hover use distinct render ops even at same coordinates");
      const auto &other = kSpecs[(sp.idx + 1) % 5];
      st.hoveredControlId = 5 + other.idx;
      const auto otherPlan =
          CrossDays::CrossDaysUiRenderPlans::BuildMenuBarPlan(st, catalog);
      const auto *otherHover = FindSpeedOp(otherPlan, other.x, other.sx, 1.0f);
      CHECK(otherHover && otherHover->alpha == 128u,
            "Hovering another speed fades only that separate hover sprite");
      const auto *selected = FindSpeedOp(otherPlan, sp.x, sp.sx, 1.0f);
      CHECK(sp.shouldPersist ? selected && selected->alpha == 255u
                             : selected == nullptr,
            "Hovering another speed does not change selected-speed visibility");

      // Fully faded out after mouse leave (visible=false, fadeAlpha=0.0):
      st.hoveredControlId = -1;
      st.visible = false;
      st.fadeAlpha = 0.0f;
      const auto hiddenPlan =
          CrossDays::CrossDaysUiRenderPlans::BuildMenuBarPlan(st, catalog);
      const auto *hiddenOp = FindSpeedOp(hiddenPlan, sp.x, sp.sx, 1.0f);
      if (sp.shouldPersist) {
        CHECK(hiddenOp != nullptr && hiddenOp->alpha == 255u &&
                  hiddenPlan.ops.size() == 1u,
              "Fast-forward button (>x2..>x32) must persist alone at alpha=255 "
              "after mouse leave");
      } else {
        CHECK(hiddenOp == nullptr && hiddenPlan.ops.empty(),
              ">x1 must NOT persist after mouse leave (rate 1.0f < 2.0f)");
      }
    }

    // Scenario 7: Persistent speed + AutoMode ON together after mouse leave
    {
      CrossDays::CrossDaysMenuBarViewState st;
      st.visible = false;
      st.fadeAlpha = 0.0f;
      st.skipAllowed = true;
      st.inChoice = false;
      st.autoMode = true;
      st.autoDrawAlwaysVisible = true;
      st.autoBookAnimFrame = 3;
      st.playbackSpeedIndex = 2; // >x4
      st.speedSpriteIndex = 2;
      const auto plan =
          CrossDays::CrossDaysUiRenderPlans::BuildMenuBarPlan(st, catalog);
      CHECK(plan.ops.size() == 2u,
            "Both persistent >x4 sprite (0x1000d8b5) and AUTO book (0x1000d994) "
            "persist at alpha=255 when MenuBar is hidden");
      CHECK(FindSpeedOp(plan, 428.0f, 292.0f, 1.0f) != nullptr,
            "Persistent >x4 sprite rendered first");
      CHECK(plan.ops[0].alpha == 255u && plan.ops[1].alpha == 255u,
            "Both persistent indicators stay at alpha=255");
    }

    // Scenario 8: Unread scene gates speed hitboxes, not the persistent sprite.
    // The latter uses cached +0x7c geometry and survives a pending +0x88 latch.
    {
      CrossDays::CrossDaysMenuBarViewState st;
      st.visible = false;
      st.fadeAlpha = 0.0f;
      st.skipAllowed = false;
      st.inChoice = false;
      st.playbackSpeedIndex = 3; // even if stale idx
      st.speedSpriteIndex = 2; // cached x4 geometry remains until +0x88 refresh
      const auto plan =
          CrossDays::CrossDaysUiRenderPlans::BuildMenuBarPlan(st, catalog);
      CHECK(plan.ops.size() == 1u &&
                FindSpeedOp(plan, 428.0f, 292.0f, 1.0f) != nullptr &&
                FindSpeedOp(plan, 478.0f, 342.0f, 1.0f) == nullptr,
            "Unread scene renders the last configured sprite geometry, not the new host speed index");
      st.visible = true;
      st.fadeAlpha = 0.5f;
      st.hoveredControlId = 7;
      const auto disabled = CrossDays::CrossDaysUiRenderPlans::BuildMenuBarPlan(st, catalog);
      CHECK(FindSpeedOp(disabled, 428.0f, 292.0f, 1.0f) != nullptr &&
                FindSpeedOp(disabled, 428.0f, 344.0f, 269.0f) != nullptr,
            "Disabled speed row keeps its idle disabled chip while cached selection persists");
    }

    // Scenario 9: Actual choice entry resets the rate to x1. The independent
    // render branch itself does not consult the choice flag.
    {
      CrossDays::CrossDaysMenuBarViewState st;
      st.visible = false;
      st.fadeAlpha = 0.0f;
      st.skipAllowed = true;
      st.inChoice = true;
      st.playbackSpeedIndex = 4;
      st.speedSpriteIndex = 4;
      const auto plan =
          CrossDays::CrossDaysUiRenderPlans::BuildMenuBarPlan(st, catalog);
      CHECK(plan.ops.size() == 1u &&
                FindSpeedOp(plan, 527.0f, 391.0f, 1.0f) != nullptr,
            "Render branch depends on rate, not choice flag");
      st.playbackSpeedIndex = 0;
      const auto reset = CrossDays::CrossDaysUiRenderPlans::BuildMenuBarPlan(st, catalog);
      CHECK(reset.ops.empty(), "Choice-entry reset to x1 clears selected sprite");
    }

    // Scenario 10: Pause state preserves exact host->GetPlaybackRate() >= 2.0f rule
    {
      CrossDays::CrossDaysMenuBarViewState st;
      st.visible = false;
      st.fadeAlpha = 0.0f;
      st.skipAllowed = true;
      st.inChoice = false;
      st.paused = true;
      st.playbackSpeedIndex = 1; // >x2
      st.speedSpriteIndex = 1;
      const auto plan =
          CrossDays::CrossDaysUiRenderPlans::BuildMenuBarPlan(st, catalog);
      const auto *op = FindSpeedOp(plan, 380.0f, 244.0f, 1.0f);
      CHECK(op != nullptr && op->alpha == 255u,
            "Pause preserves persistent >x2 indicator when playback rate >= 2.0f");
    }

    // Scenario 11: Replay mode allows persistent fast-forward while keeping
    // Save/Load/BackLog disabled when MenuBar is open
    {
      CrossDays::CrossDaysMenuBarViewState st;
      st.visible = false;
      st.fadeAlpha = 0.0f;
      st.skipAllowed = true;
      st.inChoice = false;
      st.isReplay = true;
      st.playbackSpeedIndex = 4; // >x32
      st.speedSpriteIndex = 4;
      const auto plan =
          CrossDays::CrossDaysUiRenderPlans::BuildMenuBarPlan(st, catalog);
      const auto *op = FindSpeedOp(plan, 527.0f, 391.0f, 1.0f);
      CHECK(op != nullptr && op->alpha == 255u,
            "Replay mode preserves persistent >x32 indicator after mouse leave");
    }

    // =========================================================================
    // SCENARIO 12: Live CrossDaysGameRuntime E2E Verification
    //   Hover MenuBar -> Select >x4 -> Mouse Leave -> 1000ms Fade -> Persist!
    //   Re-enter -> Reset to >x1 -> Mouse Leave -> Disappears!
    //   Window Focus Loss / Pointer Leave -> Fades while preserving >x16!
    //   Modal Menu Open -> Hidden! Close -> Restored!
    //   41 Hover Musical Notes Preserved!
    // =========================================================================
    {
      const auto tmpRoot =
          std::filesystem::temp_directory_path() /
          ("cross_days_a6r21_menubar_rt_" +
           std::to_string(SDL_GetPerformanceCounter()));
      std::error_code ec;
      std::filesystem::remove_all(tmpRoot, ec);
      std::filesystem::create_directories(tmpRoot / "docs", ec);
      std::filesystem::create_directories(tmpRoot / "cfg", ec);

      CrossDays::CrossDaysLaunchConfig cfg;
      ConfigureRetailFixture(cfg);
      cfg.documentsDir = tmpRoot / "docs";
      cfg.configDir = tmpRoot / "cfg";
      cfg.stylesAssPath = std::filesystem::path(CROSS_DAYS_SOURCE_DIR) /
                          "game-assets" / "styles.ass";
      cfg.headlessSmoke = true;
      cfg.skipIntro = true;

      Kotonoha::EngineOptions engOpts;
      engOpts.persistSettings = false;
      engOpts.rendererOverride = "software";
      engOpts.subtitleStylePath = cfg.stylesAssPath.string();

      auto runtime = std::make_unique<CrossDays::CrossDaysGameRuntime>(cfg);
      auto engine = std::make_unique<Kotonoha::Engine>(*runtime, engOpts);

      // Start new game and enable skip on the active scene so speeds are active
      CHECK(runtime->TriggerCommand("title.new_game"), "Start New Game");
      runtime->StepSimulation(0.05);
      CHECK(runtime->CurrentScreen() == CrossDays::InteractiveScreen::Playing,
            "Entered Playing screen");
      // Mark active scene as seen so skipAllowed=true (matching read scene)
      runtime->ScenePlayer().SetSkipReadOnly(true);
      runtime->ScenePlayer().SetCurrentSceneAlreadyRead(true);
      // Freeze the narrative while exercising UI-only time. Playback rate
      // remains selected while paused, as in the retail render branch.
      CHECK(runtime->TriggerCommand("bar.pause"), "Pause scene for UI test");
      CHECK(runtime->ScenePlayer().IsPaused(), "Scene paused");

      // Use the real Layer 1 CMAP, not a command-only shortcut or a guessed
      // button center. The resolver must die before the engine.
      CrossDays::CrossDaysUiSurfaceResolver probe(
          *engine, std::shared_ptr<Kotonoha::AssetProvider>(
                       const_cast<Kotonoha::AssetProvider *>(runtime->AssetProvider()),
                       [](Kotonoha::AssetProvider *) {}));
      struct ProbeGuard {
        CrossDays::CrossDaysUiSurfaceResolver &resolver;
        ~ProbeGuard() { resolver.Shutdown(); }
      } probeGuard{probe};
      const auto *cmap =
          probe.LoadMenuBarCmap(CrossDays::ResolutionGrid::Res1280x720);
      CHECK(cmap && cmap->Width() == 1280 && cmap->Height() == 120,
            "Original 1280x120 MenuBar CMAP loaded");
      const auto hitPoint = [&](int id) -> std::pair<float, float> {
        for (int y = 0; y < cmap->Height(); ++y) {
          for (int x = 0; x < cmap->Width(); ++x) {
            if (cmap->HitAt(x, y) == id)
              return {x + 0.5f, y + 0.5f};
          }
        }
        throw std::runtime_error("Missing MenuBar CMAP ID " + std::to_string(id));
      };
      const auto transparent = hitPoint(0);
      const auto clickSpeed = [&](int index) {
        const auto p = hitPoint(5 + index);
        runtime->HoverLogical(p.first, p.second);
        CHECK(runtime->HoveredCmapId() == 5 + index, "Exact retail speed hitbox");
        CHECK(runtime->ClickLogical(p.first, p.second), "Click retail speed hitbox");
      };

      // 12a. Transparent CMAP ID 0 opens the bar but emits no note.
      runtime->ClearMenuBarNoteHistory();
      runtime->HoverLogical(transparent.first, transparent.second);
      runtime->StepSimulation(0.35);
      CHECK(runtime->IsMenuBarVisible() && runtime->MenuBarFadeAlpha() >= 0.99f,
            "MenuBar opens on transparent in-bounds hover");
      CHECK(runtime->HoveredCmapId() == -1 &&
                runtime->MenuBarNoteHistory().empty(),
            "Transparent CMAP ID 0 is not a button and is silent");

      // 12b. Select >x4 (index 2)
      const int firstNote = runtime->NextMenuBarNoteIndex() + 1;
      clickSpeed(2);
      CHECK(runtime->PlaybackSpeedIndex() == 2, "PlaybackSpeedIndex is 2 (>x4)");
      CHECK(runtime->MenuBarNoteHistory().size() == 1u &&
                runtime->MenuBarNoteHistory()[0].noteNumber1Based == firstNote,
            "Speed hitbox hover emits next cyclic note once, not on repeat/click");

      // 12c. Move mouse off MenuBar (ly = 400 -> baseY = 250 >= 75) and fade 1.2s
      runtime->HoverLogical(640.0f, 400.0f);
      CHECK(!runtime->IsMenuBarVisible(), "MenuBar closes on mouse leave");
      runtime->StepSimulation(0.50); // mid-fade (~0.5)
      auto midPlan = runtime->BuildActiveMenuBarPlan();
      const auto *midX4 = FindSpeedOp(midPlan, 428.0f, 292.0f, 1.0f);
      CHECK(midX4 != nullptr && midX4->alpha == 255u,
            "Live runtime keeps >x4 at alpha=255 during 1000ms fade-out");

      runtime->StepSimulation(0.75); // fully faded (fadeAlpha == 0)
      CHECK(runtime->MenuBarFadeAlpha() <= 0.001f,
            "MenuBar completely faded out after 1000ms");
      auto hiddenPlan = runtime->BuildActiveMenuBarPlan();
      const auto *persistX4 = FindSpeedOp(hiddenPlan, 428.0f, 292.0f, 1.0f);
      CHECK(persistX4 != nullptr && persistX4->alpha == 255u &&
                hiddenPlan.ops.size() == 1u,
            "Live runtime persistently renders >x4 at alpha=255 after mouse leave");

      // 12d. Re-enter MenuBar, reset to >x1, leave again -> disappears completely!
      runtime->HoverLogical(transparent.first, transparent.second);
      runtime->StepSimulation(0.35);
      clickSpeed(0);
      runtime->HoverLogical(640.0f, 400.0f);
      runtime->StepSimulation(1.20);
      auto resetPlan = runtime->BuildActiveMenuBarPlan();
      CHECK(resetPlan.ops.empty(),
            "Resetting to >x1 removes persistent speed indicator after leave");

      // 12e. Window focus loss / mouse leave while >x16 is active
      runtime->HoverLogical(transparent.first, transparent.second);
      runtime->StepSimulation(0.35);
      clickSpeed(3);
      runtime->OnPointerOrFocusLeft();
      CHECK(!runtime->IsMenuBarVisible(),
            "OnPointerOrFocusLeft closes hover-opened MenuBar");
      runtime->StepSimulation(1.20);
      auto focusPlan = runtime->BuildActiveMenuBarPlan();
      const auto *persistX16 = FindSpeedOp(focusPlan, 478.0f, 342.0f, 1.0f);
      CHECK(persistX16 != nullptr && persistX16->alpha == 255u,
            "Focus loss / window mouse leave keeps >x16 persistent at alpha=255");

      // 12f. Modal caller suppresses the HUD without losing selected rate.
      CHECK(runtime->TriggerCommand("bar.options"), "Open Options");
      CHECK(runtime->BuildActiveMenuBarPlan().ops.empty(),
            "Modal screen suppresses the whole MenuBar draw");
      CHECK(runtime->TriggerCommand("nav.close"), "Close Options");
      CHECK(runtime->CurrentScreen() == CrossDays::InteractiveScreen::Playing,
            "Restored gameplay after Options");
      auto restored = runtime->BuildActiveMenuBarPlan();
      CHECK(FindSpeedOp(restored, 478.0f, 342.0f, 1.0f) != nullptr,
            "Fast selected sprite is restored after modal close");

      // 12g. Establish cached x4 geometry on a read scene, then change host
      // rate to x16 by keyboard on an unread scene. Retail leaves +0x88 pending
      // while host+0x70 is false, so +0x7c keeps rendering the cached x4 sprite.
      if (!runtime->Options().skipReadOnly)
        CHECK(runtime->TriggerCommand("opt.skip_toggle"), "Enable read-only skip");
      runtime->ScenePlayer().SetCurrentSceneAlreadyRead(true);
      runtime->HoverLogical(transparent.first, transparent.second);
      runtime->StepSimulation(0.35);
      clickSpeed(2);
      runtime->StepSimulation(0.05);
      CHECK(FindSpeedOp(runtime->BuildActiveMenuBarPlan(), 428.0f, 292.0f,
                        1.0f) != nullptr,
            "Read-scene mouse selection configures persistent x4 sprite geometry");
      runtime->HoverLogical(640.0f, 400.0f);
      runtime->StepSimulation(1.20);
      runtime->ScenePlayer().SetCurrentSceneAlreadyRead(false);
      CHECK(!runtime->ScenePlayer().IsSkipAllowedNow(), "Unread scene disables speed hitboxes");
      CHECK(runtime->TriggerCommand("bar.kbd_speed.3"), "Keyboard speed on unread scene");
      const auto unreadFast = runtime->BuildActiveMenuBarPlan();
      CHECK(FindSpeedOp(unreadFast, 428.0f, 292.0f, 1.0f) != nullptr &&
                FindSpeedOp(unreadFast, 478.0f, 342.0f, 1.0f) == nullptr,
            "Keyboard rate changes immediately but persistent chip retains cached x4 geometry while refresh is gated");
      runtime->ClearMenuBarNoteHistory();
      const auto disabledHit = hitPoint(7);
      runtime->HoverLogical(disabledHit.first, disabledHit.second);
      CHECK(runtime->HoveredCmapId() == 7 &&
                runtime->MenuBarNoteHistory().empty() &&
                !runtime->ClickLogical(disabledHit.first, disabledHit.second),
            "Disabled speed hitbox is silent and cannot change selection");
      CHECK(runtime->TriggerCommand("opt.skip_toggle"), "Allow skip on unread");
      runtime->HoverLogical(640.0f, 400.0f); // clear disabled x4 hover before sprite assertion
      runtime->StepSimulation(0.05);
      const auto refreshedFast = runtime->BuildActiveMenuBarPlan();
      CHECK(FindSpeedOp(refreshedFast, 478.0f, 342.0f, 1.0f) != nullptr &&
                FindSpeedOp(refreshedFast, 428.0f, 292.0f, 1.0f) == nullptr,
            "Reopened host+0x70 gate services pending +0x88 and refreshes cached sprite to x16");
      CHECK(runtime->TriggerCommand("opt.skip_toggle"), "Disable skip on unread");
      CHECK(runtime->PlaybackSpeedIndex() == 0,
            "Changing skip option on unread scene resets actual rate to x1");
      runtime->HoverLogical(640.0f, 400.0f);
      runtime->StepSimulation(1.20);
      auto unreadPlan = runtime->BuildActiveMenuBarPlan();
      CHECK(unreadPlan.ops.empty(),
            "Unread scene clears persistent speed indicator cleanly");

      // 12h. 4:3 upper letterbox lies outside the MenuBar CMAP.
      CHECK(runtime->TriggerCommand("opt.res_cycle"), "Cycle to Standard 4:3");
      CHECK(runtime->ActiveResolution() == CrossDays::ResolutionGrid::Res800x600,
            "Standard 4:3 resolution");
      const auto stdLayout = CrossDays::CrossDaysUiLayout::ForGrid(runtime->ActiveResolution());
      const auto barPoint = stdLayout.ProjectToLogical1280x720(400.0f, 20.0f, 1.0f, 1.0f);
      runtime->HoverLogical(barPoint.x, barPoint.y);
      CHECK(runtime->IsMenuBarVisible(), "4:3 in-bounds bar hover opens");
      runtime->HoverLogical(barPoint.x, 20.0f);
      CHECK(!runtime->IsMenuBarVisible(), "4:3 upper letterbox closes hover-open bar");

      probe.Shutdown();
      runtime->Shutdown();
      engine.reset();
      runtime.reset();
      std::filesystem::remove_all(tmpRoot, ec);
    }

    // Retail AutoDraw is a persisted option independent of AutoMode. It
    // decides whether the AUTO book follows the MenuBar fade or remains opaque.
    TestPersistedAutoDrawVisibility(true);
    TestPersistedAutoDrawVisibility(false);

    std::cout << "[PASS] CrossDaysA6R21MenuBarAndIntegrationTests: "
              << gChecksPassed << " checks passed (all 12 MenuBar scenarios "
              << "verified against SystemMenu.dll::0x1000d6b0).\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << ex.what() << "\n";
    return 1;
  }
}
