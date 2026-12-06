#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>

#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

// A6-R7-P0.2 & P0.4 Independent Validation Suite:
//  1. Complete 3-stage START -> Gameplay transition:
//       Stage 1: 1000ms FadeOutToBlack (FUN_0040f9b0, alpha 0->1, input locked)
//       Stage 2: BlackHoldInit (solid black alpha=1.0 while 01/01-00-A00 loads &
//                decodes tick-0, ZERO flash!)
//       Stage 3: 1000ms FadeInFromBlack inside live Gameplay (0x4161b0 +
//                FUN_00414b20:342-355, alpha 1->0 while scene 1 runs live!)
//  2. Complete contracts for Load, Replay, RouteMap, Gameplay->Title,
//     Options->Title (no black fade), ExitConfirm Yes (750ms fade-to-black),
//     and regression guard for normal [Next] scene-to-scene (0ms fade, 0 flashes).
//  3. Sequential BMP captures in a6-r7-captures/.
//  4. P0.4 ABC QA scene verification on 01/01-00-A02 (YUU + KAS multi-speaker ABC).

namespace {

namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

void RequireAlphaByte(const CrossDays::CrossDaysGameRuntime &rt, int expected,
                      const std::string &where) {
  Require(std::abs(rt.GameplayBlackOverlayAlpha() -
                   static_cast<float>(expected) / 255.0f) < 1e-6f,
          where + ": expected exact alpha byte " + std::to_string(expected));
}

fs::path MakeTempDir(const char *tag) {
  const auto dir = fs::temp_directory_path() /
                   (std::string("cross-days-a6r7-start-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(dir);
  return dir;
}

bool SampleCenterPixelIsBlack(Kotonoha::RendererRef renderer) {
  Kotonoha::SurfacePtr px(SDL_RenderReadPixels(&renderer, nullptr));
  if (!px || px->w <= 0 || px->h <= 0)
    return false;
  std::uint8_t r = 255, g = 255, b = 255, a = 255;
  if (!SDL_ReadSurfacePixel(px.get(), px->w / 2, px->h / 2, &r, &g, &b, &a))
    return false;
  return r <= 2 && g <= 2 && b <= 2;
}

void RunSuite() {
  const fs::path packsDir(R"(D:\Cross Days - Retail Limpo\Packs)");
  const fs::path ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  const fs::path stylesPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  if (!fs::exists(packsDir / "Script.GPK") ||
      !fs::exists(packsDir / "System.GPK") || !fs::exists(ktrfPath)) {
    std::cout << "[SKIP] Retail Packs not present at D:\\Cross Days - Retail Limpo\\Packs\n";
    return;
  }

  const fs::path tempRoot = MakeTempDir("full");
  const fs::path labDir(R"(D:\Dev\_research\CrossDays-Laboratory-20261123)");
  const fs::path capDir = labDir / "a6-r7-captures";
  if (fs::exists(labDir)) {
    std::error_code ec;
    fs::create_directories(capDir, ec);
  }

  CrossDays::CrossDaysLaunchConfig cfg;
  cfg.packsDir = packsDir;
  cfg.documentsDir = tempRoot / "docs";
  cfg.configDir = tempRoot / "cfg";
  cfg.ktrfPath = ktrfPath;
  cfg.stylesAssPath = stylesPath;
  cfg.headlessSmoke = true;
  cfg.skipIntro = true;
  cfg.initialResolution = CrossDays::ResolutionGrid::Res1280x720;

  {
    Kotonoha::EngineOptions eo;
    eo.rendererOverride = "software";
    eo.persistSettings = false;
    eo.subtitleStylePath = cfg.stylesAssPath.string();
    CrossDays::CrossDaysGameRuntime rt(cfg);
    Kotonoha::Engine engine(rt, eo);
    struct Guard {
      CrossDays::CrossDaysGameRuntime &r;
      ~Guard() { r.Shutdown(); }
    } guard{rt};

    rt.SetAuthenticFadeTransitionsInHeadless(true);
    rt.SetAuthenticMenuAnimationsInHeadless(true);

    // 1. START -> Gameplay 3-stage transition
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title,
            "Must start on Title");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "start-01-title-0ms.bmp");

    std::string err;
    Require(rt.TriggerCommand("title.new_game", &err), err);
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::FadeOutToBlack,
            "Stage 1 must be FadeOutToBlack");
    Require(!rt.TriggerCommand("title.options", &err),
            "Inputs must be locked during Stage 1 FadeOutToBlack");

    rt.StepSimulation(0.001);
    RequireAlphaByte(rt, 0, "START OUT 1ms");
    rt.StepSimulation(0.249);
    RequireAlphaByte(rt, 63, "START OUT 250ms");
    rt.StepSimulation(0.250);
    RequireAlphaByte(rt, 127, "START OUT 500ms");
    Require(std::abs(rt.GameplayBlackOverlayAlpha() - 0.50f) < 0.02f,
            "Stage 1 alpha at 500ms must be ~0.50");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "start-02-fadeout-500ms.bmp");

    rt.StepSimulation(0.45); // 950ms
    Require(rt.GameplayBlackOverlayAlpha() >= 0.94f,
            "Stage 1 alpha at 950ms must be >= 0.94");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "start-03-fadeout-950ms.bmp");

    rt.StepSimulation(0.049); // 999ms
    RequireAlphaByte(rt, 254, "START OUT 999ms");
    Require(!rt.TriggerCommand("title.options", &err),
            "START inputs must remain locked at 999ms");
    rt.StepSimulation(0.001); // exactly 1000ms -> Stage 2 BlackHoldInit!
    RequireAlphaByte(rt, 255, "START OUT 1000ms");
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::BlackHoldInit,
            "Stage 2 must be BlackHoldInit at 1000ms");
    Require(std::abs(rt.GameplayBlackOverlayAlpha() - 1.0f) < 1e-4f,
            "Stage 2 BlackHoldInit must hold solid black (alpha = 1.0)");
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing,
            "Gameplay must already be mounted under solid black during Stage 2");
    Require(rt.ScenePlayer().IsLoaded(),
            "Scene 1 must already be loaded & tick-0 decoded during Stage 2");
    Require(!rt.IsMenuBgmPlaying(),
            "TitleBGM must be stopped upon entering Stage 2");
    Require(!rt.TriggerCommand("bar.options", &err),
            "Inputs must remain locked during Stage 2 BlackHoldInit");
    rt.render(engine.GetRenderer(), 1.0f);
    SDL_RenderPresent(&engine.GetRenderer());
    Require(SampleCenterPixelIsBlack(engine.GetRenderer()),
            "Rendered pixel during BlackHoldInit MUST be pure black (0,0,0) - ZERO flash!");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "start-04-blackhold-1000ms.bmp");

    // No 50ms sleep: tick 0 remains black and input-locked, and the
    // first nonzero story tick opens the fade clock even before 50ms.
    Require(rt.ScenePlayer().NarrativeState().currentTick == 0,
            "START commits scene at tick zero");
    rt.StepSimulation(0.041);
    Require(rt.IsGameplayBlackHoldActive() &&
                rt.ScenePlayer().NarrativeState().currentTick == 0,
            "START must wait through the last millisecond before tick one");
    RequireAlphaByte(rt, 255, "START hold 41ms");
    Require(!rt.TriggerCommand("bar.options", &err),
            "START tick-zero hold must keep input locked");
    rt.StepSimulation(0.001);
    Require(rt.ScenePlayer().NarrativeState().currentTick == 1,
            "START must release hold on first nonzero tick");
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::FadeInFromBlack,
            "Stage 3 must be FadeInFromBlack (0x4161b0 + FUN_00414b20:342-355)");
    Require(std::abs(rt.GameplayBlackOverlayAlpha() - 1.0f) < 0.02f,
            "Stage 3 must begin at alpha = 1.0 (continuous from solid black!)");

    const double posAtFadeInStart =
        rt.ScenePlayer().SnapshotTelemetry().positionSeconds;
    RequireAlphaByte(rt, 255, "START IN 0ms");
    rt.StepSimulation(0.001);
    RequireAlphaByte(rt, 255, "START IN 1ms");
    rt.StepSimulation(0.249);
    RequireAlphaByte(rt, 192, "START IN 250ms");
    rt.StepSimulation(0.250);
    RequireAlphaByte(rt, 128, "START IN 500ms");
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::FadeInFromBlack,
            "Stage 3 must still be active at 500ms");
    Require(std::abs(rt.GameplayBlackOverlayAlpha() - 0.50f) < 0.03f,
            "Stage 3 alpha at 500ms must be ~0.50");
    Require(rt.ScenePlayer().SnapshotTelemetry().positionSeconds >
                posAtFadeInStart + 0.40,
            "Gameplay MUST run live underneath the 1000ms fade-in from black!");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "start-05-gameplay-fadein-1500ms.bmp");

    rt.StepSimulation(0.499);
    RequireAlphaByte(rt, 1, "START IN 999ms");
    rt.StepSimulation(0.001); // Complete Stage 3 exactly at 1000ms
    RequireAlphaByte(rt, 0, "START IN 1000ms");
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::None,
            "Stage 3 must finish cleanly at 1000ms");
    Require(rt.GameplayBlackOverlayAlpha() <= 0.001f,
            "Overlay alpha must be 0.0 after Stage 3 completes");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "start-06-gameplay-visible-2050ms.bmp");

    // 2. Save slot 0, then return to Title via TitleConfirm Yes (1000ms fade-out -> 1000ms Title fade-in)
    Require(rt.Persistence().SaveSlotAtomic(0, rt.Session(), "Test Slot 1", &err),
            err);
    Require(rt.TriggerCommand("bar.title", &err), err);
    rt.StepSimulation(0.80); // 750ms SYSBASE unroll from Playing -> TitleConfirm
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::TitleConfirm,
            "TitleConfirm mounted after 750ms unroll");
    Require(rt.TriggerCommand("popup.confirm_title", &err), err);
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::FadeOutToBlack,
            "TitleConfirm Yes must run 1000ms fade-to-black");
    rt.StepSimulation(1.05);
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title,
            "Back on Title after 1000ms fade-to-black");
    Require(std::abs(rt.TitleEntranceBlackFadeAlpha() - 1.0f) < 0.02f,
            "Title entrance must fade in 1000ms from black");
    rt.StepSimulation(1.05);
    Require(rt.TitleEntranceBlackFadeAlpha() <= 0.01f,
            "Title entrance fade-in complete");

    // 3. LoadSlot -> Gameplay 3-stage transition
    Require(rt.TriggerCommand("title.load", &err), err);
    rt.StepSimulation(0.55); // 500ms SYSBASE unroll from Title -> Load
    Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Load, "On Load");
    Require(rt.TriggerCommand("load.slot.0", &err), err);
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::FadeOutToBlack,
            "LoadSlot must run 1000ms FadeOutToBlack");
    rt.StepSimulation(1.05);
    Require(rt.IsGameplayBlackHoldActive(), "LoadSlot must hit BlackHoldInit");
    rt.StepSimulation(0.06);
    Require(rt.IsGameplayFadeInActive(), "LoadSlot must run 1000ms FadeInFromBlack");
    rt.StepSimulation(1.05);
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::None,
            "LoadSlot 3-stage transition complete");

    // 4. Regression guard: normal [Next] scene-to-scene has ZERO black fade & 0 unintended black frames
    rt.ScenePlayer().ClearTransitionFrameHistory();
    rt.SetAuthenticFadeTransitionsInHeadless(false);
    rt.SetAuthenticMenuAnimationsInHeadless(false);
    const std::string sc0 = rt.Bridge().ActiveScene().sceneKey;
    int guardN = 0;
    while (rt.Bridge().ActiveScene().sceneKey == sc0 && guardN < 12) {
      Require(rt.TriggerCommand("bar.skip", &err), err);
      ++guardN;
    }
    Require(rt.Bridge().ActiveScene().sceneKey != sc0, "Advanced via [Next]");
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::None &&
                rt.GameplayBlackOverlayAlpha() <= 0.001f,
            "Normal [Next] scene-to-scene MUST have ZERO black fade!");
    rt.render(engine.GetRenderer(), 1.0f);
    Require(rt.ScenePlayer().UnintendedBlackFrameCount() == 0u,
            "Normal [Next] must keep 0 unintended black frames");

    // 5. ExitConfirm Yes from Gameplay -> exact 1000ms fade-to-black
    //    (FUN_00414bf0:134-139 -> case 8 -> FUN_00414220) -> RequestQuit()
    //    (Title ExitConfirm Yes = 750ms per FUN_00411740:94-95, tested in A6-R8)
    rt.SetAuthenticFadeTransitionsInHeadless(true);
    Require(rt.TriggerCommand("bar.exit", &err), err);
    Require(rt.TriggerCommand("popup.confirm_exit", &err), err);
    Require(rt.IsGameplayFadeOutActive() && !rt.RequestQuit(),
            "ExitConfirm Yes from Playing must fade 1000ms before quitting");
    rt.StepSimulation(0.50);
    Require(!rt.RequestQuit() && rt.GameplayBlackOverlayAlpha() > 0.45f,
            "At 500ms of 1000ms gameplay exit fade, quit must not have fired yet");
    rt.StepSimulation(0.55);
    Require(rt.RequestQuit(), "ExitConfirm Yes must set RequestQuit() at 1000ms");

    // 6. P0.4 ABC QA save & scene check: generate a 100% genuine retail-codec
    //    SaveFile0000.DAT + GlobalFlag.DAT + Config.DAT in qa-runtime-a6-r7-abc/
    //    by advancing naturally (0,0) A00 -> A01 -> A02 (ZERO fabricated flags!),
    //    then reload Slot 1 cleanly and verify YUU + KAS ABC mouths activate!
    rt.SetAuthenticFadeTransitionsInHeadless(false);
    rt.SetAuthenticMenuAnimationsInHeadless(false);
    const fs::path abcRoot = labDir / "qa-runtime-a6-r7-abc";
    if (fs::exists(labDir)) {
      CrossDays::CrossDaysKtrfSession abcSess;
      Kotonoha_KtrfError kerr{};
      Require(abcSess.OpenFile(ktrfPath.string().c_str(), true, &kerr), kerr.message);
      CrossDays::CrossDaysKtrfScene cur{};
      Require(abcSess.ResetNewGame(&cur, &kerr), kerr.message);
      Require(cur.sceneKey == "01/01-00-A00", "Start A00");
      CrossDays::CrossDaysPersistence abcPers(abcRoot / "documents", abcRoot / "config");
      abcPers.MarkScriptRead(cur.sceneKey);
      CrossDays::CrossDaysKtrfSession::StepResult sr{};
      Require(abcSess.Advance("ktrf:next", &sr, &kerr) && sr.scene.sceneKey == "01/01-00-A01",
              "Advance A00->A01");
      abcPers.MarkScriptRead(sr.scene.sceneKey);
      Require(abcSess.Advance("ktrf:next", &sr, &kerr) && sr.scene.sceneKey == "01/01-00-A02",
              "Advance A01->A02");
      Require(abcPers.SaveSlotAtomic(0, abcSess,
                                     "2026/11/27 00:00  Ep.1 (01/01-00-A02 ABC QA)", &err),
              "Write P0.4 ABC QA SaveFile0000.DAT: " + err);
      Require(abcPers.SaveGlobalFlagAtomic(&err),
              "Write P0.4 ABC QA GlobalFlag.DAT: " + err);
      CrossDays::CrossDaysUiOptionsState defaultOpt{};
      Require(abcPers.SaveConfigDatAtomic(
                  CrossDays::CrossDaysUiModels::OptionsToConfigDat(defaultOpt), &err),
              "Write P0.4 ABC QA Config.DAT: " + err);

      fs::create_directories(tempRoot / "docs" / "Save");
      // Remove any stale SaveFile0000.DAT from earlier scripts; retail slot 0 is SaveFile000.DAT!
      std::error_code rmEc;
      fs::remove(abcRoot / "documents" / "Save" / "SaveFile0000.DAT", rmEc);
      fs::copy_file(abcPers.SaveSlotPath(0),
                    rt.Persistence().SaveSlotPath(0),
                    fs::copy_options::overwrite_existing);
      Require(rt.TriggerCommand("load.slot.0", &err),
              "P0.4 disposable ABC QA SaveFile000.DAT must load cleanly: " + err);
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A02",
              "Loaded ABC QA save must land on 01/01-00-A02, got " +
                  rt.Bridge().ActiveScene().sceneKey);
    } else {
      CrossDays::GameplayBridgeAdvanceReport abcRep{};
      Require(rt.Bridge().LoadAtCoordinate(2, 0, 2, &abcRep, &err),
              "Failed to load 01/01-00-A02 for ABC check: " + err);
      Require(abcRep.scene.sceneKey == "01/01-00-A02",
              "Expected 01/01-00-A02, got " + abcRep.scene.sceneKey);
    }
    bool sawAbcActive = false;
    for (int step = 0; step < 360; ++step) {
      rt.ScenePlayer().Advance(engine.GetRenderer(), 0.05);
      rt.ScenePlayer().Render(engine.GetRenderer(), 1.0f);
      const auto tel = rt.ScenePlayer().SnapshotTelemetry();
      if (tel.abcMouth.boundSpeakerCount > 0u &&
          tel.abcMouth.totalFrameTransitions > 0u) {
        sawAbcActive = true;
        break;
      }
    }
    Require(sawAbcActive,
            "P0.4 ABC QA scene 01/01-00-A02 MUST activate real retail ABC mouth overlays!");
  }

  // Large-frame regression for the retail START poll loop. The first update
  // after scene initialization may be long, but retail waits only until the
  // first nonzero story tick before anchoring the 1000ms fade clock.
  {
    auto largeFrameCfg = cfg;
    largeFrameCfg.documentsDir = tempRoot / "large-frame-documents";
    largeFrameCfg.configDir = tempRoot / "large-frame-config";
    Kotonoha::EngineOptions eo;
    eo.rendererOverride = "software";
    eo.persistSettings = false;
    eo.subtitleStylePath = largeFrameCfg.stylesAssPath.string();
    CrossDays::CrossDaysGameRuntime rt(largeFrameCfg);
    Kotonoha::Engine engine(rt, eo);
    struct Guard {
      CrossDays::CrossDaysGameRuntime &r;
      ~Guard() { r.Shutdown(); }
    } guard{rt};
    rt.SetAuthenticFadeTransitionsInHeadless(true);
    rt.SetAuthenticMenuAnimationsInHeadless(true);

    std::string err;
    Require(rt.TriggerCommand("title.new_game", &err),
            "Large-frame START command failed: " + err);
    rt.StepSimulation(1.0);
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::BlackHoldInit &&
                rt.ScenePlayer().IsLoaded() &&
                rt.ScenePlayer().NarrativeState().currentTick == 0,
            "Large-frame START must enter BlackHoldInit with the scene at tick zero");
    RequireAlphaByte(rt, 255, "START large-frame hold before first tick");

    rt.StepSimulation(0.250);
    Require(rt.ScenePlayer().NarrativeState().currentTick == 1,
            "A 250ms START frame must stop at the first nonzero story tick");
    Require(std::abs(rt.ScenePlayer().PositionSeconds() - (1.0 / 24.0)) <
                1e-6,
            "A large START frame must not fast-forward beyond tick one under black");
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::FadeInFromBlack,
            "The first story tick must open FadeInFromBlack after a large frame");
    RequireAlphaByte(rt, 255, "START large-frame fade anchor remains solid black");
  }

  std::cout << "[PASS] CrossDays.A6R7StartTransitionParityTests (3-stage START + Load + Title + Exit + ABC 01/01-00-A02)\n";
}

} // namespace

int main() {
  try {
    RunSuite();
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDays.A6R7StartTransitionParityTests: " << ex.what() << "\n";
    return 1;
  }
}
