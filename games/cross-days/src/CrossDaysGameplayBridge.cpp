#include <CrossDays/CrossDaysGameplayBridge.hpp>

#include <utility>

namespace CrossDays {

CrossDaysGameplayBridge::CrossDaysGameplayBridge(
    CrossDaysKtrfSession &session, CrossDaysScenePlayer &player,
    CrossDaysPersistenceBoundary *persistence)
    : session_(session), player_(player), persistence_(persistence) {}

bool CrossDaysGameplayBridge::LoadSceneIntoPlayer(
    const CrossDaysKtrfScene &scene, std::string *errorOut, bool preserveBgm) {
  std::string loadError;
  if (!player_.LoadSceneFromProvider(scene.orsLogicalPath, &loadError,
                                     preserveBgm)) {
    status_ = GameplayBridgeStatus::Error;
    if (errorOut != nullptr)
      *errorOut = loadError;
    return false;
  }
  activeScene_ = scene;
  status_ = GameplayBridgeStatus::PlayingScene;
  return true;
}

bool CrossDaysGameplayBridge::StartNewGame(GameplayBridgeAdvanceReport *report,
                                           std::string *errorOut) {
  Kotonoha_KtrfError err{};
  CrossDaysKtrfScene startScene{};
  if (!session_.ResetNewGame(&startScene, &err)) {
    status_ = GameplayBridgeStatus::Error;
    if (errorOut != nullptr)
      *errorOut = err.message;
    return false;
  }
  if (!LoadSceneIntoPlayer(startScene, errorOut, false))
    return false;
  if (report != nullptr) {
    report->status = status_;
    report->scene = activeScene_;
    report->endings.clear();
    report->hooks.clear();
    report->message = "Started new game at " + startScene.sceneKey;
  }
  return true;
}

bool CrossDaysGameplayBridge::CommitChoice(std::int64_t choiceValue,
                                           bool *accepted,
                                           std::string *errorOut) {
  if (choiceValue == 0 || choiceValue == 1) {
    (void)player_.SelectChoice(static_cast<int>(choiceValue));
  }
  Kotonoha_KtrfError err{};
  int acc = 0;
  if (!session_.CommitChoice(choiceValue, &acc, &err)) {
    if (errorOut != nullptr)
      *errorOut = err.message;
    return false;
  }
  if (accepted != nullptr)
    *accepted = (acc != 0);
  if (acc != 0 && persistence_ != nullptr) {
    CrossDaysSceneTransition choiceTr{};
    choiceTr.kind = SceneTransitionKind::ChoiceSelected;
    choiceTr.selectedChoiceIndex = static_cast<int>(choiceValue);
    persistence_->OnSceneCompleted(activeScene_.orsLogicalPath, choiceTr);
  }
  return true;
}

bool CrossDaysGameplayBridge::AdvanceFromFinishedScene(
    GameplayBridgeAdvanceReport *report, std::string *errorOut,
    bool preserveBgm) {
  const auto &tr = player_.Transition();
  if (player_.HasRecordedChoiceDecision()) {
    Kotonoha_KtrfError cerr{};
    bool hasPending = false;
    if (session_.CurrentNodeHasPendingChoice(&hasPending, &cerr) && hasPending) {
      bool acc = false;
      if (!CommitChoice(player_.RecordedChoiceDecision(), &acc, errorOut))
        return false;
    }
  } else if (tr.kind == SceneTransitionKind::ChoiceSelected) {
    bool acc = false;
    if (!CommitChoice(tr.selectedChoiceIndex, &acc, errorOut))
      return false;
  } else if (player_.DidChoiceTimeOut()) {
    Kotonoha_KtrfError cerr{};
    bool hasPending = false;
    if (session_.CurrentNodeHasPendingChoice(&hasPending, &cerr) && hasPending) {
      bool acc = false;
      if (!CommitChoice(-1, &acc, errorOut))
        return false;
    }
  }

  Kotonoha_KtrfError err{};
  CrossDaysKtrfSession::StepResult step{};
  if (!session_.Advance("ktrf:next", &step, &err)) {
    status_ = GameplayBridgeStatus::Error;
    if (errorOut != nullptr)
      *errorOut = err.message;
    return false;
  }

  if (report != nullptr) {
    report->endings = step.endings;
    report->hooks = step.hooks;
  }

  if (step.kind == CrossDaysKtrfSession::StepKind::BlockedChoice) {
    status_ = GameplayBridgeStatus::AwaitingChoice;
    if (report != nullptr) {
      report->status = status_;
      report->scene = activeScene_;
      report->message = "Awaiting choice commit on " + activeScene_.sceneKey;
    }
    return true;
  }

  if (step.kind == CrossDaysKtrfSession::StepKind::Terminal) {
    player_.Stop(false);
    status_ = !step.endings.empty() ? GameplayBridgeStatus::ReachedEnding
                                    : GameplayBridgeStatus::TerminalEnd;
    if (report != nullptr) {
      report->status = status_;
      report->scene = activeScene_;
      report->message = !step.endings.empty()
                            ? "Reached registered Cross Days ending"
                            : "Reached terminal route boundary";
    }
    return true;
  }

  if (step.kind != CrossDaysKtrfSession::StepKind::Scene) {
    status_ = GameplayBridgeStatus::Error;
    if (errorOut != nullptr)
      *errorOut = "KTRF route transition unresolved";
    return false;
  }

  if (!LoadSceneIntoPlayer(step.scene, errorOut, preserveBgm))
    return false;
  if (report != nullptr) {
    report->status = status_;
    report->scene = activeScene_;
    report->message = "Advanced to " + activeScene_.sceneKey;
  }
  return true;
}

bool CrossDaysGameplayBridge::StepBack(GameplayBridgeAdvanceReport *report,
                                       std::string *errorOut) {
  Kotonoha_KtrfError err{};
  CrossDaysKtrfSession::BackResult back{};
  if (!session_.StepBack(&back, &err)) {
    status_ = GameplayBridgeStatus::Error;
    if (errorOut != nullptr)
      *errorOut = err.message;
    return false;
  }
  if (back.status == CrossDaysBackStatus::BoundaryStartOfGame) {
    if (report != nullptr) {
      report->status = status_;
      report->scene = back.scene;
      report->message = "Already at opening boundary 01/01-00-A00";
    }
    return true;
  }
  if (!LoadSceneIntoPlayer(back.scene, errorOut, false))
    return false;
  if (report != nullptr) {
    report->status = status_;
    report->scene = activeScene_;
    report->message = "Stepped back to " + activeScene_.sceneKey;
  }
  return true;
}

bool CrossDaysGameplayBridge::LoadAtCoordinate(
    std::uint32_t nodeIndex, int route, int scene,
    GameplayBridgeAdvanceReport *report, std::string *errorOut) {
  Kotonoha_KtrfError err{};
  CrossDaysKtrfScene target{};
  if (!session_.ActivateNode(nodeIndex, route, scene, &target, &err)) {
    status_ = GameplayBridgeStatus::Error;
    if (errorOut != nullptr)
      *errorOut = err.message;
    return false;
  }
  if (!LoadSceneIntoPlayer(target, errorOut, false))
    return false;
  if (report != nullptr) {
    report->status = status_;
    report->scene = activeScene_;
    report->message = "Loaded coordinate " + activeScene_.sceneKey;
  }
  return true;
}

bool CrossDaysGameplayBridge::LoadPreparedCurrentScene(
    CrossDaysScenePlayer::PreparedScene prepared,
    GameplayBridgeAdvanceReport *report, std::string *errorOut) {
  Kotonoha_KtrfError err{};
  CrossDaysKtrfScene target{};
  if (!session_.CurrentScene(&target, &err)) {
    status_ = GameplayBridgeStatus::Error;
    if (errorOut != nullptr)
      *errorOut = err.message;
    return false;
  }
  if (prepared.resolvedPath != target.orsLogicalPath) {
    status_ = GameplayBridgeStatus::Error;
    if (errorOut != nullptr)
      *errorOut = "Prepared ORS path does not match activated KTRF scene";
    return false;
  }
  if (!player_.CommitPreparedScene(std::move(prepared), errorOut, false)) {
    status_ = GameplayBridgeStatus::Error;
    return false;
  }
  activeScene_ = std::move(target);
  status_ = GameplayBridgeStatus::PlayingScene;
  if (report != nullptr) {
    report->status = status_;
    report->scene = activeScene_;
    report->message = "Loaded prepared scene " + activeScene_.sceneKey;
  }
  return true;
}

#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
bool CrossDaysGameplayBridge::DebugLoadNode(
    const CrossDaysKtrfScene &target, bool clearHistory,
    std::string *errorOut) {
  // The validated node is resolved before touching either session or player.
  // A missing/malformed ORS is rejected before LoadParsedScript replaces media.
  if (!player_.LoadSceneFromProvider(target.orsLogicalPath, errorOut, false))
    return false;
  Kotonoha_KtrfError error{};
  CrossDaysKtrfScene activated{};
  if (!session_.ActivateNode(target.nodeIndex, target.route, target.scene,
                             &activated, &error)) {
    if (errorOut)
      *errorOut = error.message;
    status_ = GameplayBridgeStatus::Error;
    return false;
  }
  if (clearHistory)
    session_.BackRules().Clear();
  activeScene_ = std::move(activated);
  status_ = GameplayBridgeStatus::PlayingScene;
  return true;
}

bool CrossDaysGameplayBridge::DebugLoadCurrentScene(std::string *errorOut) {
  Kotonoha_KtrfError error{};
  CrossDaysKtrfScene target{};
  if (!session_.CurrentScene(&target, &error)) {
    if (errorOut)
      *errorOut = error.message;
    return false;
  }
  if (!player_.LoadSceneFromProvider(target.orsLogicalPath, errorOut, false))
    return false;
  activeScene_ = std::move(target);
  status_ = GameplayBridgeStatus::PlayingScene;
  return true;
}
#endif

bool CrossDaysGameplayBridge::JumpToCheckpoint(
    const std::string &spKey, GameplayBridgeAdvanceReport *report,
    std::string *errorOut) {
  StopReplay();
  Kotonoha_KtrfError err{};
  CrossDaysKtrfScene target{};
  const bool persistedCheckpoint = session_.HasPersistedSpCheckpoint(spKey);
  // Persisted tag-3 restore applies its FlgH overlay before trying the script,
  // as retail 0x41a530 does. Defer only the destructive SP-tree consumption
  // until the destination ORS has loaded successfully (0x41bd90:45-58).
  if (!session_.JumpToCheckpoint(spKey, &target, &err,
                                 persistedCheckpoint)) {
    status_ = GameplayBridgeStatus::Error;
    if (errorOut != nullptr)
      *errorOut = err.message;
    return false;
  }
  if (!LoadSceneIntoPlayer(target, errorOut, false))
    return false;
  if (persistedCheckpoint)
    session_.ConsumePersistedSpCheckpointAndSuccessors(spKey);
  if (report != nullptr) {
    report->status = status_;
    report->scene = activeScene_;
    report->message = "Jumped to checkpoint " + spKey + " (" +
                      activeScene_.sceneKey + ")";
  }
  return true;
}

bool CrossDaysGameplayBridge::LaunchIsolatedReplayScene(
    const std::string &sceneKey, std::string *errorOut, bool preserveBgm) {
  const std::string logicalPath =
      "Script/" + sceneKey + CrossDaysKtrfRuntimeProfile().assetExtension;
  std::string loadError;
  if (!player_.LoadSceneFromProvider(logicalPath, &loadError, preserveBgm)) {
    if (errorOut != nullptr)
      *errorOut = loadError;
    return false;
  }
  return true;
}

bool CrossDaysGameplayBridge::StartReplayPlaylist(
    std::vector<std::string> sceneKeys, std::string *errorOut) {
  if (sceneKeys.empty()) {
    if (errorOut != nullptr)
      *errorOut = "Replay playlist is empty";
    return false;
  }
  replayPlaylist_ = std::move(sceneKeys);
  replayIndex_ = 0u;
  replayActive_ = true;
  if (!LaunchIsolatedReplayScene(replayPlaylist_[0], errorOut, false)) {
    StopReplay();
    return false;
  }
  return true;
}

bool CrossDaysGameplayBridge::AdvanceReplayPlaylist(bool *playlistFinished,
                                                    std::string *errorOut) {
  if (playlistFinished != nullptr)
    *playlistFinished = false;
  if (!replayActive_) {
    if (playlistFinished != nullptr)
      *playlistFinished = true;
    return true;
  }
  if (replayIndex_ + 1u >= replayPlaylist_.size()) {
    StopReplay();
    if (playlistFinished != nullptr)
      *playlistFinished = true;
    return true;
  }
  ++replayIndex_;
  if (!LaunchIsolatedReplayScene(replayPlaylist_[replayIndex_], errorOut,
                                 true)) {
    StopReplay();
    return false;
  }
  return true;
}

bool CrossDaysGameplayBridge::StepBackInReplay(std::string *errorOut) {
  if (!replayActive_ || replayPlaylist_.empty())
    return false;
  if (replayIndex_ > 0u) {
    --replayIndex_;
  }
  return LaunchIsolatedReplayScene(replayPlaylist_[replayIndex_], errorOut);
}

void CrossDaysGameplayBridge::StopReplay() {
  replayActive_ = false;
  replayPlaylist_.clear();
  replayIndex_ = 0u;
}

} // namespace CrossDays
