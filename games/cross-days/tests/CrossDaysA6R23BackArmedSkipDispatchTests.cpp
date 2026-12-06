#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>

#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/Runtime.hpp>

#include <SDL3/SDL.h>

#include <cmath>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace fs = std::filesystem;

void Require(bool condition, const std::string &message) {
  if (!condition)
    throw std::runtime_error(message);
}

CrossDays::OrsScript Parse(const std::string &text) {
  CrossDays::OrsScript script;
  CrossDays::OrsParseError error;
  Require(CrossDays::CrossDaysOrsParser::ParseUtf8(text, &script, &error),
          "Synthetic ORS parse failed at line " +
              std::to_string(error.lineNumber) + " (status " +
              std::to_string(static_cast<int>(error.status)) + "): " +
              error.message);
  return script;
}

std::size_t Count(const CrossDays::CrossDaysScenePlayer &player,
                  const char *command) {
  const auto telemetry = player.SnapshotTelemetry();
  const auto it = telemetry.executedCommandCounts.find(command);
  return it == telemetry.executedCommandCounts.end() ? 0u : it->second;
}

void Run() {
  const fs::path packsDir(R"(D:\Cross Days - Retail Limpo\Packs)");
  const fs::path sourceDir(CROSS_DAYS_SOURCE_DIR);
  if (!fs::exists(packsDir / "Script.GPK") ||
      !fs::exists(packsDir / "System.GPK")) {
    std::cout << "[SKIP] Cross Days retail Packs unavailable\n";
    return;
  }

  const auto temp = fs::temp_directory_path() /
                    ("cross-days-a6r23-skip-" +
                     std::to_string(SDL_GetPerformanceCounter()));
  CrossDays::CrossDaysLaunchConfig config;
  config.packsDir = packsDir;
  config.documentsDir = temp / "documents";
  config.configDir = temp / "config";
  config.ktrfPath = sourceDir / "game-assets" / "cross-days.ktnroute";
  config.stylesAssPath = sourceDir / "game-assets" / "styles.ass";
  config.headlessSmoke = true;
  config.skipIntro = true;

  Kotonoha::EngineOptions options;
  options.rendererOverride = "software";
  options.persistSettings = false;
  options.subtitleStylePath = config.stylesAssPath.string();
  CrossDays::CrossDaysGameRuntime runtime(config);
  Kotonoha::Engine engine(runtime, options);
  struct RuntimeGuard {
    CrossDays::CrossDaysGameRuntime &runtime;
    fs::path temp;
    ~RuntimeGuard() {
      runtime.Shutdown();
      std::error_code ec;
      fs::remove_all(temp, ec);
    }
  } guard{runtime, temp};

  std::string error;
  Require(runtime.TriggerCommand("title.new_game", &error), error);

  const std::string delayedOrs =
      "[PrintText]=\"00:01:00, Yuu, before skip, 00:01:00\";\n"
      "[EndRoll]=\"00:02:00, 00:04:00\";\n"
      "[MoveSom]=\"00:03:00, 0, 00:04:00\";\n"
      "[PrintText]=\"00:04:00, Yuu, exact end tick, 00:04:00\";\n";
  Require(runtime.ScenePlayer().LoadParsedScript(
              "Script/TEST/A6R23_BACK_ARMED_DELAY.ORS", Parse(delayedOrs),
              &error, false),
          error);
  runtime.ScenePlayer().SetCurrentSceneAlreadyRead(false);
  Require(runtime.ScenePlayer().RequestSkip(engine.GetRenderer(), true),
          "Back-armed Skip should reach the scene end");
  Require(std::abs(runtime.ScenePlayer().SnapshotTelemetry().positionSeconds -
                   4.0) < 1e-6,
          "Back-armed Skip must advance the narrative clock to endTick");
  Require(runtime.ScenePlayer().NarrativeState().currentTick == 96u,
          "Back-armed Skip must publish the integer story tick");
  Require(Count(runtime.ScenePlayer(), "PrintText") == 0u &&
              Count(runtime.ScenePlayer(), "EndRoll") == 0u &&
              Count(runtime.ScenePlayer(), "MoveSom") == 0u,
          "Back-armed Skip must not dispatch media events in its own call");

  // No [Next] is present, so the old scene remains active. The first ordinary
  // update at the same tick must dispatch every due media event exactly once,
  // including an event authored exactly at endTick.
  runtime.ScenePlayer().Advance(engine.GetRenderer(), 0.0, true, true, false);
  Require(Count(runtime.ScenePlayer(), "PrintText") == 2u &&
              Count(runtime.ScenePlayer(), "EndRoll") == 1u &&
              Count(runtime.ScenePlayer(), "MoveSom") == 1u,
          "The next ordinary update must dispatch deferred events at/before endTick");
  runtime.ScenePlayer().Advance(engine.GetRenderer(), 0.0, true, true, false);
  Require(Count(runtime.ScenePlayer(), "PrintText") == 2u &&
              Count(runtime.ScenePlayer(), "EndRoll") == 1u &&
              Count(runtime.ScenePlayer(), "MoveSom") == 1u,
          "Deferred events must not dispatch twice");

  const std::string nextAtEndOrs =
      "[PrintText]=\"00:01:00, Yuu, deferred past armed Next, 00:01:00\";\n"
      "[EndRoll]=\"00:02:00, 00:04:00\";\n"
      "[Next]=\"00:04:00\";\n";
  Require(runtime.ScenePlayer().LoadParsedScript(
              "Script/TEST/A6R23_BACK_ARMED_NEXT.ORS", Parse(nextAtEndOrs),
              &error, false),
          error);
  runtime.ScenePlayer().SetCurrentSceneAlreadyRead(false);
  Require(runtime.ScenePlayer().RequestSkip(engine.GetRenderer(), true),
          "Back-armed Skip with Next at endTick should complete");
  Require(Count(runtime.ScenePlayer(), "Next") == 0u,
          "Back-armed control dispatch must consume [Next] without selecting NextScript");
  Require(Count(runtime.ScenePlayer(), "PrintText") == 0u &&
              Count(runtime.ScenePlayer(), "EndRoll") == 0u,
          "Media events must remain pending during the Back-armed Skip call");
  Require(!runtime.ScenePlayer().IsFinished(),
          "Back-armed [Next] must not establish a next-scene transition");
  runtime.ScenePlayer().Advance(engine.GetRenderer(), 0.0, true, true, false);
  Require(Count(runtime.ScenePlayer(), "PrintText") == 1u &&
              Count(runtime.ScenePlayer(), "EndRoll") == 1u,
          "The next ordinary media pass must dispatch events deferred across Back-armed [Next]");
  runtime.ScenePlayer().Advance(engine.GetRenderer(), 0.0, true, true, false);
  Require(Count(runtime.ScenePlayer(), "PrintText") == 1u &&
              Count(runtime.ScenePlayer(), "EndRoll") == 1u &&
              Count(runtime.ScenePlayer(), "Next") == 0u,
          "Deferred media events must execute once and consumed [Next] must not repeat");

  // Retail has two cursors over the same records (+0x324 control,
  // +0x328 media). A one-field [Next] encountered with an undecided SetSELECT
  // exits 0x421520 without advancing +0x324, even when Back is armed. The
  // independent media cursor is still pending because param=0 omits 0x4209c0.
  const std::string backArmedChoiceOrs =
      "[SetSELECT]=\"00:04:00, left, right, 00:08:00\";\n"
      "[Next]=\"00:04:00\";\n"
      "[PrintText]=\"00:04:00, Yuu, deferred behind modal Next, 00:04:00\";\n"
      "[EndRoll]=\"00:04:00, 00:08:00\";\n"
      "[MoveSom]=\"00:04:00, 1, 00:08:00\";\n";
  Require(runtime.ScenePlayer().LoadParsedScript(
              "Script/TEST/A6R23_BACK_ARMED_CHOICE_NEXT.ORS",
              Parse(backArmedChoiceOrs), &error, false), error);
  runtime.ScenePlayer().SetCurrentSceneAlreadyRead(false);
  Require(runtime.ScenePlayer().RequestSkip(engine.GetRenderer(), true),
          "Back-armed Skip must reach the choice/Next boundary");
  Require(runtime.ScenePlayer().NarrativeState().activeChoice.active &&
              !runtime.ScenePlayer().HasRecordedChoiceDecision() &&
              Count(runtime.ScenePlayer(), "Next") == 0u &&
              Count(runtime.ScenePlayer(), "PrintText") == 0u &&
              Count(runtime.ScenePlayer(), "EndRoll") == 0u &&
              Count(runtime.ScenePlayer(), "MoveSom") == 0u &&
              !runtime.ScenePlayer().IsFinished(),
          "Undecided [Next] must park control cursor before Back-arm handling and leave media pending");
  Require(runtime.ScenePlayer().RecordChoiceDecision(0),
          "Synthetic modal choice must be able to commit before Back-arm retry");
  (void)runtime.ScenePlayer().Advance(engine.GetRenderer(), 0.0, true, false,
                                      false, true,
                                      CrossDays::CrossDaysScenePlayer::kNoSuperSkipChoiceOverride,
                                      false, false, true);
  Require(Count(runtime.ScenePlayer(), "Next") == 0u &&
              !runtime.ScenePlayer().IsFinished() &&
              Count(runtime.ScenePlayer(), "PrintText") == 0u &&
              Count(runtime.ScenePlayer(), "EndRoll") == 0u &&
              Count(runtime.ScenePlayer(), "MoveSom") == 0u,
          "Once decision-valid, Back arm must consume Next without transition and still defer media");
  (void)runtime.ScenePlayer().Advance(engine.GetRenderer(), 0.0, true, false,
                                      false, true,
                                      CrossDays::CrossDaysScenePlayer::kNoSuperSkipChoiceOverride,
                                      true, true, false);
  Require(Count(runtime.ScenePlayer(), "Next") == 0u &&
              Count(runtime.ScenePlayer(), "PrintText") == 1u &&
              Count(runtime.ScenePlayer(), "EndRoll") == 1u &&
              Count(runtime.ScenePlayer(), "MoveSom") == 1u &&
              !runtime.ScenePlayer().IsFinished(),
          "Independent media cursor must dispatch deferred records once after Back-arm Next suppression");

  // Same-tick Next-before-SetSELECT: 0x419b20 polls the preloaded choice
  // controller before 0x421520 walks the control records. Therefore the
  // choice is active before the earlier [Next] reaches the parked cursor.
  const std::string nextBeforeChoiceOrs =
      "[Next]=\"00:04:00\";\n"
      "[SetSELECT]=\"00:04:00, left, right, 00:08:00\";\n"
      "[Exit]=\"00:05:00\";\n"
      "[PrintText]=\"00:04:00, Yuu, media pass independent of pending Next, 00:04:00\";\n";
  Require(runtime.ScenePlayer().LoadParsedScript(
              "Script/TEST/A6R23_NEXT_BEFORE_CHOICE.ORS",
              Parse(nextBeforeChoiceOrs), &error, false), error);
  runtime.ScenePlayer().SetCurrentSceneAlreadyRead(false);
  (void)runtime.ScenePlayer().Advance(engine.GetRenderer(), 8.0, true, false,
                                      false, true,
                                      CrossDays::CrossDaysScenePlayer::kNoSuperSkipChoiceOverride,
                                      true, true, false);
  Require(runtime.ScenePlayer().NarrativeState().activeChoice.active &&
              Count(runtime.ScenePlayer(), "Next") == 0u &&
              Count(runtime.ScenePlayer(), "Exit") == 0u &&
              Count(runtime.ScenePlayer(), "PrintText") == 1u &&
              !runtime.ScenePlayer().IsFinished(),
          "Same-tick Next-before-SetSELECT must park later control records while media cursor proceeds");
  Require(runtime.ScenePlayer().RecordChoiceDecision(0),
          "Same-tick choice fixture must accept a deterministic decision");
  (void)runtime.ScenePlayer().Advance(engine.GetRenderer(), 0.0, true, false,
                                      false, true,
                                      CrossDays::CrossDaysScenePlayer::kNoSuperSkipChoiceOverride,
                                      true, true, false);
  Require(Count(runtime.ScenePlayer(), "Next") == 1u &&
              Count(runtime.ScenePlayer(), "Exit") == 1u &&
              Count(runtime.ScenePlayer(), "PrintText") == 1u &&
              runtime.ScenePlayer().IsFinished(),
          "After decision-valid, control cursor must resume at Next then process later Exit without replaying media");

  // Exit has no +0x3b8 decision-valid early-return branch in 0x421520.
  const std::string exitDuringChoiceOrs =
      "[SetSELECT]=\"00:04:00, left, right, 00:08:00\";\n"
      "[Exit]=\"00:04:00\";\n"
      "[PrintText]=\"00:04:00, Yuu, exit control still dispatches, 00:04:00\";\n";
  Require(runtime.ScenePlayer().LoadParsedScript(
              "Script/TEST/A6R23_EXIT_DURING_CHOICE.ORS",
              Parse(exitDuringChoiceOrs), &error, false), error);
  (void)runtime.ScenePlayer().Advance(engine.GetRenderer(), 8.0, true, false,
                                      false, true,
                                      CrossDays::CrossDaysScenePlayer::kNoSuperSkipChoiceOverride,
                                      true, true, false);
  Require(runtime.ScenePlayer().NarrativeState().activeChoice.active &&
              Count(runtime.ScenePlayer(), "Exit") == 1u &&
              Count(runtime.ScenePlayer(), "PrintText") == 1u &&
              runtime.ScenePlayer().Transition().kind ==
                  CrossDays::SceneTransitionKind::ExitToTitle,
          "[Exit] must not inherit the one-field [Next] decision-valid gate");

  const std::string normalOrs =
      "[PrintText]=\"00:01:00, Yuu, normal skip, 00:01:00\";\n"
      "[EndRoll]=\"00:02:00, 00:04:00\";\n"
      "[Next]=\"00:04:00\";\n";
  Require(runtime.ScenePlayer().LoadParsedScript(
              "Script/TEST/A6R23_NORMAL_SKIP.ORS", Parse(normalOrs), &error,
              false),
          error);
  runtime.ScenePlayer().SetCurrentSceneAlreadyRead(false);
  Require(runtime.ScenePlayer().RequestSkip(engine.GetRenderer(), false),
          "Normal Skip should reach the scene end");
  Require(Count(runtime.ScenePlayer(), "PrintText") == 1u &&
              Count(runtime.ScenePlayer(), "EndRoll") == 1u,
          "Normal Skip without Back armed must preserve immediate media dispatch");
  Require(Count(runtime.ScenePlayer(), "Next") == 1u &&
              runtime.ScenePlayer().IsFinished(),
          "Normal Skip must retain the retail [Next] transition at endTick");

  // Retail +0x324/+0x328 are independent head-of-line cursors. A future
  // control/media record parks only its own queue; later authored records in
  // that same queue cannot overtake it, while the other queue still dispatches.
  const std::string outOfOrderQueuesOrs =
      "[SetSELECT]=\"00:00:10, left, right, 00:00:20\";\n"
      "[Next]=\"00:00:05\";\n"
      "[PrintText]=\"00:00:05, Yuu, media independent, 00:00:05\";\n"
      "[PrintText]=\"00:00:10, Yuu, media queue head, 00:00:10\";\n"
      "[PrintText]=\"00:00:05, Yuu, media later record, 00:00:05\";\n";
  Require(runtime.ScenePlayer().LoadParsedScript(
              "Script/TEST/A6R23_QUEUE_HEAD_OF_LINE.ORS",
              Parse(outOfOrderQueuesOrs), &error, false), error);
  const auto backlogBeforeQueueFixture = runtime.UiModels().BackLog().size();
  (void)runtime.ScenePlayer().Advance(
      engine.GetRenderer(), 5.0 / 24.0, true, false, false, true,
      CrossDays::CrossDaysScenePlayer::kNoSuperSkipChoiceOverride,
      true, true, false);
  Require(!runtime.ScenePlayer().NarrativeState().activeChoice.active &&
              Count(runtime.ScenePlayer(), "Next") == 0u &&
              Count(runtime.ScenePlayer(), "PrintText") == 1u &&
              runtime.UiModels().BackLog().size() ==
                  backlogBeforeQueueFixture + 1u &&
              runtime.UiModels().BackLog().back().textUtf8.find(
                  "media independent") != std::string::npos,
          "At tick 5, future control/media heads must park their queues while the independent due media head dispatches");

  (void)runtime.ScenePlayer().Advance(
      engine.GetRenderer(), 5.0 / 24.0, true, false, false, true,
      CrossDays::CrossDaysScenePlayer::kNoSuperSkipChoiceOverride,
      true, true, false);
  const auto &queueBackLog = runtime.UiModels().BackLog();
  Require(runtime.ScenePlayer().NarrativeState().activeChoice.active &&
              Count(runtime.ScenePlayer(), "Next") == 0u &&
              Count(runtime.ScenePlayer(), "PrintText") == 3u &&
              queueBackLog.size() == backlogBeforeQueueFixture + 3u &&
              queueBackLog[backlogBeforeQueueFixture + 1u].textUtf8.find(
                  "media queue head") != std::string::npos &&
              queueBackLog[backlogBeforeQueueFixture + 2u].textUtf8.find(
                  "media later record") != std::string::npos,
          "At tick 10, parked queues must resume in authored order and retain the undecided one-field Next gate");
  Require(runtime.ScenePlayer().RecordChoiceDecision(0),
          "Queue head-of-line choice must accept a deterministic selection");
  (void)runtime.ScenePlayer().Advance(
      engine.GetRenderer(), 0.0, true, false, false, true,
      CrossDays::CrossDaysScenePlayer::kNoSuperSkipChoiceOverride,
      true, true, false);
  Require(Count(runtime.ScenePlayer(), "Next") == 1u &&
              Count(runtime.ScenePlayer(), "PrintText") == 3u &&
              runtime.ScenePlayer().IsFinished(),
          "Decision-valid must resume the parked control cursor exactly once without replaying media records");

  std::cout << "[PASS] CrossDays.A6R23BackArmedSkipDispatchTests\n";
}
} // namespace

int main() {
  try {
    Run();
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "[FAIL] CrossDays.A6R23BackArmedSkipDispatchTests: "
              << error.what() << "\n";
    return 1;
  }
}
