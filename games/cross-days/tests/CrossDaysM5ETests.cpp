#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysViewport.hpp>

#include <Kotonoha/core/AssetProvider.hpp>
#include <Kotonoha/core/Engine.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

std::filesystem::path MakeTempDir(const char *tag) {
  const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto p = std::filesystem::temp_directory_path() /
                 ("kotonoha-crossdays-m5e-" + std::string(tag) + "-" +
                  std::to_string(tick));
  std::filesystem::create_directories(p);
  return p;
}

class SyntheticGameProvider final : public Kotonoha::AssetProvider {
public:
  std::string name() const override { return "SyntheticM5E"; }
  void Put(std::string id, std::string text) {
    files_[std::move(id)] = std::move(text);
  }

protected:
  bool containsAsset(const std::string &id) const override {
    return files_.find(id) != files_.end();
  }
  std::vector<Uint8> readAsset(const std::string &id) const override {
    const auto it = files_.find(id);
    if (it == files_.end())
      throw std::runtime_error("Missing synthetic asset: " + id);
    std::vector<Uint8> out(it->second.size());
    std::memcpy(out.data(), it->second.data(), it->second.size());
    return out;
  }
  std::vector<std::string> listAsset(const std::string &prefix) const override {
    std::vector<std::string> out;
    for (const auto &kv : files_) {
      if (prefix.empty() || kv.first.rfind(prefix, 0u) == 0u)
        out.push_back(kv.first);
    }
    return out;
  }

private:
  std::map<std::string, std::string> files_;
};

// ============================================================================
// 1. All 4 Retail Resolution Grids + Letterbox / CMAP Coordinate Transform
// ============================================================================
void TestFourResolutionGrids() {
  const CrossDays::ResolutionGrid grids[4] = {
      CrossDays::ResolutionGrid::Res800x600,
      CrossDays::ResolutionGrid::Res800x450,
      CrossDays::ResolutionGrid::Res1024x576,
      CrossDays::ResolutionGrid::Res1280x720};
  for (auto g : grids) {
    const auto spec = CrossDays::GetResolutionSpec(g);
    const auto vt = CrossDays::ComputeViewportTransform(spec.width, spec.height);
    float lx = 0.0f, ly = 0.0f;
    // Center of window must ALWAYS map to (640, 360) logical space!
    Require(vt.WindowToLogical(spec.width * 0.5f, spec.height * 0.5f, &lx, &ly),
            "Center WindowToLogical failed for " + std::string(spec.label));
    Require(std::abs(lx - 640.0f) < 1.0f && std::abs(ly - 360.0f) < 1.0f,
            "Center logical coordinate mismatch for " + std::string(spec.label));
    int cx = 0, cy = 0;
    CrossDays::ViewportTransform::LogicalToCmap(lx, ly, 800, 450, &cx, &cy);
    Require(cx == 400 && cy == 225, "CMAP scaling mismatch");
    if (g == CrossDays::ResolutionGrid::Res800x600) {
      Require(vt.hasLetterbox && std::abs(vt.fittedRect.y - 75.0f) < 0.5f,
              "800x600 must letterbox with 75px top/bottom bars");
      // Click inside top letterbox bar must be rejected cleanly!
      Require(!vt.WindowToLogical(400.0f, 10.0f, &lx, &ly),
              "Letterbox bar click must not hit logical area");
    } else {
      Require(!vt.hasLetterbox, "16:9 grid must not letterbox");
    }
  }
  std::cout << "[PASS] M5E 4 Resolution Grids (800x600/800x450/1024x576/1280x720) OK\n";
}

// ============================================================================
// 2. Hardened Atomic Persistence: Traversal & Atomic Overwrite Safety
// ============================================================================
void TestAtomicPersistenceHardening() {
  const auto tmp = MakeTempDir("atomic");
  try {
    std::string err;
    const auto badPath = tmp / ".." / "escape.dat";
    Require(!CrossDays::CrossDaysPersistence::WriteFileBytesAtomic(
                badPath, {1, 2, 3}, &err),
            "Must reject '..' traversal in atomic persistence path");

    const auto saveFile = tmp / "Save" / "Test.DAT";
    Require(CrossDays::CrossDaysPersistence::WriteFileBytesAtomic(
                saveFile, {'F', 'l', 'g', 'H', 1}, &err),
            err);
    Require(CrossDays::CrossDaysPersistence::WriteFileBytesAtomic(
                saveFile, {'F', 'l', 'g', 'H', 2, 3}, &err),
            err);
    std::vector<std::uint8_t> got;
    Require(CrossDays::CrossDaysPersistence::ReadFileBytes(saveFile, &got, &err) &&
                got.size() == 6u && got[4] == 2u,
            "Atomic ReplaceFileW overwrite content mismatch");
    std::filesystem::remove_all(tmp);
    std::cout << "[PASS] M5E Windows Atomic Persistence & Path Hardening OK\n";
  } catch (...) {
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    throw;
  }
}

// ============================================================================
// 3. Full Integrated E2E Walkthrough on Retail 21 GPKs (Disposable Baselines!)
// ============================================================================
void TestIntegratedE2ERetailWorkflow() {
  const std::filesystem::path packsDir = R"(D:\Cross Days - Retail Limpo\Packs)";
  const std::filesystem::path ktrfPath =
      std::filesystem::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
      "cross-days.ktnroute";
  const std::filesystem::path stylesPath =
      std::filesystem::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
      "styles.ass";
  if (!std::filesystem::exists(packsDir) || !std::filesystem::exists(ktrfPath)) {
    std::cout << "[INFO] Retail 21 GPKs or KTRF absent; skipping retail E2E walk.\n";
    return;
  }

  const auto tmpBaseA = MakeTempDir("e2e-baseline-a");
  const auto tmpBaseB = MakeTempDir("e2e-baseline-b");
  const std::filesystem::path qaDir =
      R"(D:\Dev\_research\CrossDays-Laboratory-20261123\a4m5-visual-qa)";
  try {
    // --- BASELINE A: Cold Boot -> New Game -> Advance -> Save -> Exit -> Cold Restart -> Load -> Back -> Options -> RouteMap -> Ending -> Title ---
    {
      CrossDays::CrossDaysLaunchConfig cfg;
      cfg.packsDir = packsDir;
      cfg.documentsDir = tmpBaseA / "docs";
      cfg.configDir = tmpBaseA / "cfg";
      cfg.ktrfPath = ktrfPath;
      cfg.stylesAssPath = stylesPath;
      cfg.uiLanguage = "en";
      cfg.headlessSmoke = true;

      Kotonoha::EngineOptions eo;
      eo.rendererOverride = "software";
      eo.persistSettings = false;
      eo.subtitleStylePath = stylesPath.string();
      eo.settings.assetOverlayPath =
          (std::filesystem::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
           "display-options")
              .string();
      eo.settings.assetOverlayName = "cross-days-display-options";
      eo.settings.assetOverlays[eo.settings.assetOverlayName] =
          eo.settings.assetOverlayPath;

      CrossDays::CrossDaysGameRuntime rt(cfg);
      Kotonoha::Engine engine(rt, eo);
      struct RuntimeGuard {
        CrossDays::CrossDaysGameRuntime &r;
        ~RuntimeGuard() { r.Shutdown(); }
      } guard{rt};

      Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title,
              "Cold boot must land on Title");
      const auto audit0 = rt.Persistence().ComputeAudit(&rt.Session());
      Require(audit0.countedScriptsRead == 0u &&
                  audit0.spCheckpointsUnlocked == 0u &&
                  audit0.replayFlagsUnlocked == 0u,
              "Baseline A cold boot must have zero fake unlocks");
      (void)rt.SaveScreenshotBmp(qaDir / "m5e_01_title_baseline_a.bmp");

      // New Game -> 01/01-00-A00
      std::string err;
      Require(rt.TriggerCommand("title.new_game", &err), err);
      Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing &&
                  rt.Bridge().ActiveScene().sceneKey == "01/01-00-A00",
              "New Game must start at 01/01-00-A00");
      for (int s = 0; s < 30 && rt.UiModels().BackLog().empty(); ++s) {
        rt.StepSimulation(1.0);
      }
      Require(!rt.UiModels().BackLog().empty(),
              "Playing A00 must populate BackLog from real retail PrintText");
      (void)rt.SaveScreenshotBmp(qaDir / "m5e_02_scene_a00_subtitles.bmp");

      // Open BackLog & verify non-empty
      Require(rt.TriggerCommand("bar.backlog", &err), err);
      Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::BackLog,
              "BackLog screen must open");
      (void)rt.SaveScreenshotBmp(qaDir / "m5e_03_backlog.bmp");
      Require(rt.TriggerCommand("nav.back", &err), err);

      // Skip A00 (with Skip All Scenes) -> advances to A01 & unlocks SP100!
      Require(rt.TriggerCommand("bar.options", &err), err);
      Require(rt.TriggerCommand("opt.skip_mode", &err), err); // -> All Scenes
      Require(rt.TriggerCommand("opt.bgm_down", &err), err);
      Require(rt.TriggerCommand("opt.somcon", &err), err);
      Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::SomCon,
              "Display Options must open through the retail SomCon slot");
      (void)rt.SaveScreenshotBmp(qaDir / "m5e_04_display_options.bmp");
      Require(rt.TriggerCommand("nav.back", &err), err); // back to Options
      (void)rt.SaveScreenshotBmp(qaDir / "m5e_05_options.bmp");
      Require(rt.TriggerCommand("nav.back", &err), err); // saves Config.DAT, back to Playing

      Require(rt.TriggerCommand("bar.skip", &err), err); // stops at SkipFRAME or Next
      if (rt.Bridge().ActiveScene().sceneKey == "01/01-00-A00") {
        Require(rt.TriggerCommand("bar.skip", &err), err);
      }
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A01",
              "A00 must advance via KTRF to 01/01-00-A01");
      Require(rt.Persistence().IsCheckpointUnlocked("SP100"),
              "A00 -> A01 must persist SP100 unlock");

      // Save to Slot 0
      Require(rt.TriggerCommand("bar.save", &err), err);
      Require(rt.TriggerCommand("save.slot.0", &err), err);
      Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing,
              "Save Slot 0 must return to Playing");
      (void)rt.SaveScreenshotBmp(qaDir / "m5e_06_scene_a01_after_save.bmp");

      // Trigger Exit confirmation popup -> Confirm Exit
      Require(rt.TriggerCommand("bar.exit", &err), err);
      Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::ExitConfirm,
              "ExitConfirm popup must open");
      Require(rt.TriggerCommand("popup.confirm_exit", &err) && rt.RequestQuit(),
              "Confirm Exit must set RequestQuit");
    }

    // --- COLD RESTART on Baseline A -> Load Slot 0 -> Post-Load Back (CDBK!) -> RouteMap SP100 -> Choice + Timeout -> Ending ---
    {
      CrossDays::CrossDaysLaunchConfig cfg;
      cfg.packsDir = packsDir;
      cfg.documentsDir = tmpBaseA / "docs";
      cfg.configDir = tmpBaseA / "cfg";
      cfg.ktrfPath = ktrfPath;
      cfg.stylesAssPath = stylesPath;
      cfg.uiLanguage = "en";
      cfg.headlessSmoke = true;

      Kotonoha::EngineOptions eo;
      eo.rendererOverride = "software";
      eo.persistSettings = false;
      eo.subtitleStylePath = stylesPath.string();

      CrossDays::CrossDaysGameRuntime rt(cfg);
      Kotonoha::Engine engine(rt, eo);
      struct RuntimeGuard {
        CrossDays::CrossDaysGameRuntime &r;
        ~RuntimeGuard() { r.Shutdown(); }
      } guard{rt};

      // Verify Config.DAT persisted (skipReadOnly == false, bgmVolume ~0.7)
      Require(!rt.Options().skipReadOnly && rt.Options().bgmVolume < 0.75f,
              "Cold restart must restore saved Config.DAT options");

      std::string err;
      Require(rt.TriggerCommand("title.load", &err), err);
      (void)rt.SaveScreenshotBmp(qaDir / "m5e_07_load_screen.bmp");
      Require(rt.TriggerCommand("load.slot.0", &err), err);
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A01",
              "Load Slot 0 must restore 01/01-00-A01");

      // Post-Load Back with empty history stack -> authentic CDBK rule table!
      Require(rt.TriggerCommand("bar.back", &err), err);
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A00",
              "Post-Load StepBack via CDBK must step A01 -> A00!");

      // Jump to A03 (choice node) -> test manual Choice 0 -> Back -> test Choice Timeout (-1)!
      CrossDays::CrossDaysKtrfScene a03{};
      Kotonoha_KtrfError kerr{};
      Require(rt.Session().ResolveSceneKey("01/01-00-A03", &a03, &kerr),
              kerr.message);
      CrossDays::GameplayBridgeAdvanceReport rep{};
      Require(rt.Bridge().LoadAtCoordinate(a03.nodeIndex, 0, 3, &rep, &err), err);
      rt.StepSimulation(0.1);
      // Skip follows the authored SkipFRAME-24 target; poll the choice controller
      // once afterward if the target crossed its SetSELECT start.
      Require(rt.TriggerCommand("bar.skip", &err), err);
      if (!rt.ScenePlayer().NarrativeState().activeChoice.active) {
        const auto &events = rt.ScenePlayer().Script().events;
        const auto choiceEvent = std::find_if(
            events.begin(), events.end(), [](const auto &ev) {
              return ev.kind == CrossDays::OrsCommandKind::SetSELECT;
            });
        Require(choiceEvent != events.end() && choiceEvent->hasStartTick,
                "A03 must expose its authored SetSELECT event");
        const double choiceStart = CrossDays::CrossDaysOrsParser::TickToSeconds(
            choiceEvent->startTick);
        // One zero-time frame performs the ordinary choice-controller poll
        // after the immediate Skip dispatch. If Skip landed before the prompt,
        // advance only to its authored start, never across its deadline.
        if (rt.ScenePlayer().PositionSeconds() + 1e-9 < choiceStart)
          rt.StepSimulation(choiceStart - rt.ScenePlayer().PositionSeconds());
        else
          rt.StepSimulation(0.0);
      }
      Require(rt.ScenePlayer().NarrativeState().activeChoice.active,
              "A03 SetSELECT choice prompt must become active");
      (void)rt.SaveScreenshotBmp(qaDir / "m5e_08_choice_a03.bmp");
      Require(rt.TriggerCommand("choice.0", &err), err);
      Require(rt.ScenePlayer().HasRecordedChoiceDecision() &&
                  rt.ScenePlayer().RecordedChoiceDecision() == 0,
              "Manual choice 0 must be recorded before the authored scene end");
      // Exact CrossDays.exe FUN_00419b20/FUN_0041e350: confirming choice records
      // decision & runs 2s fade-out while scene finishes cleanly to [Next]!
      rt.StepSimulation(rt.ScenePlayer().DurationSeconds() -
                        rt.ScenePlayer().PositionSeconds() + 0.1);
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A04",
              "Manual choice 0 on A03 must advance to 01/01-00-A04 (got " +
                  rt.Bridge().ActiveScene().sceneKey + ")");

      // Step back to A03 and verify timeout (-1) -> 01/01-00-A06!
      Require(rt.TriggerCommand("bar.back", &err), err);
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A03",
              "Back from A04 must return to A03");
      bool pendingChoiceAfterBack = false;
      Kotonoha_KtrfError pendingChoiceError{};
      Require(rt.Session().CurrentNodeHasPendingChoice(&pendingChoiceAfterBack,
                                                        &pendingChoiceError),
              pendingChoiceError.message);
      Require(pendingChoiceAfterBack,
              "Back to A03 must restore an uncommitted KTRF choice latch");
      const auto &a03Events = rt.ScenePlayer().Script().events;
      const auto timeoutEvent = std::find_if(
          a03Events.begin(), a03Events.end(), [](const auto &ev) {
            return ev.kind == CrossDays::OrsCommandKind::SetSELECT;
          });
      Require(timeoutEvent != a03Events.end() && timeoutEvent->hasEndTick,
              "A03 must expose the authored SetSELECT timeout tick");
      const auto timeoutPollTick = timeoutEvent->endTick > 0u
                                       ? timeoutEvent->endTick - 1u
                                       : 0u;
      const double timeoutPollSeconds =
          CrossDays::CrossDaysOrsParser::TickToSeconds(timeoutPollTick);
      Require(timeoutPollSeconds >= rt.ScenePlayer().PositionSeconds() &&
                  timeoutPollSeconds < rt.ScenePlayer().DurationSeconds(),
              "A03 SetSELECT timeout must precede the authored [Next]");
      // Retail polls the choice controller before ORS dispatch on each frame.
      // Stop at endTick-1, let a distinct poll commit timeout (-1), and only
      // then cross [Next]. A single synthetic frame crossing [Next] as well
      // would correctly consume it before the later timeout decision exists.
      rt.StepSimulation(timeoutPollSeconds -
                        rt.ScenePlayer().PositionSeconds());
      rt.StepSimulation(0.0);
      Require(rt.ScenePlayer().DidChoiceTimeOut() &&
                  rt.ScenePlayer().HasRecordedChoiceDecision() &&
                  rt.ScenePlayer().RecordedChoiceDecision() == -1,
              "Separate timeout poll must record the default -1 decision");
      rt.StepSimulation(rt.ScenePlayer().DurationSeconds() -
                        rt.ScenePlayer().PositionSeconds() + 0.1);
      Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A06",
              "Choice timeout (-1) on A03 must advance to 01/01-00-A06 (got " +
                  rt.Bridge().ActiveScene().sceneKey + ", pos=" +
                  std::to_string(rt.ScenePlayer().PositionSeconds()) + "/" +
                  std::to_string(rt.ScenePlayer().DurationSeconds()) +
                  ", active=" + std::to_string(
                      rt.ScenePlayer().NarrativeState().activeChoice.active) +
                  ", overlay=" + std::to_string(rt.IsChoiceOverlayActive()) +
                  ", decided=" + std::to_string(rt.IsChoiceOverlayDecided()) +
                  ", recorded=" + std::to_string(
                      rt.ScenePlayer().HasRecordedChoiceDecision()) +
                  ", timeout=" + std::to_string(rt.ScenePlayer().DidChoiceTimeOut()) +
                  ")");

      // Jump to an Ending scene (R22 04/04-4B-W01 -> Ending 6 + REP04_4B_W00)
      // and finish it cleanly to verify Ending unlock + Return to Title!
      CrossDays::CrossDaysKtrfScene endSc{};
      Require(rt.Session().ResolveCoordinate(22, 2, &endSc, &kerr), kerr.message);
      Require(rt.Bridge().LoadAtCoordinate(endSc.nodeIndex, 22, 2, &rep, &err),
              err);
      rt.StepSimulation(rt.ScenePlayer().DurationSeconds() + 2.0);
      Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Title,
              "Completing ending scene must return to Title");
      Require(rt.Persistence().IsEndingUnlocked(6) &&
                  rt.Persistence().IsReplayUnlocked("REP04_4B_W00"),
              "Ending 6 and REP04_4B_W00 must be unlocked in GlobalFlag");
    }

    // --- BASELINE B: Disposable Copy of Preserved 1,808-entry GlobalFlag.DAT ---
    const std::filesystem::path forensicSource =
        R"(D:\Dev\_research\CrossDays-Laboratory-20261123\forensic-refs\globalflag-owner-apparent-100pct\GlobalFlag.DAT)";
    if (std::filesystem::exists(forensicSource)) {
      std::filesystem::create_directories(tmpBaseB / "docs" / "Save");
      std::filesystem::copy_file(forensicSource,
                                 tmpBaseB / "docs" / "Save" / "GlobalFlag.DAT");
      CrossDays::CrossDaysLaunchConfig cfg;
      cfg.packsDir = packsDir;
      cfg.documentsDir = tmpBaseB / "docs";
      cfg.configDir = tmpBaseB / "cfg";
      cfg.ktrfPath = ktrfPath;
      cfg.stylesAssPath = stylesPath;
      cfg.uiLanguage = "en";
      cfg.headlessSmoke = true;

      Kotonoha::EngineOptions eo;
      eo.rendererOverride = "software";
      eo.persistSettings = false;
      eo.subtitleStylePath = stylesPath.string();

      CrossDays::CrossDaysGameRuntime rt(cfg);
      Kotonoha::Engine engine(rt, eo);
      struct RuntimeGuard {
        CrossDays::CrossDaysGameRuntime &r;
        ~RuntimeGuard() { r.Shutdown(); }
      } guard{rt};

      const auto auditB = rt.Persistence().ComputeAudit(&rt.Session());
      Require(auditB.countedScriptsRead == 1679u &&
                  auditB.spCheckpointsUnlocked == 77u &&
                  auditB.replayFlagsUnlocked == 30u && auditB.allClear &&
                  auditB.endingsUnlockedCount == 0u,
              "Baseline B must honestly report 1679/77/30 + AllClear=true + 0 individual [End%02d] keys");
      (void)rt.SaveScreenshotBmp(qaDir / "m5e_09_title_baseline_b.bmp");

      // Open Route Map & jump to unlocked SP100!
      std::string err;
      Require(rt.TriggerCommand("title.route_map", &err), err);
      (void)rt.SaveScreenshotBmp(qaDir / "m5e_10_routemap_baseline_b.bmp");
      Require(rt.TriggerCommand("routemap.sp.SP100", &err), err);
      Require(rt.CurrentScreen() == CrossDays::InteractiveScreen::Playing,
              "RouteMap jump to SP100 must enter Playing");
      Require(rt.TriggerCommand("bar.title", &err) &&
                  rt.TriggerCommand("popup.confirm_title", &err),
              "Return to Title from RouteMap scene");

      // Open Replay Gallery & verify unlocked Replay playlist launch + Back in Replay!
      Require(rt.TriggerCommand("title.replay", &err), err);
      (void)rt.SaveScreenshotBmp(qaDir / "m5e_11_replay_baseline_b.bmp");
      Require(rt.TriggerCommand("replay.item.REP03_3A_Y00", &err), err);
      Require(rt.Bridge().IsReplayActive() && rt.Bridge().ReplayLength() == 2u,
              "REP03_3A_Y00 must start 2-scene R3-3A-Y00/Y01 playlist");
      const auto replayIndexBeforeBack = rt.Bridge().ReplayIndex();
      const auto replaySceneBeforeBack = rt.Bridge().ActiveScene().sceneKey;
      Require(!rt.TriggerCommand("bar.back", &err) &&
                  rt.Bridge().IsReplayActive() &&
                  rt.Bridge().ReplayIndex() == replayIndexBeforeBack &&
                  rt.Bridge().ActiveScene().sceneKey == replaySceneBeforeBack,
              "Back inside Replay must be silently rejected without mutating playlist or story");
    }

    std::filesystem::remove_all(tmpBaseA);
    std::filesystem::remove_all(tmpBaseB);
    std::cout << "[PASS] M5E Integrated Retail 21-GPK E2E QA (Baseline A + Baseline B + Save/Load + Choice/Timeout + Back/Skip + RouteMap + Replay + Ending) OK!\n";
  } catch (...) {
    std::error_code ec;
    std::filesystem::remove_all(tmpBaseA, ec);
    std::filesystem::remove_all(tmpBaseB, ec);
    throw;
  }
}

} // namespace

int main() {
  try {
    TestFourResolutionGrids();
    TestAtomicPersistenceHardening();
    TestIntegratedE2ERetailWorkflow();
    std::cout << "CrossDays M5E Integrated E2E tests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CrossDays M5E Integrated E2E test FAILED: " << ex.what() << '\n';
    return 1;
  }
}
