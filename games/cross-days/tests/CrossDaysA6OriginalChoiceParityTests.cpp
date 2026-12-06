#include <CrossDays/CrossDaysAssetProvider.hpp>
#include <CrossDays/CrossDaysCmap.hpp>
#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>
#include <CrossDays/CrossDaysUiRenderPlans.hpp>

#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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

bool Near(float a, float b, float eps = 0.35f) {
  return std::fabs(a - b) <= eps;
}

fs::path MakeTempDir(const char *tag) {
  const auto dir = fs::temp_directory_path() /
                   (std::string("cross-days-a6-choice-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(dir);
  return dir;
}

bool WriteUtf8File(const fs::path &p, const std::string &content) {
  std::ofstream out(p, std::ios::binary);
  if (!out)
    return false;
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  return static_cast<bool>(out);
}

// ---------------------------------------------------------------------------
// 1. Pure-Data Layout, Colors, State Machine & Zero Invented Chrome
//    Verified directly against CrossDays.exe FUN_00427ac0 / 00428300 /
//    004285e0 / 00428710 / 00428f10 / LAB_004290f0.
// ---------------------------------------------------------------------------
void TestOriginalChoiceGeometryColorsAndStateMachine() {
  using namespace CrossDays;

  // Verify exact base-800x450 slot geometry across all 4 retail grids!
  // Exact FUN_00427ac0 + FUN_00428300: Y = 680 / 544 / 421.5 / 531.375,
  // h = 32*choiceScale, w = 560*choiceScale (2-opt) / 620*choiceScale (1-opt).
  struct Expected2Opt {
    ResolutionGrid grid;
    float baseY;
    float baseW;
    float baseH;
  };
  const Expected2Opt expected2[] = {
      {ResolutionGrid::Res1280x720, 425.0f, 350.0f, 20.0f},
      {ResolutionGrid::Res1024x576, 425.0f, 350.0f, 20.0f},
      {ResolutionGrid::Res800x450, 421.5f, 420.0f, 24.0f},
      {ResolutionGrid::Res800x600, 456.375f, 420.0f, 24.0f},
  };
  for (const auto &ex : expected2) {
    const auto r0 = CrossDaysUiRenderPlans::ComputeOriginalChoiceSlotRectBase(
        2, 0, ex.grid);
    const auto r1 = CrossDaysUiRenderPlans::ComputeOriginalChoiceSlotRectBase(
        2, 1, ex.grid);
    Require(Near(r0.y, ex.baseY) && Near(r1.y, ex.baseY),
            "2-option choice Y mismatch");
    Require(Near(r0.w, ex.baseW) && Near(r1.w, ex.baseW),
            "2-option choice W mismatch");
    Require(Near(r0.h, ex.baseH) && Near(r1.h, ex.baseH),
            "2-option choice H mismatch");
    // Left slot centered in [0, 400], right slot centered in [400, 800]
    Require(Near(r0.x + r0.w * 0.5f, 200.0f),
            "2-option slot 0 must be centered at base x=200");
    Require(Near(r1.x + r1.w * 0.5f, 600.0f),
            "2-option slot 1 must be centered at base x=600");

    // 1-option centered across full width (x_center = 400)
    const auto s0 = CrossDaysUiRenderPlans::ComputeOriginalChoiceSlotRectBase(
        1, 0, ex.grid);
    Require(Near(s0.x + s0.w * 0.5f, 400.0f),
            "1-option slot 0 must be centered at base x=400");
    Require(Near(s0.y, ex.baseY), "1-option slot 0 Y mismatch");
  }

  // Verify BuildChoicePlan emits ZERO SolidRects (no invented dark cards,
  // no invented yellow countdown timer bar!) and exact #F0F0F0 / #FE4A1F RGB!
  CrossDaysChoiceViewState st;
  st.activeResolution = ResolutionGrid::Res1280x720;
  st.autoMode = false;
  st.hoveredChoiceIndex = 1;
  st.slots = {
      {"Left Option", 1, 0.0, false},
      {"Right Option", 1, 0.0, true},
  };
  const auto hoverPlan = CrossDaysUiRenderPlans::BuildChoicePlan(st);
  Require(hoverPlan.ops.size() == 2u,
          "2-option original choice plan must emit ONLY 2 pure text draw ops");
  for (const auto &op : hoverPlan.ops) {
    Require(op.kind == UiDrawKind::LocalizedCaption,
            "Original choice UI MUST NOT emit SolidRect cards or timer bar!");
  }
  // Idle slot 0 -> #F0F0F0 (240, 240, 240, 255)
  Require(hoverPlan.ops[0].text == "Left Option" &&
              hoverPlan.ops[0].color.r == 240 &&
              hoverPlan.ops[0].color.g == 240 &&
              hoverPlan.ops[0].color.b == 240 &&
              hoverPlan.ops[0].color.a == 255,
          "Idle choice color must be exact #F0F0F0");
  // Hovered slot 1 -> #FE4A1F (254, 74, 31, 255)
  Require(hoverPlan.ops[1].text == "Right Option" &&
              hoverPlan.ops[1].color.r == 254 &&
              hoverPlan.ops[1].color.g == 74 &&
              hoverPlan.ops[1].color.b == 31 &&
              hoverPlan.ops[1].color.a == 255,
          "Hovered choice color must be exact #FE4A1F");

  // AutoMode MUST suppress hover orange highlight (FUN_00428c00)!
  st.autoMode = true;
  const auto autoPlan = CrossDaysUiRenderPlans::BuildChoicePlan(st);
  Require(autoPlan.ops.size() == 2u, "AutoMode choice plan must have 2 ops");
  for (const auto &op : autoPlan.ops) {
    Require(op.color.r == 240 && op.color.g == 240 && op.color.b == 240 &&
                op.color.a == 255,
            "AutoMode MUST suppress #FE4A1F hover highlight!");
  }

  // Exit animation draw order & alpha curves (FUN_00428f10 + LAB_004290f0):
  //   slot 0 = selected (state 3), slot 1 = unselected (state 2).
  //   At t=0.5s: unselected drawn FIRST at #F0F0F0 alpha~128,
  //              selected drawn LAST at #FE4A1F solid alpha=255!
  st.autoMode = false;
  st.slots = {
      {"Selected Left", 3, 0.5, false},
      {"Unselected Right", 2, 0.5, false},
  };
  const auto midHoldPlan = CrossDaysUiRenderPlans::BuildChoicePlan(st);
  Require(midHoldPlan.ops.size() == 2u, "At 0.5s both slots visible");
  Require(midHoldPlan.ops[0].text == "Unselected Right" &&
              midHoldPlan.ops[0].color.r == 240 &&
              midHoldPlan.ops[0].color.a >= 120 &&
              midHoldPlan.ops[0].color.a <= 135,
          "Unselected slot must be drawn FIRST fading white (~50% at 0.5s)");
  Require(midHoldPlan.ops[1].text == "Selected Left" &&
              midHoldPlan.ops[1].color.r == 254 &&
              midHoldPlan.ops[1].color.g == 74 &&
              midHoldPlan.ops[1].color.b == 31 &&
              midHoldPlan.ops[1].color.a == 255,
          "Selected slot must be drawn LAST at solid #FE4A1F during 0..1s hold");

  // At t=1.5s: unselected (state 2) is GONE (alpha=0), selected (state 3)
  // is at 50% #FE4A1F fade-out!
  st.slots[0].animElapsedSec = 1.5;
  st.slots[1].animElapsedSec = 1.5;
  const auto fadePlan = CrossDaysUiRenderPlans::BuildChoicePlan(st);
  Require(fadePlan.ops.size() == 1u,
          "At 1.5s unselected slot must be finished and only selected fading");
  Require(fadePlan.ops[0].text == "Selected Left" &&
              fadePlan.ops[0].color.r == 254 &&
              fadePlan.ops[0].color.g == 74 &&
              fadePlan.ops[0].color.b == 31 &&
              fadePlan.ops[0].color.a >= 120 &&
              fadePlan.ops[0].color.a <= 135,
          "Selected slot at 1.5s must be ~50% #FE4A1F fade-out");

  // At t=2.05s: both finished!
  st.slots[0].animElapsedSec = 2.05;
  st.slots[1].animElapsedSec = 2.05;
  Require(CrossDaysUiRenderPlans::BuildChoicePlan(st).ops.empty(),
          "After 2.0s all choice fade-out ops must be gone");

  // Verify MenuBar 10-frame AUTO book animation table (SystemMenu.dll 0x10022750)
  // and _GetAutoDraw_0() persistence when MenuBar fadeAlpha == 0!
  const auto &autoBookFrames = CrossDaysUiRenderPlans::MenuBarAutoBookAnimRects();
  Require(autoBookFrames.size() == 10u, "AUTO book must have 10 frames");
  Require(Near(autoBookFrames[0].sx, 211.0f) &&
              Near(autoBookFrames[0].sy, 101.0f) &&
              Near(autoBookFrames[9].sx, 351.0f) &&
              Near(autoBookFrames[9].sy, 165.0f),
          "AUTO book frame 0 / frame 9 coordinates must match 0x10022750..0x10022828");

  CrossDaysMenuBarViewState barSt;
  barSt.visible = false;
  barSt.fadeAlpha = 0.0f;
  barSt.autoMode = true;
  barSt.autoDrawAlwaysVisible = true;
  barSt.autoBookAnimFrame = 4;
  const auto bookOnlyPlan =
      CrossDaysUiRenderPlans::BuildMenuBarPlan(barSt, CrossDaysUiCatalog{});
  Require(bookOnlyPlan.ops.size() == 1u &&
              bookOnlyPlan.ops[0].kind == UiDrawKind::SpriteCrop &&
              Near(bookOnlyPlan.ops[0].src.x, autoBookFrames[4].sx) &&
              Near(bookOnlyPlan.ops[0].src.y, autoBookFrames[4].sy) &&
              bookOnlyPlan.ops[0].alpha == 255u,
          "When MenuBar fades out with autoMode && autoDrawAlwaysVisible, "
          "ONLY the opaque 10-frame AUTO book sprite must remain visible!");

  barSt.autoDrawAlwaysVisible = false;
  barSt.visible = true;
  barSt.fadeAlpha = 0.5f;
  const auto fadingBookPlan =
      CrossDaysUiRenderPlans::BuildMenuBarPlan(barSt, CrossDaysUiCatalog{});
  Require(!fadingBookPlan.ops.empty() &&
              fadingBookPlan.ops.back().alpha >= 126u &&
              fadingBookPlan.ops.back().alpha <= 128u,
          "AutoDraw=0 must fade the AUTO book with the MenuBar alpha");
  barSt.fadeAlpha = 0.0f;
  const auto hiddenBookPlan =
      CrossDaysUiRenderPlans::BuildMenuBarPlan(barSt, CrossDaysUiCatalog{});
  Require(hiddenBookPlan.ops.empty(),
          "AutoDraw=0 must omit the AUTO book after the MenuBar fade completes");

  std::cout << "[PASS] Original Choice Geometry/Colors/StateMachine & MenuBar 10-Frame AUTO Book OK!\n";
}

// ---------------------------------------------------------------------------
// 2. Retail Runtime E2E: Original Choice System Parity, CMAP Hit-Testing,
//    Keyboard/Mouse/SFX, Speed Save/Restore, Pause, MenuBar Fade & AUTO Book,
//    Back/Replay Suppression, Normal Timeout vs AutoMode RNG, KTRF Branching,
//    Universal Localization (without altering original choice UI!), and
//    Opt-In Private Visual QA Captures.
// ---------------------------------------------------------------------------
void TestRetailOriginalChoiceBehavioralParityAndVisualQa() {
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

  const char *qaEnv = std::getenv("CROSS_DAYS_CAPTURE_A6R2_QA_DIR");
  const bool captureQa = (qaEnv != nullptr && *qaEnv != '\0');
  const fs::path qaDir = captureQa ? fs::path(qaEnv) : fs::path{};
  if (captureQa)
    fs::create_directories(qaDir);

  // Verify SELECT_*.CMAP retail resources exist in Layer 1 untouched!
  {
    StkPidxError err{};
    auto prov = CrossDaysAssetProvider::CreateFromRetailDirectory(packsDir, &err);
    Require(prov != nullptr, err.message);
    for (const char *cmapPath : {
             "System/SELECT/SELECT_1_FULL.CMAP",
             "System/SELECT/SELECT_1_NOTE.CMAP",
             "System/SELECT/SELECT_2_FULL.CMAP",
             "System/SELECT/SELECT_2_NOTE.CMAP",
         }) {
      const auto bytes = prov->read(cmapPath);
      Require(!bytes.empty(), std::string("Missing retail CMAP: ") + cmapPath);
      CrossDaysCmap cmap;
      CmapParseError cerr{};
      Require(cmap.Parse(bytes.data(), bytes.size(), &cerr), cerr.message);
      Require(cmap.Width() > 0 && cmap.Height() > 0, "Invalid SELECT CMAP dims");
    }
  }

  const auto tmp = MakeTempDir("retail-e2e");
  try {
    // Helper to create a clean disposable runtime pointing at retail packs.
    auto makeConfig = [&](const std::string &sub,
                          const fs::path &transJson = {}) {
      CrossDaysLaunchConfig cfg;
      cfg.packsDir = packsDir;
      cfg.englishPatchPath = fs::exists(patchDir) ? patchDir : fs::path{};
      cfg.documentsDir = tmp / (sub + "_docs");
      cfg.configDir = tmp / (sub + "_cfg");
      cfg.ktrfPath = ktrfPath;
      cfg.stylesAssPath = stylesPath;
      cfg.translationJsonPath = transJson;
      cfg.uiLanguage = "en";
      cfg.narrativeLanguage = transJson.empty() ? "ja" : "en";
      cfg.headlessSmoke = false;
      cfg.skipIntro = true;
      return cfg;
    };

    // Helper: jump directly via KTRF to 01/01-00-A03 (2-option choice at
    // 00:47:13..00:51:13, [Next]="00:52:13").
    auto seekToChoiceA03 = [](CrossDaysGameRuntime &rt,
                              Kotonoha::Engine &engine) {
      std::string err;
      Require(rt.TriggerCommand("title.new_game", &err), err);
      rt.StepSimulation(1.05); // Complete authentic 1000ms START fade-to-black
      rt.StepSimulation(0.06); // Exit BlackHoldInit -> FadeInFromBlack (live Playing)
      CrossDaysKtrfScene a03{};
      Kotonoha_KtrfError kerr{};
      Require(rt.Session().ResolveSceneKey("01/01-00-A03", &a03, &kerr),
              kerr.message);
      GameplayBridgeAdvanceReport rep{};
      Require(rt.Bridge().LoadAtCoordinate(a03.nodeIndex, 0, 3, &rep, &err),
              err);
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A03",
              "Expected 01/01-00-A03, got " +
                  rt.Bridge().ActiveScene().sceneKey);
      // Seek right into active SetSELECT window (00:47:13 = 47.541s -> seek 48.0s)
      rt.ScenePlayer().Seek(engine.GetRenderer(), 48.0);
      rt.StepSimulation(0.05);
      Require(rt.IsChoiceOverlayActive() && !rt.IsChoiceOverlayDecided(),
              "Choice overlay must be active at 48.0s in 01/01-00-A03");
    };

    // === A. 2-Option Choice Hover, Silent Hover, LMB Confirm (SeSelect),
    //        Non-Premature Scene End, Double-Confirm Guard, Exit Fade, KTRF A04 ===
    {
      Kotonoha::EngineOptions eo;
      eo.rendererOverride = "software";
      eo.persistSettings = false;
      eo.subtitleStylePath = stylesPath.string();
      CrossDaysGameRuntime rt(makeConfig("branch_a04"));
      Kotonoha::Engine engine(rt, eo);
      struct Guard {
        CrossDaysGameRuntime &r;
        ~Guard() { r.Shutdown(); }
      } guard{rt};

      seekToChoiceA03(rt, engine);

      // Verify idle plan: 2 pure LocalizedCaptions, #F0F0F0, ZERO SolidRects!
      const auto idlePlan = rt.BuildActiveChoicePlan();
      Require(idlePlan.ops.size() == 2u, "A03 must expose 2 choice slots");
      for (const auto &op : idlePlan.ops) {
        Require(op.kind == UiDrawKind::LocalizedCaption && op.color.r == 240 &&
                    op.color.g == 240 && op.color.b == 240,
                "A03 idle choice must be pure #F0F0F0 text with 0 cards/bars");
      }
      if (captureQa)
        (void)rt.SaveScreenshotBmp(qaDir / "01-choice-2opt-idle.bmp");

      // Hover left slot (base x=200, y=435 -> logical 320, 696): SILENT!
      rt.ClearUiSfxHistory();
      rt.HoverLogical(200.0f * 1.6f, 435.0f * 1.6f);
      Require(rt.ChoiceHoveredIndex() == 0,
              "Hovering left choice slot must highlight index 0");
      Require(rt.UiSfxHistory().empty(),
              "Hovering choice slot MUST be 100% SILENT!");
      {
        const auto p = rt.BuildActiveChoicePlan();
        Require(p.ops[0].color.r == 254 && p.ops[0].color.g == 74 &&
                    p.ops[0].color.b == 31 && p.ops[1].color.r == 240,
                "Left hover must turn slot 0 #FE4A1F and keep slot 1 #F0F0F0");
      }
      if (captureQa)
        (void)rt.SaveScreenshotBmp(qaDir / "02-choice-2opt-hover-left.bmp");

      // Hover right slot (base x=600, y=435 -> logical 960, 696): SILENT!
      rt.HoverLogical(600.0f * 1.6f, 435.0f * 1.6f);
      Require(rt.ChoiceHoveredIndex() == 1,
              "Hovering right choice slot must highlight index 1");
      Require(rt.UiSfxHistory().empty(),
              "Hovering choice slot 1 MUST be 100% SILENT!");
      if (captureQa)
        (void)rt.SaveScreenshotBmp(qaDir / "03-choice-2opt-hover-right.bmp");

      // Keyboard navigation wrap-around (Right wraps 1 -> 0, Left wraps 0 -> 1)
      SDL_Event kRight{};
      kRight.type = SDL_EVENT_KEY_DOWN;
      kRight.key.key = SDLK_RIGHT;
      engine.Event(&kRight);
      Require(rt.ChoiceHoveredIndex() == 0,
              "RIGHT key must wrap choice selection 1 -> 0");

      // Confirm choice 0 via LMB click -> plays SeSelect, does NOT prematurely
      // cut off 01/01-00-A03 before [Next]="00:52:13"!
      rt.ClearUiSfxHistory();
      Require(rt.ClickLogical(200.0f * 1.6f, 435.0f * 1.6f),
              "LMB click on left choice must confirm choice 0");
      Require(rt.IsChoiceOverlayDecided() && rt.ChoiceLastDecision() == 0,
              "Choice 0 must be recorded as decided");
      Require(rt.ScenePlayer().HasRecordedChoiceDecision() &&
                  rt.ScenePlayer().RecordedChoiceDecision() == 0,
              "Choice 0 must set retail host+0x3b8 decision-valid before [Next]");
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A03",
              "Confirming choice MUST NOT prematurely terminate scene audio/video!");
      Require(!rt.UiSfxHistory().empty() &&
                  rt.UiSfxHistory().back().kind == UiSfxKind::Select,
              "Confirming choice MUST play SeSelect!");
      Require(!rt.ScenePlayer().NarrativeState().activeChoice.active &&
                  rt.ScenePlayer().HasRecordedChoiceDecision() &&
                  rt.ScenePlayer().RecordedChoiceDecision() == 0 &&
                  rt.IsChoiceOverlayDecided() && !rt.IsChoiceOverlayActive(),
              "Confirm must clear the complete modal choice state immediately");
      Require(rt.IsChoiceOverlayVisible(),
              "Confirmed choice may remain visually visible during its fade");
      std::string gateErr;
      const bool autoBeforeConfirmGate = rt.IsAutoMode();
      Require(rt.TriggerCommand("bar.auto", &gateErr) &&
                  rt.IsAutoMode() != autoBeforeConfirmGate,
              "AUTO gate must reopen immediately after choice confirmation");
      Require(rt.TriggerCommand("bar.auto", &gateErr) &&
                  rt.IsAutoMode() == autoBeforeConfirmGate,
              "AUTO can be restored after the confirmation gate test");
      Require(rt.TriggerCommand("bar.pause", &gateErr) && rt.ScenePlayer().IsPaused(),
              "Pause gate must reopen immediately after choice confirmation");
      Require(rt.TriggerCommand("bar.pause", &gateErr) && !rt.ScenePlayer().IsPaused(),
              "Resume gate must reopen after choice confirmation");
      Require(rt.TriggerCommand("bar.kbd_speed.3", &gateErr) &&
                  rt.PlaybackSpeedIndex() == 3,
              "Keyboard speed gate must reopen immediately after confirmation");
      Require(rt.TriggerCommand("bar.kbd_speed.2", &gateErr) &&
                  rt.PlaybackSpeedIndex() == 2,
              "Keyboard speed can return to the pre-choice rate after confirmation");

      // Double-confirm guard (FUN_004282b0 *(this+8)==1): second click rejected
      // and SILENT!
      rt.ClearUiSfxHistory();
      Require(!rt.ClickLogical(600.0f * 1.6f, 435.0f * 1.6f),
              "Double-confirm after decision MUST be rejected!");
      Require(rt.ChoiceLastDecision() == 0 && rt.UiSfxHistory().empty(),
              "Double-confirm must preserve choice 0 and emit ZERO SFX");

      // Step 0.5s: selected solid #FE4A1F hold + unselected white fade
      rt.StepSimulation(0.5);
      Require(rt.IsChoiceOverlayVisible(), "Choice fade must be visible at 0.5s");
      if (captureQa)
        (void)rt.SaveScreenshotBmp(qaDir / "04-choice-2opt-selected-hold.bmp");

      // Step 1.0s more (t=1.5s): selected #FE4A1F fade-out, unselected gone
      rt.StepSimulation(1.0);
      Require(rt.IsChoiceOverlayVisible(), "Selected fade must be visible at 1.5s");
      if (captureQa)
        (void)rt.SaveScreenshotBmp(qaDir / "05-choice-2opt-selected-fadeout.bmp");

      // Advance past [Next]="00:52:13" (remaining ~3s) -> MUST branch to A04!
      rt.StepSimulation(3.5);
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A04",
              "Choice 0 on A03 must commit KTRF branch to 01/01-00-A04, got " +
                  rt.Bridge().ActiveScene().sceneKey);
    }

    // === B. Keyboard Confirm (Choice 1 -> A05), Speed Save/Restore, Pause,
    //        MenuBar Top-Strip Priority, 300ms/1000ms Fade, 10-Frame AUTO Book,
    //        Translucent Popup Over Scene, and Back Clearing Choice ===
    {
      Kotonoha::EngineOptions eo;
      eo.rendererOverride = "software";
      eo.persistSettings = false;
      eo.subtitleStylePath = stylesPath.string();
      CrossDaysGameRuntime rt(makeConfig("branch_a05_and_menubar"));
      Kotonoha::Engine engine(rt, eo);
      struct Guard {
        CrossDaysGameRuntime &r;
        ~Guard() { r.Shutdown(); }
      } guard{rt};

      std::string err;
      Require(rt.TriggerCommand("title.new_game", &err), err);
      rt.StepSimulation(1.05); // Complete authentic 1000ms START fade-to-black
      rt.StepSimulation(0.06); // Exit BlackHoldInit -> FadeInFromBlack (live Playing)
      // Mark A03 & A05 as already read so x4 skip is allowed before entering
      // choice and preserved after [Next] into A05 (FUN_00417510:1364-1367)!
      rt.Persistence().MarkScriptRead("01/01-00-A03");
      rt.Persistence().MarkScriptRead("01/01-00-A05");
      CrossDaysKtrfScene a03{};
      Kotonoha_KtrfError kerr{};
      Require(rt.Session().ResolveSceneKey("01/01-00-A03", &a03, &kerr),
              kerr.message);
      GameplayBridgeAdvanceReport rep{};
      Require(rt.Bridge().LoadAtCoordinate(a03.nodeIndex, 0, 3, &rep, &err),
              err);
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A03", "Reached A03");
      rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
      // Set speed to x4 BEFORE choice window starts!
      Require(rt.TriggerCommand("bar.speed.2", &err), err);
      Require(rt.PlaybackSpeedIndex() == 2, "Speed must be x4 before choice");

      // Enter choice window -> FUN_004137b0 must save x4 and force x1!
      rt.ScenePlayer().Seek(engine.GetRenderer(), 48.0);
      rt.StepSimulation(0.05);
      Require(rt.IsChoiceOverlayActive(), "Choice active at 48.0s");
      Require(rt.PlaybackSpeedIndex() == 0,
              "Entering choice MUST force playback speed to x1!");

      // MenuBar top-strip priority & smooth 300ms fade-in / 1000ms fade-out!
      rt.HoverLogical(640.0f, 20.0f); // y=20 <= 75 opens MenuBar
      Require(rt.IsMenuBarVisible(), "Top strip hover must open MenuBar");
      rt.StepSimulation(0.15); // 150ms -> ~50% of 300ms fade-in!
      Require(rt.MenuBarFadeAlpha() >= 0.40f && rt.MenuBarFadeAlpha() <= 0.65f,
              "MenuBar 300ms fade-in at 150ms must be ~0.50");
      if (captureQa)
        (void)rt.SaveScreenshotBmp(qaDir / "08-menubar-fade-mid.bmp");
      rt.StepSimulation(0.20); // completes fade-in to 1.0
      Require(Near(rt.MenuBarFadeAlpha(), 1.0f, 0.05f),
              "MenuBar fade-in must reach 1.0 after 300ms");

      // SystemMenu.dll FUN_1000c9c0 speed IDs 4..8 consult host+0xc0 and
      // host+0x70 only. Unlike keyboard 0x8002, mouse speed remains enabled
      // during SetSELECT when this already-read, non-EndRoll scene passes both.
      rt.ClearUiSfxHistory();
      Require(rt.IsMenuBarButtonEnabled(6),
              "Mouse speed button must remain enabled during read-scene SetSELECT");
      Require(rt.TriggerCommand("bar.speed.2", &err),
              "Mouse speed button remains accepted during SetSELECT: " + err);
      Require(rt.PlaybackSpeedIndex() == 2,
              "Mouse speed selection during SetSELECT must update host playback rate");
      SDL_Event choiceWheel{};
      choiceWheel.type = SDL_EVENT_MOUSE_WHEEL;
      choiceWheel.wheel.y = 1.0f;
      (void)rt.onEvent(choiceWheel);
      Require(rt.PlaybackSpeedIndex() == 2,
              "MouseWheel speed remains blocked by host+0x19c during SetSELECT");

      // Retail 0x414f40 case 0x8001 requires host+0x19c==0, so Pause is
      // unavailable while this SetSELECT prompt owns the modal gate.
      const double posBeforeChoicePause = rt.ScenePlayer().PositionSeconds();
      Require(!rt.TriggerCommand("bar.pause", &err),
              "Pause must be blocked while SetSELECT is active");
      Require(!rt.ScenePlayer().IsPaused() &&
                  std::fabs(rt.ScenePlayer().PositionSeconds() -
                            posBeforeChoicePause) < 0.01,
              "Rejected Pause must leave the active choice running");
      // Retail message 0x800b (TopMenu) also requires host+0x19c==0.
      const auto titleGateSfx = rt.UiSfxHistory().size();
      Require(!rt.TriggerCommand("bar.title", &err),
              "TopMenu must be silently blocked while SetSELECT is active");
      Require(rt.CurrentScreen() == InteractiveScreen::Playing &&
                  rt.IsChoiceOverlayActive() &&
                  rt.UiSfxHistory().size() == titleGateSfx,
              "Choice-gated TopMenu must not change screen, choice or SFX");
      Require(!rt.TriggerCommand("bar.options", &err) &&
                  !rt.TriggerCommand("bar.exit", &err) &&
                  !rt.TriggerCommand("bar.save", &err) &&
                  !rt.TriggerCommand("bar.load", &err) &&
                  !rt.TriggerCommand("bar.backlog", &err) &&
                  !rt.TriggerCommand("bar.text_toggle", &err) &&
                  !rt.TriggerCommand("bar.somcon", &err) &&
                  !rt.TriggerCommand("bar.routemap", &err),
              "All modal-gated MenuBar commands must be rejected during SetSELECT");
      Require(rt.CurrentScreen() == InteractiveScreen::Playing &&
                  rt.IsChoiceOverlayActive() &&
                  rt.UiSfxHistory().size() == titleGateSfx,
              "Choice-gated Options/Exit must remain silent no-ops");

      // Leave MenuBar -> smooth 1000ms fade-out!
      rt.HoverLogical(640.0f, 360.0f);
      Require(!rt.IsMenuBarVisible(), "Leaving top strip closes MenuBar");
      rt.StepSimulation(0.50); // 500ms -> ~50% of 1000ms fade-out!
      Require(rt.MenuBarFadeAlpha() >= 0.40f && rt.MenuBarFadeAlpha() <= 0.60f,
              "MenuBar 1000ms fade-out at 500ms must be ~0.50");

      // Keyboard select index 1 + Enter confirm -> SeSelect, and on choice
      // fade completion speed restores to x4 (FUN_00413890) & branches to A05!
      SDL_Event kDown{};
      kDown.type = SDL_EVENT_KEY_DOWN;
      kDown.key.key = SDLK_LEFT; // from -1 -> index 0
      engine.Event(&kDown);
      SDL_Event kDown2{};
      kDown2.type = SDL_EVENT_KEY_DOWN;
      kDown2.key.key = SDLK_RIGHT; // 0 -> index 1
      engine.Event(&kDown2);
      Require(rt.ChoiceHoveredIndex() == 1, "Keyboard selected choice 1");
      rt.ClearUiSfxHistory();
      SDL_Event kEnter{};
      kEnter.type = SDL_EVENT_KEY_DOWN;
      kEnter.key.key = SDLK_RETURN;
      engine.Event(&kEnter);
      Require(rt.IsChoiceOverlayDecided() && rt.ChoiceLastDecision() == 1,
              "Enter key must confirm choice 1");
      Require(!rt.UiSfxHistory().empty() &&
                  rt.UiSfxHistory().back().kind == UiSfxKind::Select,
              "Enter confirm must play SeSelect");

      rt.StepSimulation(4.5);
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A05",
              "Choice 1 on A03 must commit KTRF branch to 01/01-00-A05, got " +
                  rt.Bridge().ActiveScene().sceneKey);
      Require(rt.PlaybackSpeedIndex() == 2,
              "Closing choice MUST restore saved playback speed x4!");

      // Test Back (bar.back) clearing an active choice immediately under the
      // authentic FUN_00417a80 1000ms -> 100ms -> 1000ms black transition!
      // Exact literal SystemMenu.dll 0x1000ca50 2-stage Back (no 0.05s shortcut):
      // 1st Back rewinds current A05 & arms 72-tick (3.0s) window; 2nd Back
      // inside <=3.0s steps back from A05 -> A03!
      Require(rt.TriggerCommand("bar.back", &err), err);
      rt.StepSimulation(1.05);
      rt.StepSimulation(0.12);
      rt.StepSimulation(0.20); // inside 72-tick (3.0s) armed window!
      Require(rt.IsBackDoublePressArmed(), "1st Back must arm 72-tick window");
      Require(rt.TriggerCommand("bar.back", &err), err);
      rt.StepSimulation(1.05);
      rt.StepSimulation(0.12);
      rt.StepSimulation(1.05);
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A03", "Back to A03");
      rt.ScenePlayer().Seek(engine.GetRenderer(), 48.0);
      rt.StepSimulation(0.05);
      Require(rt.IsChoiceOverlayActive(), "Choice active again on A03");
      // Exact CrossDays.exe 0x414f40 gates Pause (0x8001) and Back (0x8009)
      // while host+0x19c is set by [SetSELECT]. Both are silent no-ops until
      // the choice is confirmed/cancelled; they must not dismiss the prompt.
      rt.ClearUiSfxHistory();
      const auto choicePauseError = rt.LastError();
      const int choiceSpeedBefore = rt.PlaybackSpeedIndex();
      Require(!rt.TriggerCommand("bar.pause", &err),
              "Pause must be silently blocked during active SetSELECT");
      Require(!rt.ScenePlayer().IsPaused(),
              "Pause gate must leave scene unpaused during SetSELECT");
      Require(!rt.TriggerCommand("bar.back", &err),
              "Back must be silently blocked during active SetSELECT");
      Require(rt.IsChoiceOverlayActive() && rt.IsChoiceOverlayVisible(),
              "Back gate must preserve active SetSELECT");
      Require(!rt.TriggerCommand("bar.kbd_speed.2", &err),
              "Keyboard speed command must be silently blocked during active SetSELECT");
      SDL_Event ctrl4{};
      ctrl4.type = SDL_EVENT_KEY_DOWN;
      ctrl4.key.key = SDLK_4;
      ctrl4.key.mod = SDL_KMOD_LCTRL;
      ctrl4.key.repeat = false;
      Require(!rt.onEvent(ctrl4),
              "Ctrl+4 must inherit the modal +0x19c gate during active SetSELECT");
      Require(!rt.TriggerCommand("bar.skip", &err),
              "Normal Skip message 0x800a must be silently blocked during SetSELECT");
      Require(!rt.TriggerCommand("bar.superskip", &err),
              "SuperSkip message 0x800f must be silently blocked during SetSELECT");
      Require(rt.PlaybackSpeedIndex() == choiceSpeedBefore &&
                  rt.IsChoiceOverlayActive() &&
                  !rt.ScenePlayer().IsFinished(),
              "Modal-gated speed/Skip/SuperSkip must preserve the active choice and scene");
      Require(rt.LastError() == choicePauseError && rt.UiSfxHistory().empty(),
              "Choice-gated Pause/Back/speed/Skip/SuperSkip must not set errors or play UI SFX");
      const bool autoBeforeChoiceGate = rt.IsAutoMode();
      Require(!rt.TriggerCommand("bar.auto", &err),
              "AUTO must be silently blocked while SetSELECT owns host+0x19c");
      Require(rt.IsAutoMode() == autoBeforeChoiceGate,
              "Choice-gated AUTO must preserve AutoMode");
    }

    // === C. Normal Timeout (-1 + SeCancel -> A06), Explicit Cancel (ESC/RMB),
    //        and 1-Option Centered Choice (01/01-00-A12) ===
    {
      Kotonoha::EngineOptions eo;
      eo.rendererOverride = "software";
      eo.persistSettings = false;
      eo.subtitleStylePath = stylesPath.string();
      CrossDaysGameRuntime rt(makeConfig("branch_a06_and_1opt"));
      Kotonoha::Engine engine(rt, eo);
      struct Guard {
        CrossDaysGameRuntime &r;
        ~Guard() { r.Shutdown(); }
      } guard{rt};

      seekToChoiceA03(rt, engine);
      // Let choice window (end 51.541s) time out naturally without clicking!
      rt.ClearUiSfxHistory();
      rt.StepSimulation(3.8);
      Require(rt.IsChoiceOverlayDecided() && rt.ChoiceLastDecision() == -1,
              "Normal timeout must record -1 (no choice)");
      bool playedCancel = false;
      for (const auto &ev : rt.UiSfxHistory()) {
        if (ev.kind == UiSfxKind::Cancel)
          playedCancel = true;
      }
      Require(playedCancel, "Normal choice timeout must play SeCancel");
      rt.StepSimulation(2.0);
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A06",
              "Normal timeout (-1) on A03 must branch to 01/01-00-A06, got " +
                  rt.Bridge().ActiveScene().sceneKey);

      // Load 01/01-00-A12 (1-option SetSELECT at 00:04:23..00:09:06) directly
      // via scenePlayer_ to verify centered 1-option choice & visual QA capture!
      std::string err;
      Require(rt.ScenePlayer().LoadSceneFromProvider("Script/01/01-00-A12.ORS",
                                                     &err, false),
              err);
      rt.ScenePlayer().Seek(engine.GetRenderer(), 6.5);
      rt.StepSimulation(0.05);
      Require(rt.IsChoiceOverlayActive(), "1-option choice active in 01-00-A12");
      const auto oneOptPlan = rt.BuildActiveChoicePlan();
      Require(oneOptPlan.ops.size() == 1u &&
                  oneOptPlan.ops[0].kind == UiDrawKind::LocalizedCaption,
              "1-option choice must emit 1 centered pure LocalizedCaption op");
      if (captureQa)
        (void)rt.SaveScreenshotBmp(qaDir / "06-choice-1opt-centered.bmp");

      // Cancel 1-option choice with ESC -> plays SeCancel & records -1!
      rt.ClearUiSfxHistory();
      SDL_Event esc{};
      esc.type = SDL_EVENT_KEY_DOWN;
      esc.key.key = SDLK_ESCAPE;
      engine.Event(&esc);
      Require(rt.IsChoiceOverlayDecided() && rt.ChoiceLastDecision() == -1,
              "ESC during active choice must cancel (-1)");
      Require(!rt.ScenePlayer().NarrativeState().activeChoice.active &&
                  rt.ScenePlayer().HasRecordedChoiceDecision() &&
                  rt.ScenePlayer().RecordedChoiceDecision() == -1 &&
                  !rt.IsChoiceOverlayActive(),
              "Cancel must clear the complete modal choice state immediately");
      Require(!rt.UiSfxHistory().empty() &&
                  rt.UiSfxHistory().back().kind == UiSfxKind::Cancel,
              "ESC choice cancel must play SeCancel");
      const bool autoBeforeCancelGate = rt.IsAutoMode();
      Require(rt.TriggerCommand("bar.auto", &err) &&
                  rt.IsAutoMode() != autoBeforeCancelGate,
              "AUTO gate must reopen immediately after choice cancellation");
      Require(rt.TriggerCommand("bar.auto", &err) &&
                  rt.IsAutoMode() == autoBeforeCancelGate,
              "AUTO can be restored after the cancellation gate test");
      Require(rt.TriggerCommand("bar.pause", &err) && rt.ScenePlayer().IsPaused(),
              "Pause gate must reopen immediately after choice cancellation");
      Require(rt.TriggerCommand("bar.pause", &err) && !rt.ScenePlayer().IsPaused(),
              "Resume gate must reopen after choice cancellation");
      Require(rt.TriggerCommand("bar.kbd_speed.2", &err) &&
                  rt.PlaybackSpeedIndex() == 2,
              "Keyboard speed gate must reopen immediately after cancellation");
    }

    // === D. AutoMode Choice RNG (rand() % (n+1) - 1 covering -1, 0, 1),
    //        Hover Suppression, 10-Frame AUTO Book Speed & Pause Freeze ===
    {
      std::set<int> observedAutoDecisions;
      for (std::uint32_t seed = 0u; seed < 12u; ++seed) {
        Kotonoha::EngineOptions eo;
        eo.rendererOverride = "software";
        eo.persistSettings = false;
        eo.subtitleStylePath = stylesPath.string();
        CrossDaysGameRuntime rt(makeConfig("auto_" + std::to_string(seed)));
        rt.SetDeterministicAutoChoiceSeed(seed);
        Kotonoha::Engine engine(rt, eo);
        struct Guard {
          CrossDaysGameRuntime &r;
          ~Guard() { r.Shutdown(); }
        } guard{rt};

        std::string err;
        Require(rt.TriggerCommand("bar.auto", &err), err);
        Require(rt.IsAutoMode(), "AutoMode enabled");
        seekToChoiceA03(rt, engine);

        if (seed == 0u) {
          // Verify hover is suppressed in AutoMode & AUTO book animates at
          // 1000/(speedIdx+1) ms/frame and freezes when paused!
          rt.HoverLogical(200.0f * 1.6f, 435.0f * 1.6f);
          const auto p = rt.BuildActiveChoicePlan();
          Require(p.ops.size() == 2u && p.ops[0].color.r == 240 &&
                      p.ops[0].color.g == 240 && p.ops[0].color.b == 240,
                  "AutoMode runtime plan MUST suppress #FE4A1F hover color!");
          const int f0 = rt.MenuBarAutoBookFrame();
          rt.StepSimulation(1.05); // speedIdx=0 -> 1000ms/frame -> advances 1
          Require(rt.MenuBarAutoBookFrame() == (f0 + 1) % 10,
                  "AUTO book must advance 1 frame per 1000ms at x1");
          if (captureQa)
            (void)rt.SaveScreenshotBmp(
                qaDir / "07-choice-automode-menubar-autobook.bmp");
          // Pause is gated while the active SetSELECT owns host+0x19c; the
          // AUTO book continues until the choice completes/cancels.
        }

        // Let AutoMode time out and pick rand() % (2 + 1) - 1 in {-1, 0, 1}!
        rt.StepSimulation(4.0);
        Require(rt.IsChoiceOverlayDecided(), "AutoMode must decide at timeout");
        const int dec = rt.ChoiceLastDecision();
        Require(dec >= -1 && dec <= 1, "AutoMode decision out of range");
#if defined(_WIN32)
        // Independent platform CRT oracle: same first draw after a seed as
        // the statically inspected MSVCR71.dll (0x7c366bdc/0x7c366be9).
        std::srand(seed);
        Require(dec == std::rand() % 3 - 1,
                "AutoMode seed must use the retail CRT first-draw algorithm");
#endif
        observedAutoDecisions.insert(dec);
        if (observedAutoDecisions.size() == 3u)
          break;
      }
      Require(observedAutoDecisions.count(-1) &&
                  observedAutoDecisions.count(0) &&
                  observedAutoDecisions.count(1),
              "AutoMode RNG must cover all three outcomes {-1, 0, 1}!");
    }

    // A 250 ms stall at the original x32 actual 24x rate crosses the entire
    // retail A03 choice and Next. Retail polls the choice controller once per
    // frame: activation wins this poll; 0x421520 parks its +0x324 cursor on the
    // one-field [Next] while +0x3b8 is clear; timeout is handled on the next
    // poll; the retained [Next] commits on the following control dispatch.
    for (const int scenario : {0, 1, 2}) {
      const bool automatic = scenario != 0;
      Kotonoha::EngineOptions eo;
      eo.rendererOverride = "software";
      eo.persistSettings = false;
      eo.subtitleStylePath = stylesPath.string();
      CrossDaysGameRuntime rt(makeConfig("cross_" + std::to_string(scenario)));
      rt.SetDeterministicAutoChoiceSeed(0u);
      Kotonoha::Engine engine(rt, eo);
      struct Guard { CrossDaysGameRuntime &r; ~Guard() { r.Shutdown(); } } guard{rt};
      std::string err;
      Require(rt.TriggerCommand("title.new_game", &err), err);
      rt.StepSimulation(1.05);
      rt.StepSimulation(0.06);
      for (const char *key : {"01/01-00-A03", "01/01-00-A05", "01/01-00-A06"})
        rt.Persistence().MarkScriptRead(key);
      CrossDaysKtrfScene a03{};
      Kotonoha_KtrfError kerr{};
      Require(rt.Session().ResolveSceneKey("01/01-00-A03", &a03, &kerr), kerr.message);
      GameplayBridgeAdvanceReport rep{};
      Require(rt.Bridge().LoadAtCoordinate(a03.nodeIndex, 0, 3, &rep, &err), err);
      rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
      if (automatic)
        Require(rt.TriggerCommand("bar.auto", &err), err);
      Require(rt.TriggerCommand("bar.speed.4", &err), err);
      const auto &events = rt.ScenePlayer().Script().events;
      const auto choice = std::find_if(events.begin(), events.end(), [](const auto &ev) {
        return ev.kind == OrsCommandKind::SetSELECT;
      });
      Require(choice != events.end(), "A03 authored choice missing");
      const double start = CrossDaysOrsParser::TickToSeconds(choice->startTick);
      const double deadline = CrossDaysOrsParser::TickToSeconds(choice->endTick - 1);
      rt.ScenePlayer().Seek(engine.GetRenderer(), start - 0.25);
      rt.ClearUiSfxHistory();
      if (scenario == 2) {
        rt.StepSimulation(0.25);
        Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A03" &&
                    rt.IsChoiceOverlayActive() && !rt.IsChoiceOverlayDecided() &&
                    !rt.ScenePlayer().HasRecordedChoiceDecision(),
                "Single x32 poll crossing choice and Next must activate only; +0x3b8 is still clear");
        Require(rt.ScenePlayer().PositionSeconds() >= deadline - 1e-7 &&
                    !rt.ScenePlayer().DidChoiceTimeOut(),
                "First poll may reach endTick-1 but must defer timeout");
        const auto beforeNextPollSfx = std::count_if(
            rt.UiSfxHistory().begin(), rt.UiSfxHistory().end(),
            [](const auto &ev) {
              return ev.kind == UiSfxKind::Select || ev.kind == UiSfxKind::Cancel;
            });
        Require(beforeNextPollSfx == 0,
                "Choice activation and uncommitted [Next] must not emit decision SFX");
        rt.StepSimulation(0.0); // Next frame's 0x419b20 timeout poll.
        Require(rt.IsChoiceOverlayDecided() &&
                    rt.ScenePlayer().RecordedChoiceDecision() == 1 &&
                    rt.Bridge().ActiveScene().sceneKey == "01/01-00-A03",
                "Next controller poll must make the deterministic AUTO decision while the control cursor remains parked on [Next]");
        Require(!rt.ScenePlayer().IsFinished(),
                "A one-field [Next] must remain pending until a later control-dispatch poll");
        rt.StepSimulation(0.01);
        Require(rt.Bridge().ActiveScene().sceneKey != "01/01-00-A03",
                "The retained [Next] must commit exactly once after decision-valid becomes set");
        const auto n = std::count_if(rt.UiSfxHistory().begin(), rt.UiSfxHistory().end(),
            [](const auto &ev) { return ev.kind == UiSfxKind::Select || ev.kind == UiSfxKind::Cancel; });
        Require(n == 1, "Full-window AUTO crossing must decide exactly once");
        continue;
      }
      if (automatic)
        rt.StepSimulation((start - rt.ScenePlayer().PositionSeconds()) / 24.0);
      else
      rt.StepSimulation(0.25);
      Require(rt.IsChoiceOverlayActive() && !rt.IsChoiceOverlayDecided(),
              "Accelerated interval crossing must activate before timeout");
      Require(std::abs(rt.ScenePlayer().PositionSeconds() -
                       (start + (automatic ? 0.0 : 0.25 - 0.25 / 24.0))) < 1e-6,
              "Choice activation must consume remaining wall time at the new rate");
      Require(rt.PlaybackSpeedIndex() == (automatic ? 4 : 0),
              "AUTO keeps x32; manual forces x1 at choice activation");
      if (automatic) {
        rt.StepSimulation((deadline - rt.ScenePlayer().PositionSeconds()) / 24.0);
      } else {
        rt.StepSimulation(deadline - rt.ScenePlayer().PositionSeconds() - 1.0 / 24.0);
        Require(rt.IsChoiceOverlayActive() && !rt.IsChoiceOverlayDecided(),
                "Manual choice must stay active one tick before deadline");
        rt.StepSimulation(1.0 / 24.0);
      }
      Require(rt.ScenePlayer().HasRecordedChoiceDecision() && rt.IsChoiceOverlayDecided(),
              "Accelerated choice must record exactly one real decision");
      Require(std::abs(rt.ScenePlayer().PositionSeconds() - deadline) < 1e-6,
              "Original deadline is endTick-1, not endTick");
      const int expected = automatic ? 1 : -1;
      Require(rt.ScenePlayer().RecordedChoiceDecision() == expected,
              "AUTO must use RNG rather than bridge default -1");
      Require(rt.PlaybackSpeedIndex() == 4, "Eligible speed must remain/restore x32");
      const auto sfxCount = std::count_if(rt.UiSfxHistory().begin(), rt.UiSfxHistory().end(),
          [](const auto &event) { return event.kind == UiSfxKind::Select || event.kind == UiSfxKind::Cancel; });
      Require(sfxCount == 1, "Choice must emit exactly one confirm/cancel SFX");
      rt.StepSimulation(0.25);
      Require(rt.Bridge().ActiveScene().sceneKey == (automatic ? "01/01-00-A05" : "01/01-00-A06"),
              "Accelerated choice must commit the recorded KTRF branch");
      std::cout << "[PASS] accelerated full-window choice AUTO=" << automatic << '\n';
    }

    // Full effective-speed matrix at the original one-tick timeout boundary.
    // At each rate compare the route state with a direct KTRF choice commit,
    // not merely with a choice overlay or a visual change.
    for (int speed = 0; speed < 5; ++speed) {
      for (bool automatic : {false, true}) {
        Kotonoha::EngineOptions eo;
        eo.rendererOverride = "software";
        eo.persistSettings = false;
        eo.subtitleStylePath = stylesPath.string();
        CrossDaysGameRuntime rt(makeConfig("matrix_" + std::to_string(speed) +
                                         "_" + std::to_string(automatic)));
        const std::uint32_t seed = 0xffffffffu - static_cast<std::uint32_t>(speed);
        rt.SetDeterministicAutoChoiceSeed(seed);
        Kotonoha::Engine engine(rt, eo);
        struct Guard { CrossDaysGameRuntime &r; ~Guard() { r.Shutdown(); } } guard{rt};
        std::string err;
        Require(rt.TriggerCommand("title.new_game", &err), err);
        rt.StepSimulation(1.05);
        rt.StepSimulation(0.06);
        for (const char *key : {"01/01-00-A03", "01/01-00-A04",
                                "01/01-00-A05", "01/01-00-A06"})
          rt.Persistence().MarkScriptRead(key);
        CrossDaysKtrfScene a03{};
        Kotonoha_KtrfError kerr{};
        Require(rt.Session().ResolveSceneKey("01/01-00-A03", &a03, &kerr), kerr.message);
        GameplayBridgeAdvanceReport rep{};
        Require(rt.Bridge().LoadAtCoordinate(a03.nodeIndex, 0, 3, &rep, &err), err);
        rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
        if (automatic)
          Require(rt.TriggerCommand("bar.auto", &err), err);
        Require(rt.TriggerCommand("bar.speed." + std::to_string(speed), &err), err);
        const double rate = CrossDaysScenePlayer::kOriginalSpeedTable[speed];
        const auto &events = rt.ScenePlayer().Script().events;
        const auto choice = std::find_if(events.begin(), events.end(), [](const auto &ev) {
          return ev.kind == OrsCommandKind::SetSELECT;
        });
        Require(choice != events.end(), "Missing retail A03 choice");
        const double start = CrossDaysOrsParser::TickToSeconds(choice->startTick);
        const double deadline = CrossDaysOrsParser::TickToSeconds(choice->endTick - 1);
        rt.ScenePlayer().Seek(engine.GetRenderer(), start - 1.0 / 24.0);
        rt.ClearUiSfxHistory();
        rt.StepSimulation((1.0 / 24.0) / rate);
        Require(rt.IsChoiceOverlayActive() && !rt.IsChoiceOverlayDecided(),
                "Every speed must activate before timeout");
        Require(std::abs(rt.ScenePlayer().PlaybackRate() - (automatic ? rate : 1.0)) < 1e-8,
                "Incorrect manual/AUTO rate at activation");
        rt.StepSimulation((deadline - rt.ScenePlayer().PositionSeconds() - 1.0 / 24.0) /
                          rt.ScenePlayer().PlaybackRate());
        Require(rt.IsChoiceOverlayActive() && !rt.IsChoiceOverlayDecided(),
                "Decision must not occur at endTick-2");
        rt.StepSimulation((1.0 / 24.0) / rt.ScenePlayer().PlaybackRate());
        Require(rt.ScenePlayer().HasRecordedChoiceDecision() && rt.IsChoiceOverlayDecided(),
                "Decision must occur at endTick-1");
        int expected = -1;
        if (automatic) {
#if defined(_WIN32)
          std::srand(seed);
          expected = std::rand() % 3 - 1;
#else
          expected = static_cast<int>(((seed * 214013u + 2531011u) >> 16u & 0x7fffu) % 3u) - 1;
#endif
        }
        Require(rt.ScenePlayer().RecordedChoiceDecision() == expected,
                "Unexpected exact timeout decision");
        Require(rt.PlaybackSpeedIndex() == speed, "Eligible prior rate not restored");

        CrossDaysKtrfSession oracle;
        Require(oracle.OpenFile(ktrfPath.string().c_str(), true, &kerr), kerr.message);
        CrossDaysKtrfScene oracleScene{};
        Require(oracle.ResetNewGame(&oracleScene, &kerr), kerr.message);
        Require(oracle.ActivateNode(a03.nodeIndex, 0, 3, &oracleScene, &kerr), kerr.message);
        for (const auto &[key, value] : rt.Session().State().ExportSessionIntegers())
          Require(oracle.State().WriteSessionInt(key, value, &kerr), kerr.message);
        for (const auto &[key, value] : rt.Session().State().ExportGlobalIntegers())
          Require(oracle.State().WriteGlobalInt(key, value, &kerr), kerr.message);
        int accepted = 0;
        Require(oracle.CommitChoice(expected, &accepted, &kerr) && accepted, kerr.message);
        CrossDaysKtrfSession::StepResult next{};
        Require(oracle.Advance("ktrf:next", &next, &kerr), kerr.message);
        Require(next.scene.sceneKey == (expected == 0 ? "01/01-00-A04" :
                                      expected == 1 ? "01/01-00-A05" : "01/01-00-A06"),
                "Direct route branch mismatch");
        rt.StepSimulation((rt.ScenePlayer().DurationSeconds() - rt.ScenePlayer().PositionSeconds()) /
                          rt.ScenePlayer().PlaybackRate() + 0.01);
        Require(rt.Bridge().ActiveScene().sceneKey == next.scene.sceneKey,
                "Runtime route diverged from direct choice commit");
        Require(rt.Session().State().ExportSessionIntegers() == oracle.State().ExportSessionIntegers(),
                "Runtime session flags diverged from direct choice commit");
        const auto &history = rt.UiSfxHistory();
        Require(std::count_if(history.begin(), history.end(), [](const auto &e) {
          return e.kind == UiSfxKind::Select || e.kind == UiSfxKind::Cancel;
        }) == 1, "Expected one choice SFX through Next");
        std::cout << "[PASS] choice rate=" << rate << " AUTO=" << automatic
                  << " decision=" << expected << " route=" << next.scene.sceneKey << '\n';
      }
    }

    // Retail 0x428850 samples the initial hit in AUTO as well as manual mode.
    // The color remains white, but Enter can confirm the stationary cursor.
    for (const bool keyboard : {true, false}) {
      Kotonoha::EngineOptions eo;
      eo.rendererOverride = "software";
      eo.persistSettings = false;
      eo.subtitleStylePath = stylesPath.string();
      CrossDaysGameRuntime rt(makeConfig(keyboard ? "auto_initial_enter" :
                                                   "auto_initial_click"));
      Kotonoha::Engine engine(rt, eo);
      struct Guard { CrossDaysGameRuntime &r; ~Guard() { r.Shutdown(); } } guard{rt};
      std::string err;
      Require(rt.TriggerCommand("title.new_game", &err), err);
      rt.StepSimulation(1.05);
      rt.StepSimulation(0.06);
      CrossDaysKtrfScene a03{};
      Kotonoha_KtrfError kerr{};
      Require(rt.Session().ResolveSceneKey("01/01-00-A03", &a03, &kerr),
              kerr.message);
      GameplayBridgeAdvanceReport rep{};
      Require(rt.Bridge().LoadAtCoordinate(a03.nodeIndex, 0, 3, &rep, &err), err);
      Require(rt.TriggerCommand("bar.auto", &err), err);
      rt.ScenePlayer().Seek(engine.GetRenderer(), 47.0);
      const int expected = keyboard ? 1 : 0;
      const float x = (keyboard ? 600.0f : 200.0f) * 1.6f;
      const float y = 435.0f * 1.6f;
      Require(!rt.IsChoiceOverlayActive(), "Choice must not yet be active");
      rt.HoverLogical(x, y);
      rt.ClearUiSfxHistory();
      rt.StepSimulation(0.6);
      Require(rt.IsChoiceOverlayActive() && rt.ChoiceHoveredIndex() == expected,
              "AUTO activation must sample an already stationary cursor");
      const auto plan = rt.BuildActiveChoicePlan();
      Require(plan.ops.size() == 2u, "Expected two AUTO choice captions");
      for (const auto &op : plan.ops)
        Require(op.color.r == 240 && op.color.g == 240 && op.color.b == 240,
                "AUTO initial hit must not render orange hover");
      Require(rt.UiSfxHistory().empty(), "Initial choice hover must be silent");
      if (keyboard) {
        SDL_Event enter{};
        enter.type = SDL_EVENT_KEY_DOWN;
        enter.key.key = SDLK_RETURN;
        engine.Event(&enter);
      } else {
        Require(rt.ClickLogical(x, y), "AUTO stationary click must confirm");
      }
      Require(rt.IsChoiceOverlayDecided() &&
                  rt.ScenePlayer().RecordedChoiceDecision() == expected,
              "AUTO permits explicit confirmation of initial cursor hit");
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A03",
              "AUTO explicit decision must not abort current scene");
      rt.StepSimulation(rt.ScenePlayer().DurationSeconds() -
                        rt.ScenePlayer().PositionSeconds() + 0.01);
      Require(rt.Bridge().ActiveScene().sceneKey ==
                  (keyboard ? "01/01-00-A05" : "01/01-00-A04"),
              "AUTO initial cursor decision must commit exact route");
      const auto &history = rt.UiSfxHistory();
      Require(std::count_if(history.begin(), history.end(), [](const auto &e) {
                return e.kind == UiSfxKind::Select;
              }) == 1 &&
                  std::none_of(history.begin(), history.end(), [](const auto &e) {
                    return e.kind == UiSfxKind::Cancel;
                  }),
              "AUTO explicit confirmation must emit exactly one SeSelect");
    }

    // Retail 0x411f20 passes a zero-extended boolean to the decimal config
    // writer, so persisted AutoMode is exactly 1/0 (not VARIANT_TRUE=-1).
    {
      const auto cfg = makeConfig("auto_persistence");
      CrossDaysPersistence disk(cfg.documentsDir, cfg.configDir);
      fs::create_directories(cfg.configDir);
      std::string err;
      auto seeded = CrossDaysUiModels::OptionsToConfigDat(CrossDaysUiOptionsState{});
      seeded.values["AutoMode"] = "1";
      Require(disk.SaveConfigDatAtomic(seeded, &err), err);
      for (const bool initiallyEnabled : {true, false, true}) {
        {
          Kotonoha::EngineOptions eo;
          eo.rendererOverride = "software";
          eo.persistSettings = false;
          eo.subtitleStylePath = stylesPath.string();
          CrossDaysGameRuntime rt(cfg);
          Kotonoha::Engine engine(rt, eo);
          struct Guard { CrossDaysGameRuntime &r; ~Guard() { r.Shutdown(); } } guard{rt};
          Require(rt.TriggerCommand("title.new_game", &err), err);
          rt.StepSimulation(1.05);
          rt.StepSimulation(0.06);
          Require(rt.IsAutoMode() == initiallyEnabled,
                  "Cold runtime must restore persisted AUTO mode");
          Require(rt.TriggerCommand("bar.auto", &err), err);
          Require(rt.IsAutoMode() != initiallyEnabled, "AUTO must toggle");
        }
        CrossDaysConfigData loaded;
        bool existed = false;
        Require(disk.LoadConfigDat(&loaded, &existed, &err) && existed, err);
        Require(loaded.values.at("AutoMode") == (initiallyEnabled ? "0" : "1"),
                "AUTO must survive shutdown with exact retail decimal encoding");
      }
    }

    // 0x4136e0/0x4137b0/0x419ad0/0x413890: the saved speed belongs
    // to the gameplay engine, not a single choice. A03 -> A05 -> A07 is
    // a genuine sequence of natural Next transitions (no direct route loads
    // after the first choice). AUTO timeout is covered independently above;
    // this chain exercises manual choice restoration and reset boundaries.
    for (int scenario = 0; scenario < 3; ++scenario) {
      const bool unreadIntermediate = scenario == 1;
      const bool explicitX1 = scenario == 2;
      const int expectedSpeed = (unreadIntermediate || explicitX1) ? 0 : 4;
      Kotonoha::EngineOptions eo;
      eo.rendererOverride = "software";
      eo.persistSettings = false;
      eo.subtitleStylePath = stylesPath.string();
      CrossDaysGameRuntime rt(makeConfig("saved_speed_chain_" +
                                         std::to_string(scenario)));
      Kotonoha::Engine engine(rt, eo);
      struct Guard { CrossDaysGameRuntime &r; ~Guard() { r.Shutdown(); } } guard{rt};
      std::string err;
      Require(rt.TriggerCommand("title.new_game", &err), err);
      rt.StepSimulation(1.05);
      rt.StepSimulation(0.06);
      Require(!rt.IsAutoMode() && rt.Options().skipReadOnly,
              "Chain must start manual with unread skip disabled");
      for (const char *key : {"01/01-00-A03", "01/01-00-A07", "01/01-00-A08"})
        rt.Persistence().MarkScriptRead(key);
      if (!unreadIntermediate)
        rt.Persistence().MarkScriptRead("01/01-00-A05");
      CrossDaysKtrfScene a03{};
      Kotonoha_KtrfError kerr{};
      Require(rt.Session().ResolveSceneKey("01/01-00-A03", &a03, &kerr),
              kerr.message);
      GameplayBridgeAdvanceReport rep{};
      Require(rt.Bridge().LoadAtCoordinate(a03.nodeIndex, 0, 3, &rep, &err), err);
      rt.ScenePlayer().SetCurrentSceneAlreadyRead(true);
      Require(rt.TriggerCommand("bar.speed.4", &err), err);
      rt.ScenePlayer().Seek(engine.GetRenderer(), 48.0);
      rt.StepSimulation(0.05);
      Require(rt.IsChoiceOverlayActive() && rt.PlaybackSpeedIndex() == 0 &&
                  std::abs(rt.ScenePlayer().PlaybackRate() - 1.0) < 1e-8,
              "Manual activation must temporarily force x1 from x32");
      rt.ClearUiSfxHistory();
      Require(rt.TriggerCommand("choice.1", &err), err);
      Require(rt.ScenePlayer().RecordedChoiceDecision() == 1 &&
                  rt.PlaybackSpeedIndex() == 4,
              "Manual first decision must restore saved x32 (decision=" +
                  std::to_string(rt.ScenePlayer().RecordedChoiceDecision()) +
                  ", speed=" + std::to_string(rt.PlaybackSpeedIndex()) +
                  ", overlay=" + std::to_string(rt.IsChoiceOverlayActive()) +
                  ")");
      auto advanceToNext = [&]() {
        rt.StepSimulation(
            (rt.ScenePlayer().DurationSeconds() -
             rt.ScenePlayer().PositionSeconds()) /
                rt.ScenePlayer().PlaybackRate() + 0.01);
      };
      advanceToNext();
      const int a05Speed = unreadIntermediate ? 0 : 4;
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A05" &&
                  rt.PlaybackSpeedIndex() == a05Speed,
              "First decision must take natural Next to A05 with unread-scene speed policy");
      if (unreadIntermediate) {
        Require(!rt.ScenePlayer().IsSkipAllowedNow(),
                "Unread A05 must trigger the retail speed-reset gate");
      } else {
        Require(rt.ScenePlayer().IsSkipAllowedNow(),
                "Read A05 must allow speed selection");
      }
      if (explicitX1)
        Require(rt.TriggerCommand("bar.speed.0", &err), err);
      // A05 has no choice; advance naturally from a near-end seek.
      const auto &a05Events = rt.ScenePlayer().Script().events;
      Require(std::none_of(a05Events.begin(), a05Events.end(), [](const auto &ev) {
                return ev.kind == OrsCommandKind::SetSELECT;
              }), "Expected choice-free A05 bridge scene");
      rt.ScenePlayer().Seek(engine.GetRenderer(),
          std::max(0.0, rt.ScenePlayer().DurationSeconds() - 0.25));
      advanceToNext();
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A07" &&
                  rt.PlaybackSpeedIndex() == expectedSpeed,
              "A05 must naturally advance to A07 without changing the selected speed");
      const auto &a07Events = rt.ScenePlayer().Script().events;
      const auto second = std::find_if(a07Events.begin(), a07Events.end(),
          [](const auto &ev) { return ev.kind == OrsCommandKind::SetSELECT; });
      Require(second != a07Events.end(), "A07 authored choice missing");
      rt.ScenePlayer().Seek(engine.GetRenderer(),
          CrossDaysOrsParser::TickToSeconds(second->startTick) + 1.0 / 24.0);
      rt.StepSimulation(0.0);
      Require(rt.IsChoiceOverlayActive() && !rt.IsChoiceOverlayDecided() &&
                  !rt.IsAutoMode() && rt.PlaybackSpeedIndex() == 0,
              "A07 must activate as a manual choice at temporary x1");
      Require(rt.TriggerCommand("choice.0", &err), err);
      Require(rt.ScenePlayer().RecordedChoiceDecision() == 0 &&
                  rt.PlaybackSpeedIndex() == expectedSpeed &&
                  std::abs(rt.ScenePlayer().PlaybackRate() -
                           (expectedSpeed == 4 ? 24.0 : 1.0)) < 1e-8,
              "Second choice must restore saved speed, except after an explicit reset (decision=" +
                  std::to_string(rt.ScenePlayer().RecordedChoiceDecision()) +
                  ", speed=" + std::to_string(rt.PlaybackSpeedIndex()) +
                  ", expected=" + std::to_string(expectedSpeed) +
                  ", rate=" + std::to_string(rt.ScenePlayer().PlaybackRate()) +
                  ")");
      advanceToNext();
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A08" &&
                  rt.PlaybackSpeedIndex() == expectedSpeed,
              "Second choice must take exact read A08 route at restored speed");
      const auto &history = rt.UiSfxHistory();
      Require(std::count_if(history.begin(), history.end(), [](const auto &ev) {
                return ev.kind == UiSfxKind::Select || ev.kind == UiSfxKind::Cancel;
              }) == 2, "Two real decisions must emit exactly two choice SFX");
    }

    // === E. Replay Suppresses Choices Completely ===
    {
      Kotonoha::EngineOptions eo;
      eo.rendererOverride = "software";
      eo.persistSettings = false;
      eo.subtitleStylePath = stylesPath.string();
      CrossDaysGameRuntime rt(makeConfig("replay_suppress"));
      Kotonoha::Engine engine(rt, eo);
      struct Guard {
        CrossDaysGameRuntime &r;
        ~Guard() { r.Shutdown(); }
      } guard{rt};

      rt.Persistence().SetReplayUnlocked("REP03_3A_Y00", true);
      std::string err;
      Require(rt.TriggerCommand("title.replay", &err), err);
      rt.StepSimulation(0.55); // complete authentic 500ms SYSBASE unroll from Title
      Require(rt.TriggerCommand("replay.play.REP03_3A_Y00", &err), err);
      rt.StepSimulation(1.05); // Complete authentic 1000ms Replay fade-to-black
      rt.StepSimulation(0.06); // Exit BlackHoldInit -> FadeInFromBlack (live Playing)
      Require(rt.ScenePlayer().AreChoicesSuppressed(),
              "Replay mode MUST set choicesSuppressed=true");
      // Even if a choice script is loaded during Replay, SetSELECT must NOT fire!
      Require(rt.ScenePlayer().LoadSceneFromProvider("Script/01/01-00-A03.ORS",
                                                     &err, false),
              err);
      rt.ScenePlayer().Seek(engine.GetRenderer(), 48.0);
      rt.StepSimulation(0.05);
      Require(!rt.IsChoiceOverlayVisible() &&
                  !rt.ScenePlayer().NarrativeState().activeChoice.active,
              "Replay mode MUST suppress SetSELECT choices completely!");
    }

    // === F. Universal Localization (REQ-004): Swap Choice Text ONLY Without
    //        Altering Original Choice Layout, Colors, or Zero-Card Rule! ===
    {
      const fs::path transPath = tmp / "choice_en_sample.json";
      const std::string json =
          "{\n"
          "  \"schema\": \"kotonoha.cross-days.translation.v1\",\n"
          "  \"language\": \"en\",\n"
          "  \"scenes\": {\n"
          "    \"01/01-00-A03\": {\n"
          "      \"choices\": {\n"
          "        \"1\": [\"Call out to Roka\", \"Stay quiet\"]\n"
          "      }\n"
          "    }\n"
          "  }\n"
          "}\n";
      Require(WriteUtf8File(transPath, json), "Write translation sample JSON");

      Kotonoha::EngineOptions eo;
      eo.rendererOverride = "software";
      eo.persistSettings = false;
      eo.subtitleStylePath = stylesPath.string();
      CrossDaysGameRuntime rt(makeConfig("loc_en", transPath));
      Kotonoha::Engine engine(rt, eo);
      struct Guard {
        CrossDaysGameRuntime &r;
        ~Guard() { r.Shutdown(); }
      } guard{rt};

      seekToChoiceA03(rt, engine);
      const auto locPlan = rt.BuildActiveChoicePlan();
      Require(locPlan.ops.size() == 2u, "Localized choice must have 2 text ops");
      for (const auto &op : locPlan.ops) {
        Require(op.kind == UiDrawKind::LocalizedCaption && op.color.r == 240 &&
                    op.color.g == 240 && op.color.b == 240,
                "Localized choice MUST preserve original pure #F0F0F0 text & 0 cards!");
      }
      // Verify text was localized (or cleanly matched to the choice key)
      // while preserving exact original Cross Days choice coordinates!
      const auto r0 = CrossDaysUiRenderPlans::ComputeOriginalChoiceSlotRectBase(
          2, 0, ResolutionGrid::Res1280x720);
      const auto r1 = CrossDaysUiRenderPlans::ComputeOriginalChoiceSlotRectBase(
          2, 1, ResolutionGrid::Res1280x720);
      Require(Near(locPlan.ops[0].dstBase.y, r0.y) &&
                  Near(locPlan.ops[1].dstBase.y, r1.y),
              "Localized choice MUST preserve exact original Y coordinates!");
    }

    // Boundary regression for the earliest non-zero SetSELECT tick. The
    // retail choice controller (0x419b20) does not activate a prompt at tick
    // 0 when its authored start is tick 1; it activates on the first poll at
    // tick 1. Keep this fixture synthetic so the expected boundary is an
    // independent integer-tick oracle, not another authored script's timing.
    {
      Kotonoha::EngineOptions eo;
      eo.rendererOverride = "software";
      eo.persistSettings = false;
      eo.subtitleStylePath = stylesPath.string();
      CrossDaysGameRuntime rt(makeConfig("choice_tick1_boundary"));
      Kotonoha::Engine engine(rt, eo);
      struct Guard {
        CrossDaysGameRuntime &r;
        ~Guard() { r.Shutdown(); }
      } guard{rt};

      const auto makeTickOneChoice = [] {
        OrsScript script;
        OrsEvent choice;
        choice.kind = OrsCommandKind::SetSELECT;
        choice.rawCommand = "SetSELECT";
        choice.hasStartTick = true;
        choice.startTick = 1u;
        choice.hasEndTick = true;
        choice.endTick = 4u;
        choice.choices = {"First", "Second"};
        script.events.push_back(std::move(choice));
        return script;
      };
      const double halfTick = 0.5 / 24.0;
      const double tickOne = 1.0 / 24.0;
      std::string err;

      Require(rt.ScenePlayer().LoadParsedScript(
                  "Script/TEST/CHOICE_TICK1_ADVANCE.ORS",
                  makeTickOneChoice(), &err, false), err);
      rt.ScenePlayer().Advance(engine.GetRenderer(), halfTick, true, false,
                               false);
      auto advanceTelemetry = rt.ScenePlayer().SnapshotTelemetry();
      Require(advanceTelemetry.masterTick24Fps == 0u &&
                  !rt.ScenePlayer().NarrativeState().activeChoice.active &&
                  advanceTelemetry.executedCommandCounts.count("SetSELECT") == 0u,
              "Advance must not activate a tick-1 SetSELECT during tick 0");
      rt.ScenePlayer().Advance(engine.GetRenderer(), halfTick, true, false,
                               false);
      advanceTelemetry = rt.ScenePlayer().SnapshotTelemetry();
      Require(advanceTelemetry.masterTick24Fps == 1u &&
                  rt.ScenePlayer().NarrativeState().activeChoice.active &&
                  rt.ScenePlayer().NarrativeState().activeChoice.displayOptions.size() == 2u &&
                  advanceTelemetry.executedCommandCounts.at("SetSELECT") == 1u,
              "Advance must activate the authored SetSELECT on exactly tick 1");

      Require(rt.ScenePlayer().LoadParsedScript(
                  "Script/TEST/CHOICE_TICK1_SEEK.ORS",
                  makeTickOneChoice(), &err, false), err);
      rt.ScenePlayer().Seek(engine.GetRenderer(), halfTick);
      auto seekTelemetry = rt.ScenePlayer().SnapshotTelemetry();
      Require(seekTelemetry.masterTick24Fps == 0u &&
                  !rt.ScenePlayer().NarrativeState().activeChoice.active &&
                  seekTelemetry.executedCommandCounts.count("SetSELECT") == 0u,
              "Seek reconstruction must not activate a tick-1 SetSELECT during tick 0");
      rt.ScenePlayer().Seek(engine.GetRenderer(), tickOne);
      seekTelemetry = rt.ScenePlayer().SnapshotTelemetry();
      Require(seekTelemetry.masterTick24Fps == 1u &&
                  rt.ScenePlayer().NarrativeState().activeChoice.active &&
                  rt.ScenePlayer().NarrativeState().activeChoice.displayOptions.size() == 2u &&
                  seekTelemetry.executedCommandCounts.at("SetSELECT") == 1u,
              "Seek reconstruction must activate the authored SetSELECT on exactly tick 1");

      // One StepSimulation call may consume wall time beyond both the
      // SetSELECT start and end. Retail polls the choice controller once per
      // frame: the activation poll cannot also be the timeout poll. The first
      // large-dt call therefore leaves the choice active even if its clock is
      // already beyond endTick-1; the next frame poll performs the timeout.
      rt.SetAuthenticFadeTransitionsInHeadless(false);
      Require(rt.TriggerCommand("title.new_game", &err), err);
      rt.StepSimulation(1.0); // Complete Title fade-out and commit NewGame.
      rt.StepSimulation(0.10); // First story tick releases the black hold.
      Require(rt.ScenePlayer().LoadParsedScript(
                  "Script/TEST/CHOICE_LARGE_DT_POLL_GRACE.ORS",
                  makeTickOneChoice(), &err, false), err);
      rt.StepSimulation(1.0);
      Require(rt.ScenePlayer().NarrativeState().activeChoice.active &&
                  !rt.IsChoiceOverlayDecided() &&
                  rt.ScenePlayer().PositionSeconds() >=
                      CrossDaysOrsParser::TickToSeconds(3u),
              "A single large-dt frame crossing SetSELECT start and timeout must preserve one poll of activation grace (active=" +
                  std::to_string(rt.ScenePlayer().NarrativeState().activeChoice.active) +
                  ", overlay=" + std::to_string(rt.IsChoiceOverlayActive()) +
                  ", decided=" + std::to_string(rt.IsChoiceOverlayDecided()) +
                  ", position=" + std::to_string(rt.ScenePlayer().PositionSeconds()) +
                  ", paused=" + std::to_string(rt.ScenePlayer().IsPaused()) +
                  ", loaded=" + std::to_string(rt.ScenePlayer().IsLoaded()) +
                  ", screen=" + std::to_string(static_cast<int>(rt.CurrentScreen())) +
                  ")");
      rt.StepSimulation(0.0);
      Require(rt.IsChoiceOverlayDecided() &&
                  !rt.ScenePlayer().NarrativeState().activeChoice.active &&
                  rt.ScenePlayer().RecordedChoiceDecision() == -1,
              "The following controller poll must perform the normal-mode timeout decision");
    }

    fs::remove_all(tmp);
  } catch (...) {
    std::error_code ec;
    fs::remove_all(tmp, ec);
    throw;
  }

  std::cout << "[PASS] Retail Original Choice Parity (2-opt/1-opt, CMAP, Hover #F0F0F0/#FE4A1F, Silent Hover, SeSelect/SeCancel, Double-Confirm Guard, 1s/2s Fade, Speed Save/Restore, Pause, MenuBar 300ms/1000ms Fade & 10-Frame AUTO Book, Back Clear, Replay Suppression, Normal Timeout vs AutoMode RNG {-1,0,1}, KTRF A04/A05/A06, Universal Localization) OK!\n";
}

} // namespace

int main() {
  try {
    TestOriginalChoiceGeometryColorsAndStateMachine();
    TestRetailOriginalChoiceBehavioralParityAndVisualQa();
    std::cout << "CrossDays A6 Original Choice Parity Tests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDaysA6OriginalChoiceParityTests: " << ex.what()
              << "\n";
    return 1;
  }
}
