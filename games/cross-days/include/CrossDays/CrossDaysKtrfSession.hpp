#pragma once

#include <CrossDays/CrossDaysBackRules.hpp>
#include <CrossDays/CrossDaysKtrfProfile.hpp>
#include <CrossDays/CrossDaysLocalization.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>
#include <CrossDays/CrossDaysStateStore.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

extern "C" {
#include <Kotonoha/parsers/Ktrf.h>
#include <Kotonoha/routing/KtrfAdapter.h>
}

namespace CrossDays {

struct CrossDaysKtrfScene {
  std::uint32_t nodeIndex = KOTONOHA_KTRF_NULL_INDEX;
  std::uint32_t resourceIndex = KOTONOHA_KTRF_NULL_INDEX;
  int route = -1;
  int scene = -1;
  int episode = 0;
  std::string sceneKey;
  std::string orsLogicalPath;
};

class CrossDaysKtrfSession final {
public:
  enum class StepKind : std::uint8_t {
    Unresolved = 0,
    BlockedChoice,
    Scene,
    Terminal
  };

  struct StepResult {
    StepKind kind = StepKind::Unresolved;
    std::uint32_t transitionIndex = KOTONOHA_KTRF_NULL_INDEX;
    std::uint32_t hopCount = 0u;
    CrossDaysKtrfScene scene;
    std::vector<std::string> hooks;
    std::vector<std::int64_t> endings;

    bool HasHook(const std::string &symbol) const;
  };

  struct BackResult {
    CrossDaysBackStatus status = CrossDaysBackStatus::Unresolved;
    CrossDaysKtrfScene scene;
  };

  struct PersistedSpCheckpoint {
    std::string key;
    CrossDaysSLogRecord record;
    CrossDaysKtrfScene scene;
  };

  CrossDaysKtrfSession();
  ~CrossDaysKtrfSession();

  CrossDaysKtrfSession(const CrossDaysKtrfSession &) = delete;
  CrossDaysKtrfSession &operator=(const CrossDaysKtrfSession &) = delete;

  bool OpenFile(const char *ktrfPath, bool strictRetailProfile,
                Kotonoha_KtrfError *error);
  bool OpenMemory(const void *data, size_t size, bool strictRetailProfile,
                  Kotonoha_KtrfError *error);
  void Close();

  bool IsOpen() const noexcept { return opened_; }
  bool ResetNewGame(CrossDaysKtrfScene *scene, Kotonoha_KtrfError *error);
  bool CurrentScene(CrossDaysKtrfScene *scene, Kotonoha_KtrfError *error) const;
  bool CurrentNodeHasPendingChoice(bool *hasChoice,
                                   Kotonoha_KtrfError *error) const;

  bool CommitChoice(std::int64_t optionValue, int *accepted,
                    Kotonoha_KtrfError *error);
  bool CommitChoiceTimeout(int *accepted, Kotonoha_KtrfError *error);
  bool Advance(const char *trigger, StepResult *out, Kotonoha_KtrfError *error);
  bool StepBack(BackResult *out, Kotonoha_KtrfError *error);
  bool StepBackUsingRuleTableOnly(BackResult *out, Kotonoha_KtrfError *error);

  bool ResolveSceneKey(const std::string &sceneKey, CrossDaysKtrfScene *scene,
                       Kotonoha_KtrfError *error) const;
  bool ResolveCoordinate(int route, int scene, CrossDaysKtrfScene *outScene,
                         Kotonoha_KtrfError *error) const;
  bool ResolveCheckpoint(const std::string &spKey, CrossDaysKtrfScene *outScene,
                         Kotonoha_KtrfError *error) const;
  bool JumpToCheckpoint(const std::string &spKey, CrossDaysKtrfScene *outScene,
                        Kotonoha_KtrfError *error,
                        bool deferPersistedConsume = false);
  // Retail consumes the selected SP key and lexical successors only after
  // the destination script has loaded successfully.
  void ConsumePersistedSpCheckpointAndSuccessors(const std::string &spKey);
  // SLog tag-3 RouteMap checkpoints are distinct from the ordinary Back
  // stack. Keep every original record for lossless re-save, while only
  // resolvable SP100+ keys are exposed as interactive RouteMap targets.
  void ReplacePersistedSpCheckpoints(
      std::vector<CrossDaysSLogRecord> records,
      std::vector<PersistedSpCheckpoint> checkpoints);
  const std::vector<CrossDaysSLogRecord> &PersistedSpRecords() const noexcept {
    return persistedSpRecords_;
  }
  std::size_t PersistedSpCheckpointCount() const noexcept {
    return persistedSpCheckpoints_.size();
  }
  bool HasPersistedSpCheckpoint(const std::string &key) const noexcept {
    return persistedSpCheckpoints_.find(key) != persistedSpCheckpoints_.end();
  }
  bool ActivateNode(std::uint32_t nodeIndex, int route, int scene,
                    CrossDaysKtrfScene *outScene, Kotonoha_KtrfError *error);
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  // Resolve an exact physical node, including retail variants, without
  // modifying the active ROOT/SCENE or the router.
  bool ResolveDebugNode(std::uint32_t nodeIndex, CrossDaysKtrfScene *outScene,
                        Kotonoha_KtrfError *error) const;
  // Exchange complete validated sessions, retaining stable object addresses
  // for the bridge and persistence. Fix every internal self-reference.
  void SwapDebugSession(CrossDaysKtrfSession &other) noexcept;
#endif
  std::size_t CheckpointCatalogCount() const noexcept {
    return spCheckpoints_.size() + persistedSpCheckpoints_.size();
  }

  // Migrates all KTRF scene keys into CrossDaysLocalization so provisional IDs
  // bind deterministically to exact KTRF node indices (REQ-004).
  bool BindLocalizationNodes(CrossDaysLocalization *localization,
                             std::size_t *boundCount = nullptr,
                             std::string *errorOut = nullptr) const;

  // Canonical progress count: counts how many of the 1,679 counted scripts
  // (excluding OP movie scripts and non-script keys) are marked read.
  std::size_t
  CountReadProgressScripts(const std::unordered_set<std::string> &readKeys) const;
  std::size_t CountedScriptMax() const noexcept {
    return countedScriptKeys_.size();
  }

  const Kotonoha_KtrfDocument *Document() const noexcept {
    return opened_ ? &document_ : nullptr;
  }
  const Kotonoha_KtrfAdapter *Adapter() const noexcept {
    return opened_ ? &adapter_ : nullptr;
  }
  CrossDaysStateStore &State() noexcept { return state_; }
  const CrossDaysStateStore &State() const noexcept { return state_; }
  CrossDaysBackRules &BackRules() noexcept { return backRules_; }
  const CrossDaysBackRules &BackRules() const noexcept { return backRules_; }

private:
  static int OnEnding(std::int64_t endingCode, void *userdata,
                      Kotonoha_KtrfError *error);
  static int OnHook(const char *symbol, size_t symbolLength, void *userdata,
                    Kotonoha_KtrfError *error);
  static int OnEffectApplied(std::uint32_t effectIndex, void *userdata,
                             Kotonoha_KtrfError *error);

  bool BindLoadedDocument(bool strictRetailProfile, Kotonoha_KtrfError *error);
  bool BuildSceneView(const Kotonoha_KtrfNodeView &view,
                      CrossDaysKtrfScene *out,
                      Kotonoha_KtrfError *error) const;
  void IndexNodes();

  struct SpCheckpointTarget {
    int route = -1;
    int scene = -1;
    std::uint32_t nodeIndex = KOTONOHA_KTRF_NULL_INDEX;
  };

  bool LoadCheckpointsSection(Kotonoha_KtrfError *error);

  Kotonoha_KtrfDocument document_{};
  Kotonoha_KtrfAdapter adapter_{};
  CrossDaysStateStore state_;
  CrossDaysBackRules backRules_;
  std::unordered_map<std::string, std::uint32_t> sceneKeyToNode_;
  std::map<std::pair<int, int>, std::uint32_t> coordToNode_;
  std::unordered_map<std::string, SpCheckpointTarget> spCheckpoints_;
  std::vector<CrossDaysSLogRecord> persistedSpRecords_;
  std::map<std::string, PersistedSpCheckpoint> persistedSpCheckpoints_;
  bool persistedSpTableLoaded_ = false;
  std::unordered_set<std::string> countedScriptKeys_;
  std::vector<std::string> pendingHooks_;
  std::vector<std::int64_t> pendingEndings_;
  bool opened_ = false;
};

} // namespace CrossDays
