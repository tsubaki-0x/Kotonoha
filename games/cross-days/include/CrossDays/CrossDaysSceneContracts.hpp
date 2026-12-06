#pragma once

#include <CrossDays/CrossDaysOrsParser.hpp>

#include <Kotonoha/SceneTime.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace CrossDays {

// Clean KTRF-ready boundary separating scene execution, narrative state,
// transition decisions, and persistence (REQ-002, REQ-003).
// Prevents building a parallel permanent routing architecture before R5
// produces cross-days.ktnroute.

enum class SceneTransitionKind : std::uint8_t {
  None = 0,
  NextScene,
  ChoiceSelected,
  ExitToTitle,
  EndRollReached,
  Failed
};

struct CrossDaysSceneTransition {
  SceneTransitionKind kind = SceneTransitionKind::None;
  Kotonoha_SceneTick atTick = 0;
  int selectedChoiceIndex = -1; // 0 or 1 when ChoiceSelected
  std::string selectedChoiceText;
  std::string detail;
};

struct ActiveChoicePrompt {
  bool active = false;
  std::size_t eventOrdinal = 0;
  Kotonoha_SceneTick startTick = 0;
  Kotonoha_SceneTick endTick = 0;
  std::vector<std::string> canonicalJapaneseOptions;
  std::vector<std::string> displayOptions;
  int selectedIndex = -1;
};

struct UnimplementedCommandRecord {
  std::size_t eventOrdinal = 0;
  std::size_t lineNumber = 0;
  Kotonoha_SceneTick startTick = 0;
  OrsCommandKind kind = OrsCommandKind::Unknown;
  std::string rawCommand;
  std::string reason;
};

struct MediaErrorRecord {
  std::size_t eventOrdinal = 0;
  Kotonoha_SceneTick atTick = 0;
  OrsCommandKind kind = OrsCommandKind::Unknown;
  std::string requestedPath;
  std::string errorMessage;
};

struct CrossDaysNarrativeState {
  std::string scriptLogicalPath;
  int nodeId = -1;
  Kotonoha_SceneTick currentTick = 0;
  double currentSeconds = 0.0;
  Kotonoha_SceneTick skipFrameTick = 0;
  bool hasSkipFrame = false;
  Kotonoha_SceneTick sceneEndTick = 0;
  ActiveChoicePrompt activeChoice;
  std::vector<UnimplementedCommandRecord> unimplementedCommands;
  std::vector<MediaErrorRecord> mediaErrors;

  void Reset() {
    scriptLogicalPath.clear();
    nodeId = -1;
    currentTick = 0;
    currentSeconds = 0.0;
    skipFrameTick = 0;
    hasSkipFrame = false;
    sceneEndTick = 0;
    activeChoice = {};
    unimplementedCommands.clear();
    mediaErrors.clear();
  }
};

// Abstract persistence boundary (REQ-002).
// In A4-M3 prototype mode, ALWAYS read-only / disposable and NEVER writes to
// personal GlobalFlag.DAT or the isolated forensic copy.
class CrossDaysPersistenceBoundary {
public:
  virtual ~CrossDaysPersistenceBoundary() = default;
  virtual bool IsReadOnly() const noexcept { return true; }
  virtual void OnSceneStarted(std::string_view /*scriptLogicalPath*/) {}
  virtual void OnSceneCompleted(std::string_view /*scriptLogicalPath*/,
                                const CrossDaysSceneTransition & /*tr*/) {}
};

class NullReadOnlyPersistence final : public CrossDaysPersistenceBoundary {
public:
  bool IsReadOnly() const noexcept override { return true; }
};

} // namespace CrossDays
