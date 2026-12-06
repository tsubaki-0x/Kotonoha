#pragma once

#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace CrossDays {

enum class GameplayBridgeStatus : std::uint8_t {
  Idle = 0,
  PlayingScene,
  AwaitingChoice,
  ReachedEnding,
  TerminalEnd,
  Error
};

struct GameplayBridgeAdvanceReport {
  GameplayBridgeStatus status = GameplayBridgeStatus::Idle;
  CrossDaysKtrfScene scene;
  std::vector<std::int64_t> endings;
  std::vector<std::string> hooks;
  std::string message;
};

// Connects CrossDaysScenePlayer (A/V + clock + subtitles) to
// CrossDaysKtrfSession (KTRF routing + state store) without allowing
// CrossDaysScenePlayer to decide routes directly.
class CrossDaysGameplayBridge final {
public:
  CrossDaysGameplayBridge(CrossDaysKtrfSession &session,
                          CrossDaysScenePlayer &player,
                          CrossDaysPersistenceBoundary *persistence = nullptr);

  // Resets session to cd:entry:new-game (01/01-00-A00) and loads its ORS into
  // CrossDaysScenePlayer.
  bool StartNewGame(GameplayBridgeAdvanceReport *report = nullptr,
                    std::string *errorOut = nullptr);

  // Commits a choice (0, 1, or -1 for timeout) on both the active scene player
  // (if applicable) and the KTRF router.
  bool CommitChoice(std::int64_t choiceValue, bool *accepted = nullptr,
                    std::string *errorOut = nullptr);

  // Consumes the finished scene transition from CrossDaysScenePlayer, advances
  // CrossDaysKtrfSession via KTRF, updates read-script persistence, and loads
  // the destination ORS scene (or reports BlockedChoice / ReachedEnding /
  // TerminalEnd).
  bool AdvanceFromFinishedScene(GameplayBridgeAdvanceReport *report = nullptr,
                                std::string *errorOut = nullptr,
                                bool preserveBgm = true);

  // Executes transactional Back step via CrossDaysKtrfSession and reloads the
  // predecessor scene into CrossDaysScenePlayer.
  bool StepBack(GameplayBridgeAdvanceReport *report = nullptr,
                std::string *errorOut = nullptr);

  // Loads a specific KTRF node & coordinate (used by Save Load / RouteMap).
  bool LoadAtCoordinate(std::uint32_t nodeIndex, int route, int scene,
                        GameplayBridgeAdvanceReport *report = nullptr,
                        std::string *errorOut = nullptr);
  // Load the scene already activated by Persistence::LoadSlot, consuming an
  // ORS prepared before that state mutation (no second router activation).
  bool LoadPreparedCurrentScene(
      CrossDaysScenePlayer::PreparedScene prepared,
      GameplayBridgeAdvanceReport *report = nullptr,
      std::string *errorOut = nullptr);
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  bool DebugLoadNode(const CrossDaysKtrfScene &target, bool clearHistory,
                     std::string *errorOut = nullptr);
  bool DebugLoadCurrentScene(std::string *errorOut = nullptr);
#endif

  // Jumps directly to a RouteMap checkpoint SP* via KTRF CDSP table.
  bool JumpToCheckpoint(const std::string &spKey,
                        GameplayBridgeAdvanceReport *report = nullptr,
                        std::string *errorOut = nullptr);

  // Plays an isolated scene by SceneKey (e.g. Replay mode) without advancing
  // the main routing graph.
  bool LaunchIsolatedReplayScene(const std::string &sceneKey,
                                 std::string *errorOut = nullptr,
                                 bool preserveBgm = false);

  // Multi-scene Replay playlist runner matching SystemMenu.dll + FUN_00417510
  // (param_1 + 0xec queue): never mutates main story ROOT/SCENE or GlobalFlag!
  bool StartReplayPlaylist(std::vector<std::string> sceneKeys,
                           std::string *errorOut = nullptr);
  bool AdvanceReplayPlaylist(bool *playlistFinished = nullptr,
                             std::string *errorOut = nullptr);
  bool StepBackInReplay(std::string *errorOut = nullptr);
  void StopReplay();
  bool IsReplayActive() const noexcept { return replayActive_; }
  std::size_t ReplayIndex() const noexcept { return replayIndex_; }
  std::size_t ReplayLength() const noexcept { return replayPlaylist_.size(); }

  GameplayBridgeStatus Status() const noexcept { return status_; }
  const CrossDaysKtrfScene &ActiveScene() const noexcept {
    return activeScene_;
  }

private:
  bool LoadSceneIntoPlayer(const CrossDaysKtrfScene &scene,
                           std::string *errorOut, bool preserveBgm = true);

  CrossDaysKtrfSession &session_;
  CrossDaysScenePlayer &player_;
  CrossDaysPersistenceBoundary *persistence_ = nullptr;
  GameplayBridgeStatus status_ = GameplayBridgeStatus::Idle;
  CrossDaysKtrfScene activeScene_;
  bool replayActive_ = false;
  std::vector<std::string> replayPlaylist_;
  std::size_t replayIndex_ = 0u;
};

} // namespace CrossDays
