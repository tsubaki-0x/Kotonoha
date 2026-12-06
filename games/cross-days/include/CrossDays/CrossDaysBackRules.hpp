#pragma once

#include <CrossDays/CrossDaysStateStore.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

extern "C" {
#include <Kotonoha/parsers/Ktrf.h>
}

namespace CrossDays {

enum class CrossDaysBackStatus : std::uint8_t {
  Unresolved = 0,
  SteppedBack,
  BoundaryStartOfGame
};

enum class CrossDaysBackCondOp : std::uint8_t { Equal = 0, NotEqual = 1 };

enum class CrossDaysBackEffectKind : std::uint8_t {
  SetSessionInt = 0,
  SetSessionBool = 1,
  AddFeeling = 2,
  ClearSession = 3
};

struct CrossDaysBackCondition {
  std::string symbol;
  CrossDaysBackCondOp op = CrossDaysBackCondOp::Equal;
  std::int32_t rhs = 0;
};

struct CrossDaysBackEffect {
  std::string symbol;
  CrossDaysBackEffectKind kind = CrossDaysBackEffectKind::SetSessionInt;
  std::int32_t value = 0;
};

struct CrossDaysBackRule {
  int srcRoute = -1;
  int srcScene = -1;
  int dstRoute = -1;
  int dstScene = -1;
  bool terminal = false;
  bool clearsSession = false;
  std::vector<CrossDaysBackCondition> conds;
  std::vector<CrossDaysBackEffect> effects;
};

// Transactional Back-step snapshot matching REF-DLL-ROUTE-385K
// _GetBackScriptFile@8 semantics (restores predecessor node, session flags,
// breadcrumbs BS*, and reverses feeling deltas cleanly without mutating
// persistent global unlocks).
struct CrossDaysBackHistoryEntry {
  std::uint32_t nodeIndex = 0u;
  int route = 0;
  int scene = 0;
  std::string sceneKey;
  CrossDaysStateStore::Snapshot sessionSnapshot;
};

class CrossDaysBackRules final {
public:
  void Clear();
  void ClearRuleTable();

  // Loads optional CDBK section (compiled _GetBackScriptFile@8 rules) from KTRF.
  bool LoadFromKtrfDocument(const Kotonoha_KtrfDocument *document,
                            Kotonoha_KtrfError *error = nullptr);
  bool HasRuleTable() const noexcept { return !rulesByCoord_.empty(); }
  std::size_t RuleCount() const noexcept { return totalRules_; }

  // Evaluates the exact _GetBackScriptFile@8 rule for (route, scene) against
  // the current session variables (never modifies global unlocks/endings).
  const CrossDaysBackRule *MatchRule(int route, int scene,
                                     const CrossDaysStateStore &state) const;

  // Applies the matched rule's session-only effects to stateStore.
  static bool ApplyRuleEffects(const CrossDaysBackRule &rule,
                               CrossDaysStateStore *state,
                               Kotonoha_KtrfError *error = nullptr);

  void Push(CrossDaysBackHistoryEntry entry);
  bool CanStepBack() const noexcept { return !stack_.empty(); }
  std::size_t Depth() const noexcept { return stack_.size(); }

  const CrossDaysBackHistoryEntry *Peek() const noexcept;
  bool Pop(CrossDaysBackHistoryEntry *out);

  // Checks if (route, scene) is the canonical opening boundary 01/01-00-A00.
  static bool IsStartBoundary(int route, int scene) noexcept {
    return route == 0 && scene == 0;
  }

private:
  std::vector<CrossDaysBackHistoryEntry> stack_;
  std::map<std::pair<int, int>, std::vector<CrossDaysBackRule>> rulesByCoord_;
  std::size_t totalRules_ = 0u;
};

} // namespace CrossDays
