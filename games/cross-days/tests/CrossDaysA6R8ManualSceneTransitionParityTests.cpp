#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>

#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

// A6-R8-P0.1 Independent Validation Suite:
//  1. Natural [Next] scene-to-scene progression: STRICTLY 0ms black fade,
//     ZERO unintended black frames, continuous visual handoff.
//  2. Manual Skip (>>| / Ctrl+K): exact CrossDays.exe FUN_00414140(2) +
//     FUN_00417a80 + FUN_00414b20:342-355 3-stage black transition:
//       - 1000ms linear fade-out to black (alpha 0->1, HUD hidden, input locked)
//       - 100ms solid black hold (Sleep(100), pure black pixel (0,0,0), scene swap)
//       - 1000ms linear fade-in from black (alpha 1->0 while live scene plays!)
//  3. Manual Skip to [SkipFRAME] / choice on 01/01-00-A03.
//  4. Manual Back (|<< / Ctrl+R) 2-stage retail CD-track behavior
//     (SystemMenu.dll 0x1000ca50 + CrossDays.exe FUN_00417a80):
//       - Mid-scene 1st Back -> 1000ms/100ms/1000ms black fade restarting current
//         scene at tick 0 and arming 72-tick (3.0s) double-press window.
//       - 2nd Back within <= 3.0s -> 1000ms/100ms/1000ms black fade stepping to
//         previous Current Scene (_GetBackScriptFile@8) & clearing arm flag.
//       - Advancing past 3.0s (72 ticks) clears arm flag automatically.
//  5. Manual SuperSkip (Ctrl+F, FUN_00417a80 case 6..7):
//       - 1000ms fade-out -> stays SOLID BLACK across chained read scenes
//         (ZERO intermediate flashes) -> 100ms hold -> 1000ms live fade-in!
//  6. Sequential BMP captures in a6-r8-captures/.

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
                   (std::string("cross-days-a6r8-nav-") + tag + "-" +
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
  const fs::path capDir = labDir / "a6-r8-captures";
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

    std::string err;
    // Start New Game into 01/01-00-A00 synchronously first, then enable
    // authentic fade transitions for all P0.1 tests.
    Require(rt.TriggerCommand("title.new_game", &err), err);
    Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A00",
            "Must begin on 01/01-00-A00");
    rt.SetAuthenticFadeTransitionsInHeadless(true);
    rt.SetAuthenticMenuAnimationsInHeadless(true);

    // 1. Natural [Next] progression: ZERO black fade, ZERO unintended black frames!
    rt.ScenePlayer().ClearTransitionFrameHistory();
    const double durA00 = rt.ScenePlayer().DurationSeconds();
    rt.ScenePlayer().Seek(engine.GetRenderer(), std::max(0.0, durA00 - 0.10));
    rt.StepSimulation(0.25);
    Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A01",
            "Natural [Next] must advance A00 -> A01, got " +
                rt.Bridge().ActiveScene().sceneKey);
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::None,
            "Natural [Next] MUST NOT trigger any black fade!");
    Require(rt.GameplayBlackOverlayAlpha() <= 0.001f,
            "Natural [Next] overlay alpha MUST remain 0.0!");
    rt.render(engine.GetRenderer(), 1.0f);
    Require(rt.ScenePlayer().UnintendedBlackFrameCount() == 0u,
            "Natural [Next] MUST maintain 0 unintended black frames!");

    // 2. Manual Skip (>>| / Ctrl+K): 1000ms fade-out -> 100ms black hold -> 1000ms live fade-in!
    rt.StepSimulation(0.50);
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "nav-skip-01-before-a01.bmp");

    const std::string beforeSkipKey = rt.Bridge().ActiveScene().sceneKey;
    Require(rt.TriggerCommand("bar.skip", &err), err);
    Require(rt.IsManualSceneTransitionActive() &&
                rt.ActiveGameplayTransitionKind() ==
                    CrossDays::PendingGameplayEntryKind::ManualSkip,
            "bar.skip must enter ManualSkip transition");
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::FadeOutToBlack,
            "ManualSkip Stage 1 must be FadeOutToBlack");
    Require(!rt.TriggerCommand("bar.options", &err),
            "Inputs must be locked during ManualSkip fade-out");

    const double frozenPos = rt.ScenePlayer().PositionSeconds();
    rt.StepSimulation(0.001);
    RequireAlphaByte(rt, 0, "ManualSkip OUT 1ms");
    rt.StepSimulation(0.249);
    RequireAlphaByte(rt, 63, "ManualSkip OUT 250ms");
    rt.StepSimulation(0.250); // 500ms of 1000ms fade-out
    RequireAlphaByte(rt, 127, "ManualSkip OUT 500ms");
    Require(std::abs(rt.GameplayBlackOverlayAlpha() - 0.50f) < 0.02f,
            "ManualSkip Stage 1 alpha at 500ms must be ~0.50");
    Require(std::abs(rt.ScenePlayer().PositionSeconds() - frozenPos) < 1e-4,
            "Outgoing scene must remain paused during Stage 1 fade-out");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "nav-skip-02-fadeout-500ms.bmp");

    rt.StepSimulation(0.499);
    RequireAlphaByte(rt, 254, "ManualSkip OUT 999ms");
    Require(!rt.TriggerCommand("bar.options", &err),
            "ManualSkip inputs must remain locked at 999ms");
    rt.StepSimulation(0.001); // exactly 1000ms -> Stage 2 BlackHoldInit (100ms)!
    RequireAlphaByte(rt, 255, "ManualSkip OUT 1000ms");
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::BlackHoldInit,
            "ManualSkip Stage 2 must be BlackHoldInit at 1000ms");
    Require(std::abs(rt.GameplayBlackOverlayAlpha() - 1.0f) < 1e-4f,
            "ManualSkip Stage 2 must hold solid black (alpha = 1.0)");
    Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A02",
            "ManualSkip must switch A01 -> A02 while SOLID BLACK, got " +
                rt.Bridge().ActiveScene().sceneKey + " (was " + beforeSkipKey +
                ")");
    rt.render(engine.GetRenderer(), 1.0f);
    SDL_RenderPresent(&engine.GetRenderer());
    Require(SampleCenterPixelIsBlack(engine.GetRenderer()),
            "Rendered center pixel during ManualSkip BlackHoldInit MUST be pure black!");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "nav-skip-03-blackhold-1000ms.bmp");

    // Still holding at 50ms of 100ms Sleep(100)!
    rt.StepSimulation(0.05);
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::BlackHoldInit,
            "ManualSkip BlackHoldInit must last 100ms (Sleep(100) at FUN_00417a80:140)");
    RequireAlphaByte(rt, 255, "ManualSkip hold 50ms");
    Require(!rt.TriggerCommand("bar.options", &err),
            "ManualSkip input remains locked during the black hold");

    // Exit 100ms hold -> Stage 3 FadeInFromBlack (1000ms live!)
    rt.StepSimulation(0.06);
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::FadeInFromBlack,
            "ManualSkip Stage 3 must be FadeInFromBlack");
    const double posStartA02 = rt.ScenePlayer().PositionSeconds();
    RequireAlphaByte(rt, 255, "ManualSkip IN 0ms");
    rt.StepSimulation(0.001);
    RequireAlphaByte(rt, 255, "ManualSkip IN 1ms");
    rt.StepSimulation(0.249);
    RequireAlphaByte(rt, 192, "ManualSkip IN 250ms");
    rt.StepSimulation(0.250);
    RequireAlphaByte(rt, 128, "ManualSkip IN 500ms");
    Require(std::abs(rt.GameplayBlackOverlayAlpha() - 0.50f) < 0.03f,
            "ManualSkip Stage 3 alpha at 500ms must be ~0.50");
    Require(rt.ScenePlayer().PositionSeconds() > posStartA02 + 0.40,
            "Destination scene MUST play live during Stage 3 1000ms fade-in!");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "nav-skip-04-fadein-1600ms.bmp");

    rt.StepSimulation(0.499);
    RequireAlphaByte(rt, 1, "ManualSkip IN 999ms");
    rt.StepSimulation(0.001);
    RequireAlphaByte(rt, 0, "ManualSkip IN 1000ms");
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::None,
            "ManualSkip Stage 3 must complete cleanly at 1000ms");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "nav-skip-05-complete-a02.bmp");

    // 3. Manual Back (|<< / Ctrl+R) 2-stage retail CD-track behavior (0x1000ca50)!
    //    Currently on A02 with PositionSeconds > 1.0s and !IsBackDoublePressArmed().
    Require(!rt.IsBackDoublePressArmed(), "Back arm must start false on A02");
    Require(rt.TriggerCommand("bar.back", &err), err);
    Require(rt.ActiveGameplayTransitionKind() ==
                CrossDays::PendingGameplayEntryKind::ManualBackRewind,
            "Mid-scene 1st Back must trigger ManualBackRewind (mode=1)");
    rt.StepSimulation(1.02); // Enter BlackHoldInit
    Require(rt.IsGameplayBlackHoldActive() &&
                rt.Bridge().ActiveScene().sceneKey == "01/01-00-A02" &&
                rt.ScenePlayer().PositionSeconds() < 0.05 &&
                rt.IsBackDoublePressArmed(),
            "1st Back must rewind A02 to tick 0 under black & arm 3s Back window!");
    rt.StepSimulation(0.11); // Enter FadeInFromBlack
    rt.StepSimulation(1.05); // Finish fade-in (now at ~1.05s <= 3.0s -> still armed!)
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::None &&
                rt.IsBackDoublePressArmed(),
            "Back arm must remain active within <= 72 ticks (3.0s)!");

    // 2nd Back within <= 3.0s -> ManualBackPrevious (A02 -> A01 under black!)
    Require(rt.TriggerCommand("bar.back", &err), err);
    Require(rt.ActiveGameplayTransitionKind() ==
                CrossDays::PendingGameplayEntryKind::ManualBackPrevious,
            "2nd Back within 3.0s must trigger ManualBackPrevious");
    rt.StepSimulation(0.50);
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "nav-back-01-fadeout-500ms.bmp");
    rt.StepSimulation(0.52); // BlackHoldInit
    Require(rt.IsGameplayBlackHoldActive() &&
                rt.Bridge().ActiveScene().sceneKey == "01/01-00-A01" &&
                !rt.IsBackDoublePressArmed(),
            "2nd Back must step back A02 -> A01 under solid black and disarm!");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "nav-back-02-blackhold-a01.bmp");
    rt.StepSimulation(0.11);
    rt.StepSimulation(1.05);
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::None,
            "ManualBackPrevious fade-in complete");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "nav-back-03-complete-a01.bmp");

    // Verify 72-tick (3.0s) auto-disarm on A01:
    Require(rt.TriggerCommand("bar.back", &err), err); // 1st Back arms window
    rt.StepSimulation(1.02);
    rt.StepSimulation(0.11);
    rt.StepSimulation(1.05);
    Require(rt.IsBackDoublePressArmed(), "Armed after 1st Back rewind");
    rt.StepSimulation(2.20); // Total > 3.2s > 3.0s (72 ticks)
    Require(!rt.IsBackDoublePressArmed(),
            "MenuBar+0x8c Back arm MUST auto-clear past 72 ticks (3.0s)!");

    // Integer-tick boundary: at 3.000 and 3.020 the tick is still 72,
    // but at 3.042 it is 73. Verify the actual second Back destination.
    for (double target : {3.000, 3.020, 3.042}) {
      const bool expired = target > 3.04;
      // Every iteration begins on A01. Enter A02 via a real natural Next,
      // not LoadAtCoordinate (which would retain a stale A00 predecessor
      // snapshot while jumping directly to A02). This exercises the actual
      // live-history path with the correct retail A02 -> A01 predecessor.
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A01",
              "Back boundary fixture must begin on A01");
      if (!expired) {
        rt.ScenePlayer().Seek(engine.GetRenderer(),
            std::max(0.0, rt.ScenePlayer().DurationSeconds() - 0.10));
        rt.StepSimulation(0.25);
        Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A02" &&
                    rt.ActiveGameplayTransitionPhase() ==
                        CrossDays::GameplayTransitionPhase::None,
                "Back boundary fixture must naturally advance A01 to A02");
        const auto *previous = rt.Session().BackRules().Peek();
        Require(previous && previous->sceneKey == "01/01-00-A01",
                "Natural A01 -> A02 must retain the actual A01 predecessor");
      }
      Require(!rt.IsBackDoublePressArmed(), "Back boundary fixture begins disarmed");
      Require(rt.TriggerCommand("bar.back", &err), err);
      Require(rt.ActiveGameplayTransitionKind() ==
                  CrossDays::PendingGameplayEntryKind::ManualBackRewind,
              "First Back must rewind and arm");
      rt.StepSimulation(1.0);
      rt.StepSimulation(0.1);
      rt.StepSimulation(1.0);
      Require(rt.IsBackDoublePressArmed(), "First Back must arm the window");
      rt.StepSimulation(target - rt.ScenePlayer().PositionSeconds());
      Require(std::abs(rt.ScenePlayer().PositionSeconds() - target) < 1e-7,
              "Exact Back boundary position");
      Require(rt.ScenePlayer().NarrativeState().currentTick == (expired ? 73 : 72),
              "Back boundary uses integer 24-Hz story tick");
      Require(rt.IsBackDoublePressArmed() == !expired,
              "Back arm must clear only at tick 73");
      const auto *predecessor = rt.Session().BackRules().Peek();
      std::cout << "[BACK boundary] t=" << target
                << " tick=" << rt.ScenePlayer().NarrativeState().currentTick
                << " armed=" << rt.IsBackDoublePressArmed()
                << " source=" << rt.Bridge().ActiveScene().sceneKey
                << " historyDepth=" << rt.Session().BackRules().Depth()
                << " predecessor=" << (predecessor ? predecessor->sceneKey : "<none>")
                << std::endl;
      Require(rt.TriggerCommand("bar.back", &err), err);
      Require(rt.ActiveGameplayTransitionKind() ==
                  (expired ? CrossDays::PendingGameplayEntryKind::ManualBackRewind
                           : CrossDays::PendingGameplayEntryKind::ManualBackPrevious),
              "Second Back must dispatch according to integer tick boundary");
      rt.StepSimulation(1.0);
      std::cout << "[BACK result] destination=" << rt.Bridge().ActiveScene().sceneKey
                << " hold=" << rt.IsGameplayBlackHoldActive()
                << " tick=" << rt.ScenePlayer().NarrativeState().currentTick
                << " armed=" << rt.IsBackDoublePressArmed() << std::endl;
      Require(rt.IsGameplayBlackHoldActive() &&
                  rt.Bridge().ActiveScene().sceneKey == "01/01-00-A01",
              "Second Back must actually navigate to A01 at " +
                  std::to_string(target) + "s; got " +
                  rt.Bridge().ActiveScene().sceneKey);
      Require(rt.IsBackDoublePressArmed() == expired,
              "Rewind rearms; previous clears Back arm");
      rt.StepSimulation(0.1);
      rt.StepSimulation(1.0);
      if (expired)
        rt.StepSimulation(2.05); // Leave fixture disarmed on A01 for SuperSkip.
      Require(!rt.IsBackDoublePressArmed(), "Boundary fixture exits disarmed");
    }

    // 4. Manual SuperSkip (Ctrl+F, FUN_00417a80 case 6..7):
    //    Mark A01 & A02 as already read so SuperSkip chains A01 -> A02 -> B00
    //    while staying SOLID BLACK (ZERO intermediate flashes!), stopping on
    //    01/01-00-B00 (first unread scene)!
    rt.Persistence().MarkScriptRead("01/01-00-A01");
    rt.Persistence().MarkScriptRead("01/01-00-A02");
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);

    Require(rt.TriggerCommand("bar.superskip", &err), err);
    Require(rt.ActiveGameplayTransitionKind() ==
                CrossDays::PendingGameplayEntryKind::ManualSuperSkip,
            "Ctrl+F / bar.superskip must enter ManualSuperSkip");
    rt.StepSimulation(1.02); // Solid black commit!
    Require(rt.IsGameplayBlackHoldActive() &&
                std::abs(rt.GameplayBlackOverlayAlpha() - 1.0f) < 1e-4f,
            "SuperSkip must stay SOLID BLACK across chained read scenes!");
    Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-B00",
            "SuperSkip must chain A01 -> A02 -> B00 in one solid black hold, got " +
                rt.Bridge().ActiveScene().sceneKey);
    rt.render(engine.GetRenderer(), 1.0f);
    SDL_RenderPresent(&engine.GetRenderer());
    Require(SampleCenterPixelIsBlack(engine.GetRenderer()),
            "SuperSkip BlackHoldInit pixel MUST be pure black!");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "nav-superskip-01-blackhold-b00.bmp");
    rt.StepSimulation(0.11);
    rt.StepSimulation(1.05);
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::None,
            "SuperSkip fade-in into B00 complete");
    if (fs::exists(capDir))
      (void)rt.SaveScreenshotBmp(capDir / "nav-superskip-02-complete-b00.bmp");

    // 5. Manual Skip to [SkipFRAME] / SetSELECT inside 01/01-00-A03:
    CrossDays::CrossDaysKtrfScene a03{};
    Kotonoha_KtrfError kerr{};
    Require(rt.Session().ResolveSceneKey("01/01-00-A03", &a03, &kerr),
            kerr.message);
    CrossDays::GameplayBridgeAdvanceReport a03Rep{};
    Require(rt.Bridge().LoadAtCoordinate(a03.nodeIndex, 0, 3, &a03Rep, &err),
            err);
    const auto beforeSkipTelemetry = rt.ScenePlayer().SnapshotTelemetry();
    const auto beforeSkipTick =
        rt.ScenePlayer().NarrativeState().currentTick;
    Require(rt.TriggerCommand("bar.skip", &err), err);
    rt.StepSimulation(1.02);
    const auto afterSkipTelemetry = rt.ScenePlayer().SnapshotTelemetry();
    const auto countPrintText = [](const auto &counts) -> std::size_t {
      const auto it = counts.find("PrintText");
      return it == counts.end() ? 0u : it->second;
    };
    const auto expectedCrossedPrintText = static_cast<std::size_t>(
        std::count_if(rt.ScenePlayer().Script().events.begin(),
                      rt.ScenePlayer().Script().events.end(),
                      [&](const auto &event) {
                        return event.kind == CrossDays::OrsCommandKind::PrintText &&
                               event.hasStartTick &&
                               event.startTick > beforeSkipTick &&
                               event.startTick <=
                                   rt.ScenePlayer().NarrativeState().currentTick;
                      }));
    const auto actualCrossedPrintText =
        countPrintText(afterSkipTelemetry.executedCommandCounts) -
        countPrintText(beforeSkipTelemetry.executedCommandCounts);
    Require(expectedCrossedPrintText > 0u &&
                actualCrossedPrintText == expectedCrossedPrintText,
            "Manual Skip must dispatch every crossed PrintText exactly once "
            "through the retail due-event path (expected=" +
                std::to_string(expectedCrossedPrintText) + ", actual=" +
                std::to_string(actualCrossedPrintText) + ", tick=" +
                std::to_string(rt.ScenePlayer().NarrativeState().currentTick) +
                ")");
    Require(rt.IsGameplayBlackHoldActive() &&
                rt.Bridge().ActiveScene().sceneKey == "01/01-00-A03" &&
                rt.ScenePlayer().PositionSeconds() > 20.0,
            "ManualSkip on A03 must seek under solid black to [SkipFRAME]/SetSELECT!");
    rt.StepSimulation(0.11);
    rt.StepSimulation(1.05);
    Require(rt.ActiveGameplayTransitionPhase() ==
                CrossDays::GameplayTransitionPhase::None,
            "SkipFRAME fade-in complete on A03");

    // Isolated synthetic contracts for the distinct SuperSkip case-6 arms.
    // Future SkipFRAME: reposition only; crossed ORS events wait for the next
    // ordinary frame dispatch. Fallback: AUTO decision is valid before [Next].
    CrossDays::OrsScript futureSuperSkip{};
    CrossDays::OrsEvent crossedPrint{};
    crossedPrint.ordinal = 0u;
    crossedPrint.kind = CrossDays::OrsCommandKind::PrintText;
    crossedPrint.hasStartTick = true;
    crossedPrint.startTick = 24u;
    crossedPrint.text = "crossed by SuperSkip";
    futureSuperSkip.events.push_back(crossedPrint);
    CrossDays::OrsEvent skipFrame{};
    skipFrame.ordinal = 1u;
    skipFrame.kind = CrossDays::OrsCommandKind::SkipFRAME;
    skipFrame.hasStartTick = true;
    skipFrame.startTick = 96u;
    futureSuperSkip.events.push_back(skipFrame);
    CrossDays::OrsEvent tailPrint{};
    tailPrint.ordinal = 2u;
    tailPrint.kind = CrossDays::OrsCommandKind::PrintText;
    tailPrint.hasStartTick = true;
    tailPrint.startTick = 120u;
    tailPrint.text = "scene tail";
    futureSuperSkip.events.push_back(tailPrint);
    Require(rt.ScenePlayer().LoadParsedScript("synthetic/superskip-future",
                                              std::move(futureSuperSkip), &err,
                                              false), err);
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
    Require(rt.ScenePlayer().RequestSuperSkip(engine.GetRenderer()) ==
                CrossDays::CrossDaysScenePlayer::SuperSkipResult::FutureSkipFrame,
            "SuperSkip future arm must select SkipFRAME-24");
    Require(rt.ScenePlayer().NarrativeState().currentTick == 72u &&
                rt.ScenePlayer().SnapshotTelemetry().executedCommandCounts["PrintText"] == 0u,
            "Future SuperSkip must reposition to tick 72 without immediate ORS dispatch");
    (void)rt.ScenePlayer().Advance(engine.GetRenderer(), 0.0, true);
    Require(rt.ScenePlayer().SnapshotTelemetry().executedCommandCounts["PrintText"] == 1u,
            "Future SuperSkip crossed PrintText must execute on the next ordinary frame");

    // Retail FUN_00417a80 case 3/action 2 has an additional Back-window gate:
    // when MenuBar+0x8c (host+0x3c8) is armed, Skip goes to endTick instead of
    // SkipFRAME-24. This is distinct from SuperSkip case 6, which has no such
    // Back-arm predicate in its future-SkipFRAME branch.
    CrossDays::OrsScript skipWithBackArm{};
    CrossDays::OrsEvent armedSkipFrame{};
    armedSkipFrame.ordinal = 0u;
    armedSkipFrame.kind = CrossDays::OrsCommandKind::SkipFRAME;
    armedSkipFrame.hasStartTick = true;
    armedSkipFrame.startTick = 96u;
    skipWithBackArm.events.push_back(armedSkipFrame);
    CrossDays::OrsEvent skipTail{};
    skipTail.ordinal = 1u;
    skipTail.kind = CrossDays::OrsCommandKind::PrintText;
    skipTail.hasStartTick = true;
    skipTail.hasEndTick = true;
    skipTail.startTick = 180u;
    skipTail.endTick = 200u;
    skipTail.text = "skip endTick tail";
    skipWithBackArm.events.push_back(skipTail);
    Require(rt.ScenePlayer().LoadParsedScript("synthetic/skip-back-arm",
                                              std::move(skipWithBackArm), &err,
                                              false), err);
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
    Require(rt.ScenePlayer().RequestSkip(engine.GetRenderer()),
            "Normal Skip without Back arm must succeed");
    Require(rt.ScenePlayer().NarrativeState().currentTick == 72u,
            "Normal Skip must target SkipFRAME-24 when Back arm is clear");
    Require(rt.ScenePlayer().LoadParsedScript("synthetic/skip-back-arm",
        [&]() {
          CrossDays::OrsScript script;
          script.events.push_back(armedSkipFrame);
          script.events.push_back(skipTail);
          return script;
        }(), &err, false), err);
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
    Require(rt.ScenePlayer().RequestSkip(engine.GetRenderer(), true),
            "Normal Skip with Back arm must succeed");
    Require(rt.ScenePlayer().NarrativeState().currentTick == 200u,
            "Armed Back window must force normal Skip to authored endTick");

    CrossDays::OrsScript fallbackSuperSkip{};
    CrossDays::OrsEvent choice{};
    choice.ordinal = 0u;
    choice.kind = CrossDays::OrsCommandKind::SetSELECT;
    choice.hasStartTick = true;
    choice.hasEndTick = true;
    choice.startTick = 24u;
    choice.endTick = 48u;
    choice.choices = {"left", "right"};
    fallbackSuperSkip.events.push_back(choice);
    CrossDays::OrsEvent next{};
    next.ordinal = 1u;
    next.kind = CrossDays::OrsCommandKind::Next;
    next.hasStartTick = true;
    next.startTick = 72u;
    fallbackSuperSkip.events.push_back(next);
    tailPrint.ordinal = 2u;
    tailPrint.startTick = 96u;
    fallbackSuperSkip.events.push_back(tailPrint);
    Require(rt.ScenePlayer().LoadParsedScript("synthetic/superskip-fallback",
                                              std::move(fallbackSuperSkip), &err,
                                              false), err);
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
    Require(rt.ScenePlayer().NextSuperSkipChoiceOptionCount() == 2,
            "SuperSkip fallback must count the next authored SetSELECT options");
    Require(rt.ScenePlayer().RequestSuperSkip(engine.GetRenderer(), 1) ==
                CrossDays::CrossDaysScenePlayer::SuperSkipResult::SceneEnd,
            "SuperSkip fallback must synchronously dispatch to scene end");
    Require(rt.ScenePlayer().IsFinished() &&
                rt.ScenePlayer().HasRecordedChoiceDecision() &&
                rt.ScenePlayer().RecordedChoiceDecision() == 1 &&
                rt.ScenePlayer().Transition().kind ==
                    CrossDays::SceneTransitionKind::NextScene,
            "AUTO choice must set decision-valid before fallback [Next] dispatch");

    // Exercise the actual runtime SuperSkip -> AUTO RNG -> ScenePlayer path,
    // not only RequestSuperSkip with a hand-supplied decision. Retail
    // 0x417a80 case 6 calls 0x419ea0 only on the endTick fallback; that helper
    // computes rand() % (optionCount + 1) - 1, including optionCount == 0.
    rt.SetAuthenticFadeTransitionsInHeadless(false);
    if (!rt.IsAutoMode())
      Require(rt.TriggerCommand("bar.auto", &err), err);

    CrossDays::OrsScript noChoiceFallback{};
    CrossDays::OrsEvent noChoiceTail = tailPrint;
    noChoiceTail.ordinal = 0u;
    noChoiceTail.startTick = 96u;
    noChoiceFallback.events.push_back(noChoiceTail);
    Require(rt.ScenePlayer().LoadParsedScript("synthetic/superskip-auto-no-choice",
                                              std::move(noChoiceFallback), &err,
                                              false), err);
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
    Require(rt.ScenePlayer().NextSuperSkipChoiceOptionCount() == 0,
            "No-choice SuperSkip fixture must report zero pending options");
    rt.SetDeterministicAutoChoiceSeed(1u); // MSVCR71 first draw = 41 (odd).
    Require(rt.TriggerCommand("bar.superskip", &err),
            "Runtime AutoMode SuperSkip without a choice must succeed: " + err);
    Require(rt.ScenePlayer().HasRecordedChoiceDecision() &&
                rt.ScenePlayer().RecordedChoiceDecision() == -1,
            "Retail count=0 must produce the sole decision -1, never random choice 0");

    CrossDays::OrsScript twoChoiceFallback{};
    CrossDays::OrsEvent autoChoice{};
    autoChoice.ordinal = 0u;
    autoChoice.kind = CrossDays::OrsCommandKind::SetSELECT;
    autoChoice.hasStartTick = true;
    autoChoice.hasEndTick = true;
    autoChoice.startTick = 24u;
    autoChoice.endTick = 48u;
    autoChoice.choices = {"left", "right"};
    twoChoiceFallback.events.push_back(autoChoice);
    noChoiceTail.ordinal = 1u;
    twoChoiceFallback.events.push_back(noChoiceTail);
    Require(rt.ScenePlayer().LoadParsedScript("synthetic/superskip-auto-two-choice",
                                              std::move(twoChoiceFallback), &err,
                                              false), err);
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
    Require(rt.ScenePlayer().NextSuperSkipChoiceOptionCount() == 2,
            "Two-choice SuperSkip fixture must report both pending options");
    rt.SetDeterministicAutoChoiceSeed(1u);
    Require(rt.TriggerCommand("bar.superskip", &err),
            "Runtime AutoMode SuperSkip with two choices must succeed: " + err);
    Require(rt.ScenePlayer().HasRecordedChoiceDecision() &&
                rt.ScenePlayer().RecordedChoiceDecision() == 1,
            "Two-choice fallback must commit the MSVCR71 first draw (41 % 3 - 1 = 1)");

    CrossDays::OrsScript autoFutureSkipFrame{};
    CrossDays::OrsEvent futureMarker{};
    futureMarker.ordinal = 0u;
    futureMarker.kind = CrossDays::OrsCommandKind::SkipFRAME;
    futureMarker.hasStartTick = true;
    futureMarker.startTick = 96u;
    autoFutureSkipFrame.events.push_back(futureMarker);
    CrossDays::OrsEvent futureTail = tailPrint;
    futureTail.ordinal = 1u;
    futureTail.startTick = 120u;
    autoFutureSkipFrame.events.push_back(futureTail);
    Require(rt.ScenePlayer().LoadParsedScript("synthetic/superskip-auto-future-frame",
                                              std::move(autoFutureSkipFrame), &err,
                                              false), err);
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
    rt.SetDeterministicAutoChoiceSeed(1u);
    Require(rt.TriggerCommand("bar.superskip", &err),
            "Runtime AutoMode SuperSkip future SkipFRAME must succeed: " + err);
    Require(rt.ScenePlayer().NarrativeState().currentTick == 72u &&
                !rt.ScenePlayer().HasRecordedChoiceDecision() &&
                rt.ScenePlayer().SnapshotTelemetry().executedCommandCounts["PrintText"] == 0u,
            "Future SkipFRAME arm must return before AUTO RNG/choice commit and ORS dispatch");

    // Retail FUN_00411f80 calls control dispatcher 0x419830/0x421520 before
    // media dispatcher 0x419850/0x4209c0. A single delayed frame that crosses
    // both a later [Next] and an earlier [PrintText] must therefore expose the
    // committed Next transition to the PrintText callback.
    CrossDays::OrsScript mixedDispatch{};
    CrossDays::OrsEvent earlierMedia{};
    earlierMedia.ordinal = 0u;
    earlierMedia.kind = CrossDays::OrsCommandKind::PrintText;
    earlierMedia.hasStartTick = true;
    earlierMedia.startTick = 24u;
    earlierMedia.speaker = "Sekai";
    earlierMedia.text = "media before control in authored time";
    mixedDispatch.events.push_back(earlierMedia);
    CrossDays::OrsEvent laterControl{};
    laterControl.ordinal = 1u;
    laterControl.kind = CrossDays::OrsCommandKind::Next;
    laterControl.hasStartTick = true;
    laterControl.startTick = 48u;
    mixedDispatch.events.push_back(laterControl);
    Require(rt.ScenePlayer().LoadParsedScript("synthetic/control-before-media",
                                              std::move(mixedDispatch), &err,
                                              false), err);
    auto &dispatchPlayer = rt.ScenePlayer();
    auto transitionAtMediaCallback = CrossDays::SceneTransitionKind::None;
    dispatchPlayer.SetPrintTextCallback(
        [&](const std::string &, std::size_t, const std::string &,
            const std::string &) {
          transitionAtMediaCallback = dispatchPlayer.Transition().kind;
        });
    (void)dispatchPlayer.Advance(engine.GetRenderer(), 2.0, false, false, false);
    Require(transitionAtMediaCallback ==
                CrossDays::SceneTransitionKind::NextScene,
            "Retail control pass must commit later [Next] before earlier media [PrintText] in a delayed frame");
  }

  std::error_code ec;
  fs::remove_all(tempRoot, ec);
  std::cout << "[PASS] CrossDays.A6R8ManualSceneTransitionParityTests "
               "(Natural [Next]=0ms + Skip/SkipFRAME/2-stage Back/SuperSkip "
               "1000ms->100ms->1000ms)\n";
}

} // namespace

int main() {
  try {
    RunSuite();
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDays.A6R8ManualSceneTransitionParityTests: "
              << ex.what() << "\n";
    return 1;
  }
}
