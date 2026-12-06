#include <CrossDays/CrossDaysKtrfSession.hpp>

#include <Kotonoha/localization/Encoding.hpp>

extern "C" {
#include <Kotonoha/parsers/KtrfTyped.h>
}

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <utility>

namespace CrossDays {
namespace {

bool SetError(Kotonoha_KtrfError *error, Kotonoha_KtrfErrorCode code,
              const char *message) {
  if (error != nullptr) {
    error->code = code;
    std::snprintf(error->message, sizeof(error->message), "%s",
                  message != nullptr ? message : "Cross Days KTRF session error");
  }
  return false;
}

bool IsOpeningMovieSceneKey(const std::string &sceneKey) {
  return sceneKey.find("-OP") != std::string::npos;
}

bool IsVariantSceneNodeId(const std::string &nodeId) {
  return nodeId.find(":var_") != std::string::npos;
}

} // namespace

bool CrossDaysKtrfSession::StepResult::HasHook(
    const std::string &symbol) const {
  for (const auto &h : hooks) {
    if (h == symbol)
      return true;
  }
  return false;
}

CrossDaysKtrfSession::CrossDaysKtrfSession() {
  Kotonoha_KtrfInit(&document_);
  Kotonoha_KtrfAdapterInit(&adapter_);
}

CrossDaysKtrfSession::~CrossDaysKtrfSession() { Close(); }

int CrossDaysKtrfSession::OnEnding(std::int64_t endingCode, void *userdata,
                                   Kotonoha_KtrfError *error) {
  auto *self = static_cast<CrossDaysKtrfSession *>(userdata);
  if (self == nullptr)
    return 0;
  self->pendingEndings_.push_back(endingCode);
  (void)self->state_.WriteGlobalInt("EndClear", 1, error);
  (void)self->state_.WriteGlobalInt("EndNo", endingCode, error);
  return 1;
}

int CrossDaysKtrfSession::OnHook(const char *symbol, size_t symbolLength,
                                 void *userdata, Kotonoha_KtrfError *error) {
  auto *self = static_cast<CrossDaysKtrfSession *>(userdata);
  if (self == nullptr || symbol == nullptr)
    return 0;
  const std::string hook(symbol, symbolLength);
  if (hook == "overflow.cross-days:clear-session") {
    // Exact CrossDays.exe RouteHost vtable+0x2c (0x415eb0 -> 0x41bbe0) &
    // RouteProc.dll audit (A6-R7): +0x2c clears ONLY the SLog Back-History
    // container (this+0x70) at episode boundaries — it NEVER wipes session
    // feelings (997/998/999) or session flags (this+0x14), which made 11/23
    // retail endings unreachable! Only clear session variables when a terminal
    // ending has been registered on this transition.
    if (!self->pendingEndings_.empty()) {
      if (!self->state_.ClearSessionVariables(error))
        return 0;
    }
  }
  self->pendingHooks_.push_back(hook);
  return 1;
}

int CrossDaysKtrfSession::OnEffectApplied(std::uint32_t /*effectIndex*/,
                                          void * /*userdata*/,
                                          Kotonoha_KtrfError * /*error*/) {
  return 1;
}

bool CrossDaysKtrfSession::OpenFile(const char *ktrfPath,
                                    bool strictRetailProfile,
                                    Kotonoha_KtrfError *error) {
  Close();
  if (ktrfPath == nullptr || *ktrfPath == '\0') {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "Cross Days KTRF path is empty");
  }
  if (!Kotonoha_KtrfLoadFile(ktrfPath, &document_, error))
    return false;
  return BindLoadedDocument(strictRetailProfile, error);
}

bool CrossDaysKtrfSession::OpenMemory(const void *data, size_t size,
                                      bool strictRetailProfile,
                                      Kotonoha_KtrfError *error) {
  Close();
  if (data == nullptr || size == 0u) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "Cross Days KTRF memory buffer is empty");
  }
  if (!Kotonoha_KtrfLoadMemoryCopy(data, size, &document_, error))
    return false;
  return BindLoadedDocument(strictRetailProfile, error);
}

bool CrossDaysKtrfSession::BindLoadedDocument(bool strictRetailProfile,
                                              Kotonoha_KtrfError *error) {
  Kotonoha_KtrfCallbacks callbacks{};
  callbacks.register_ending = &CrossDaysKtrfSession::OnEnding;
  callbacks.call_hook = &CrossDaysKtrfSession::OnHook;
  callbacks.effect_applied = &CrossDaysKtrfSession::OnEffectApplied;
  callbacks.userdata = this;

  const Kotonoha_KtrfProfileConfig &profile =
      strictRetailProfile ? CrossDaysKtrfStrictRetailProfile()
                          : CrossDaysKtrfProfile();
  if (!Kotonoha_KtrfAdapterBind(&adapter_, &document_, &profile, &callbacks,
                                error)) {
    Kotonoha_KtrfClean(&document_);
    Kotonoha_KtrfInit(&document_);
    return false;
  }
  if (!state_.Bind(&adapter_, error)) {
    Kotonoha_KtrfAdapterClean(&adapter_);
    Kotonoha_KtrfClean(&document_);
    Kotonoha_KtrfInit(&document_);
    return false;
  }

  opened_ = true;
  IndexNodes();
  backRules_.Clear();
  if (!backRules_.LoadFromKtrfDocument(&document_, error) ||
      !LoadCheckpointsSection(error)) {
    Close();
    return false;
  }
  pendingHooks_.clear();
  pendingEndings_.clear();
  return true;
}

void CrossDaysKtrfSession::Close() {
  backRules_.Clear();
  backRules_.ClearRuleTable();
  state_.Unbind();
  if (opened_ || adapter_.document != nullptr) {
    Kotonoha_KtrfAdapterClean(&adapter_);
  }
  Kotonoha_KtrfClean(&document_);
  Kotonoha_KtrfInit(&document_);
  Kotonoha_KtrfAdapterInit(&adapter_);
  sceneKeyToNode_.clear();
  coordToNode_.clear();
  spCheckpoints_.clear();
  persistedSpRecords_.clear();
  persistedSpCheckpoints_.clear();
  persistedSpTableLoaded_ = false;
  countedScriptKeys_.clear();
  pendingHooks_.clear();
  pendingEndings_.clear();
  opened_ = false;
}

bool CrossDaysKtrfSession::LoadCheckpointsSection(Kotonoha_KtrfError *error) {
  spCheckpoints_.clear();
  const Kotonoha_KtrfSection *sec =
      Kotonoha_KtrfFindSection(&document_, "CDSP");
  if (sec == nullptr)
    return true;
  if (sec->payload == nullptr || sec->decoded_size < 8u) {
    return SetError(error, KOTONOHA_KTRF_ERROR_FORMAT,
                    "CDSP section truncated");
  }
  auto readU32 = [](const std::uint8_t *p) -> std::uint32_t {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8u) |
           (static_cast<std::uint32_t>(p[2]) << 16u) |
           (static_cast<std::uint32_t>(p[3]) << 24u);
  };
  const std::uint32_t count = readU32(sec->payload);
  const std::uint32_t version = readU32(sec->payload + 4u);
  if (version != 1u || 8u + static_cast<std::size_t>(count) * 20u !=
                           static_cast<std::size_t>(sec->decoded_size)) {
    return SetError(error, KOTONOHA_KTRF_ERROR_FORMAT,
                    "CDSP section version or size mismatch");
  }
  for (std::uint32_t i = 0u; i < count; ++i) {
    const auto *rec = sec->payload + 8u + static_cast<std::size_t>(i) * 20u;
    std::size_t klen = 0u;
    while (klen < 8u && rec[klen] != 0u)
      ++klen;
    std::string spKey(reinterpret_cast<const char *>(rec), klen);
    std::int32_t r = 0, s = 0;
    const std::uint32_t ru = readU32(rec + 8u);
    const std::uint32_t su = readU32(rec + 12u);
    std::memcpy(&r, &ru, sizeof(r));
    std::memcpy(&s, &su, sizeof(s));
    const std::uint32_t nidx = readU32(rec + 16u);
    spCheckpoints_[spKey] = SpCheckpointTarget{r, s, nidx};
  }
  return true;
}

void CrossDaysKtrfSession::IndexNodes() {
  sceneKeyToNode_.clear();
  coordToNode_.clear();
  countedScriptKeys_.clear();
  const Kotonoha_KtrfSection *nodes =
      Kotonoha_KtrfFindSection(&document_, "NODE");
  if (nodes == nullptr)
    return;
  for (std::uint32_t i = 0u; i < nodes->item_count; ++i) {
    Kotonoha_KtrfNode node{};
    Kotonoha_KtrfNodeView view{};
    Kotonoha_KtrfError ignored{};
    if (!Kotonoha_KtrfGetNode(&document_, i, &node, &ignored) ||
        !Kotonoha_KtrfGetNodeView(&adapter_, i, &view, &ignored)) {
      continue;
    }
    if (view.kind != KOTONOHA_KTRF_NODE_SCENE || view.scene_key == nullptr)
      continue;
    const char *nidData = nullptr;
    size_t nidLen = 0u;
    std::string nodeId;
    if (Kotonoha_KtrfGetString(&document_, node.id_str, &nidData, &nidLen,
                               &ignored)) {
      nodeId.assign(nidData, nidLen);
    }
    const std::string key(view.scene_key, view.scene_key_length);
    // Prefer canonical non-variant node as primary lookup for a scene key.
    if (!IsVariantSceneNodeId(nodeId) ||
        sceneKeyToNode_.find(key) == sceneKeyToNode_.end()) {
      sceneKeyToNode_[key] = i;
    }
    int parsedRoute = -1, parsedScene = -1;
    if (!IsVariantSceneNodeId(nodeId) &&
        std::sscanf(nodeId.c_str(), "cd:node:r%d:s%d", &parsedRoute,
                    &parsedScene) == 2) {
      coordToNode_[{parsedRoute, parsedScene}] = i;
    }
    if (!IsVariantSceneNodeId(nodeId) && !IsOpeningMovieSceneKey(key)) {
      countedScriptKeys_.insert(key);
    }
  }
}

bool CrossDaysKtrfSession::BuildSceneView(const Kotonoha_KtrfNodeView &view,
                                          CrossDaysKtrfScene *out,
                                          Kotonoha_KtrfError *error) const {
  if (out == nullptr || view.kind != KOTONOHA_KTRF_NODE_SCENE ||
      view.scene_key == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_FORMAT,
                    "KTRF node view is not a valid Cross Days scene");
  }
  int route = 0;
  int scene = 0;
  if (!state_.ReadCoordinate(&route, &scene, error))
    return false;
  out->nodeIndex = view.node_index;
  out->resourceIndex = view.resource_index;
  out->route = route;
  out->scene = scene;
  out->episode = CrossDaysComputeEpisode(route, scene);
  out->sceneKey.assign(view.scene_key, view.scene_key_length);
  out->orsLogicalPath = "Script/" + out->sceneKey +
                        CrossDaysKtrfRuntimeProfile().assetExtension;
  return true;
}

bool CrossDaysKtrfSession::ResetNewGame(CrossDaysKtrfScene *scene,
                                        Kotonoha_KtrfError *error) {
  if (!opened_) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "Cross Days KTRF session is not open");
  }
  // Preserve persistent global variables across ResetNewGame!
  const auto savedGlobals = state_.ExportGlobalIntegers();
  Kotonoha_KtrfNodeView view{};
  if (!Kotonoha_KtrfResetNewGame(&adapter_, &view, error))
    return false;
  for (const auto &kv : savedGlobals) {
    if (!state_.WriteGlobalInt(kv.first, kv.second, error))
      return false;
  }
  backRules_.Clear();
  persistedSpRecords_.clear();
  persistedSpCheckpoints_.clear();
  persistedSpTableLoaded_ = false;
  pendingHooks_.clear();
  pendingEndings_.clear();
  return BuildSceneView(view, scene, error);
}

bool CrossDaysKtrfSession::CurrentScene(CrossDaysKtrfScene *scene,
                                        Kotonoha_KtrfError *error) const {
  if (!opened_) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "Cross Days KTRF session is not open");
  }
  Kotonoha_KtrfNodeView view{};
  if (!Kotonoha_KtrfCurrentNodeView(&adapter_, &view, error))
    return false;
  return BuildSceneView(view, scene, error);
}

bool CrossDaysKtrfSession::CurrentNodeHasPendingChoice(
    bool *hasChoice, Kotonoha_KtrfError *error) const {
  if (!opened_ || hasChoice == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "session closed or output pointer is null");
  }
  std::uint32_t count = 0u;
  if (!Kotonoha_KtrfRouterCurrentChoiceCount(&adapter_.router, &count, error))
    return false;
  if (count == 0u) {
    *hasChoice = false;
    return true;
  }
  std::uint32_t choiceIndex = 0u;
  if (!Kotonoha_KtrfRouterCurrentChoiceAt(&adapter_.router, 0u, &choiceIndex,
                                          error)) {
    return false;
  }
  *hasChoice = adapter_.router.choice_committed != nullptr &&
               adapter_.router.choice_committed[choiceIndex] == 0u;
  return true;
}

bool CrossDaysKtrfSession::CommitChoice(std::int64_t optionValue, int *accepted,
                                        Kotonoha_KtrfError *error) {
  if (!opened_ || accepted == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "session closed or accepted pointer is null");
  }
  return Kotonoha_KtrfCommitChoice(&adapter_, optionValue, accepted, error) !=
         0;
}

bool CrossDaysKtrfSession::CommitChoiceTimeout(int *accepted,
                                               Kotonoha_KtrfError *error) {
  return CommitChoice(-1, accepted, error);
}

bool CrossDaysKtrfSession::Advance(const char *trigger, StepResult *out,
                                   Kotonoha_KtrfError *error) {
  if (!opened_ || out == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "session closed or step result pointer is null");
  }
  *out = StepResult{};

  // Capture pre-advance Back history snapshot so StepBack can restore exact
  // predecessor state & reverse feeling deltas without losing global unlocks.
  CrossDaysBackHistoryEntry preEntry{};
  CrossDaysKtrfScene preScene{};
  bool havePre = CurrentScene(&preScene, error) &&
                 state_.Capture(&preEntry.sessionSnapshot, error);
  if (havePre) {
    preEntry.nodeIndex = preScene.nodeIndex;
    preEntry.route = preScene.route;
    preEntry.scene = preScene.scene;
    preEntry.sceneKey = preScene.sceneKey;
  }

  pendingHooks_.clear();
  pendingEndings_.clear();

  Kotonoha_KtrfAdvanceResult adv{};
  if (!Kotonoha_KtrfAdvanceToScene(&adapter_, trigger, &adv, error))
    return false;

  out->transitionIndex = adv.route.transition_index;
  out->hopCount = adv.hop_count;
  out->hooks = pendingHooks_;
  out->endings = pendingEndings_;

  switch (adv.status) {
  case KOTONOHA_KTRF_ADVANCE_BLOCKED_CHOICE:
    out->kind = StepKind::BlockedChoice;
    return true;
  case KOTONOHA_KTRF_ADVANCE_TERMINAL:
    out->kind = StepKind::Terminal;
    return true;
  case KOTONOHA_KTRF_ADVANCE_ADVANCED:
    out->kind = StepKind::Scene;
    if (havePre) {
      backRules_.Push(std::move(preEntry));
    }
    return BuildSceneView(adv.scene, &out->scene, error);
  default:
    out->kind = StepKind::Unresolved;
    return true;
  }
}

bool CrossDaysKtrfSession::StepBack(BackResult *out,
                                    Kotonoha_KtrfError *error) {
  if (!opened_ || out == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "session closed or back result pointer is null");
  }
  *out = BackResult{};
  int curRoute = 0;
  int curScene = 0;
  if (!state_.ReadCoordinate(&curRoute, &curScene, error))
    return false;
  if (CrossDaysBackRules::IsStartBoundary(curRoute, curScene)) {
    out->status = CrossDaysBackStatus::BoundaryStartOfGame;
    return CurrentScene(&out->scene, error);
  }

  // Fast transactional path when live history stack is populated: restores
  // predecessor session variables/node while preserving ALL global unlocks.
  if (backRules_.CanStepBack()) {
    const auto currentGlobals = state_.ExportGlobalIntegers();
    CrossDaysBackHistoryEntry prev{};
    if (!backRules_.Pop(&prev)) {
      out->status = CrossDaysBackStatus::BoundaryStartOfGame;
      return CurrentScene(&out->scene, error);
    }
    if (!state_.Restore(prev.sessionSnapshot, error))
      return false;
    for (const auto &kv : currentGlobals) {
      if (!state_.WriteGlobalInt(kv.first, kv.second, error))
        return false;
    }
    if (!Kotonoha_KtrfRouterActivateNode(&adapter_.router, prev.nodeIndex,
                                         error)) {
      return false;
    }
    out->status = CrossDaysBackStatus::SteppedBack;
    return CurrentScene(&out->scene, error);
  }

  // Authentic _GetBackScriptFile@8 CDBK rule table fallback (e.g., immediately
  // after loading a save slot or jumping via RouteMap checkpoint!).
  if (backRules_.HasRuleTable()) {
    return StepBackUsingRuleTableOnly(out, error);
  }

  out->status = CrossDaysBackStatus::BoundaryStartOfGame;
  return CurrentScene(&out->scene, error);
}

bool CrossDaysKtrfSession::StepBackUsingRuleTableOnly(
    BackResult *out, Kotonoha_KtrfError *error) {
  if (!opened_ || out == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "session closed or back result pointer is null");
  }
  *out = BackResult{};
  int curRoute = 0;
  int curScene = 0;
  if (!state_.ReadCoordinate(&curRoute, &curScene, error))
    return false;
  if (CrossDaysBackRules::IsStartBoundary(curRoute, curScene)) {
    out->status = CrossDaysBackStatus::BoundaryStartOfGame;
    return CurrentScene(&out->scene, error);
  }
  const CrossDaysBackRule *rule =
      backRules_.MatchRule(curRoute, curScene, state_);
  if (rule == nullptr) {
    out->status = CrossDaysBackStatus::Unresolved;
    return CurrentScene(&out->scene, error);
  }
  if (rule->terminal ||
      (rule->dstRoute == curRoute && rule->dstScene == curScene)) {
    // Retail self-loop fallback when BS* breadcrumb is absent (e.g., uninitialized
    // merge scene) or explicit terminal Back rule: treat as boundary safely.
    if (!CrossDaysBackRules::ApplyRuleEffects(*rule, &state_, error))
      return false;
    out->status = CrossDaysBackStatus::BoundaryStartOfGame;
    return CurrentScene(&out->scene, error);
  }

  const auto currentGlobals = state_.ExportGlobalIntegers();
  if (!CrossDaysBackRules::ApplyRuleEffects(*rule, &state_, error))
    return false;
  for (const auto &kv : currentGlobals) {
    if (!state_.WriteGlobalInt(kv.first, kv.second, error))
      return false;
  }

  CrossDaysKtrfScene target{};
  if (!ResolveCoordinate(rule->dstRoute, rule->dstScene, &target, error))
    return false;
  if (!ActivateNode(target.nodeIndex, rule->dstRoute, rule->dstScene,
                    &out->scene, error)) {
    return false;
  }
  out->status = CrossDaysBackStatus::SteppedBack;
  return true;
}

bool CrossDaysKtrfSession::ResolveCoordinate(int route, int scene,
                                             CrossDaysKtrfScene *outScene,
                                             Kotonoha_KtrfError *error) const {
  if (!opened_ || outScene == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "session closed or output scene is null");
  }
  const auto it = coordToNode_.find({route, scene});
  if (it == coordToNode_.end()) {
    return SetError(error, KOTONOHA_KTRF_ERROR_RANGE,
                    "Cross Days (route, scene) coordinate not found in KTRF");
  }
  Kotonoha_KtrfNodeView view{};
  if (!Kotonoha_KtrfGetNodeView(&adapter_, it->second, &view, error))
    return false;
  outScene->nodeIndex = view.node_index;
  outScene->resourceIndex = view.resource_index;
  outScene->route = route;
  outScene->scene = scene;
  outScene->episode = CrossDaysComputeEpisode(route, scene);
  outScene->sceneKey.assign(view.scene_key, view.scene_key_length);
  outScene->orsLogicalPath =
      "Script/" + outScene->sceneKey +
      CrossDaysKtrfRuntimeProfile().assetExtension;
  return true;
}

bool CrossDaysKtrfSession::ResolveCheckpoint(const std::string &spKey,
                                             CrossDaysKtrfScene *outScene,
                                             Kotonoha_KtrfError *error) const {
  if (!opened_ || outScene == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "session closed or output scene is null");
  }
  const auto persisted = persistedSpCheckpoints_.find(spKey);
  if (persisted != persistedSpCheckpoints_.end()) {
    *outScene = persisted->second.scene;
    return true;
  }
  if (persistedSpTableLoaded_) {
    return SetError(error, KOTONOHA_KTRF_ERROR_RANGE,
                    "Cross Days SP checkpoint not present in loaded SLog table");
  }
  const auto it = spCheckpoints_.find(spKey);
  if (it == spCheckpoints_.end()) {
    return SetError(error, KOTONOHA_KTRF_ERROR_RANGE,
                    "Cross Days SP checkpoint not found in KTRF CDSP table");
  }
  return ResolveCoordinate(it->second.route, it->second.scene, outScene, error);
}

bool CrossDaysKtrfSession::JumpToCheckpoint(const std::string &spKey,
                                            CrossDaysKtrfScene *outScene,
                                            Kotonoha_KtrfError *error,
                                            bool deferPersistedConsume) {
  const auto persisted = persistedSpCheckpoints_.find(spKey);
  if (persisted != persistedSpCheckpoints_.end()) {
    CrossDaysStateStore::Snapshot before{};
    if (!state_.Capture(&before, error))
      return false;
    for (const auto &flag : persisted->second.record.flags.entries) {
      if (!state_.ApplyPersistedFlag(flag, error)) {
        Kotonoha_KtrfError ignored{};
        (void)state_.Restore(before, &ignored);
        return false;
      }
    }
    const auto target = persisted->second.scene;
    if (!ActivateNode(target.nodeIndex, target.route, target.scene, outScene,
                      error)) {
      Kotonoha_KtrfError ignored{};
      (void)state_.Restore(before, &ignored);
      return false;
    }
    if (!deferPersistedConsume)
      ConsumePersistedSpCheckpointAndSuccessors(spKey);
    pendingHooks_.clear();
    pendingEndings_.clear();
    return true;
  }
  if (persistedSpTableLoaded_) {
    return SetError(error, KOTONOHA_KTRF_ERROR_RANGE,
                    "Cross Days SP checkpoint not present in loaded SLog table");
  }
  CrossDaysKtrfScene target{};
  if (!ResolveCheckpoint(spKey, &target, error))
    return false;
  // Clear live history stack on RouteMap jump (StepBack will cleanly use CDBK!)
  // and reset session flags while preserving global unlocks.
  const auto savedGlobals = state_.ExportGlobalIntegers();
  if (!state_.ClearSessionVariables(error))
    return false;
  for (const auto &kv : savedGlobals) {
    if (!state_.WriteGlobalInt(kv.first, kv.second, error))
      return false;
  }
  backRules_.Clear();
  pendingHooks_.clear();
  pendingEndings_.clear();
  return ActivateNode(target.nodeIndex, target.route, target.scene, outScene,
                      error);
}

void CrossDaysKtrfSession::ConsumePersistedSpCheckpointAndSuccessors(
    const std::string &spKey) {
  // Retail 0x41bd90 erases the selected RB-tree key and every lexical
  // successor only after 0x41a530 successfully applies flags and loads script.
  persistedSpCheckpoints_.erase(persistedSpCheckpoints_.lower_bound(spKey),
                                persistedSpCheckpoints_.end());
  const auto key16 = Kotonoha::Utf8ToUtf16(spKey);
  persistedSpRecords_.erase(
      std::remove_if(persistedSpRecords_.begin(), persistedSpRecords_.end(),
                     [&](const CrossDaysSLogRecord &record) {
                       return record.tag == 3 && record.secondary >= key16;
                     }),
      persistedSpRecords_.end());
}

void CrossDaysKtrfSession::ReplacePersistedSpCheckpoints(
    std::vector<CrossDaysSLogRecord> records,
    std::vector<PersistedSpCheckpoint> checkpoints) {
  persistedSpRecords_ = std::move(records);
  persistedSpCheckpoints_.clear();
  for (auto &checkpoint : checkpoints) {
    persistedSpCheckpoints_.insert_or_assign(checkpoint.key,
                                              std::move(checkpoint));
  }
  persistedSpTableLoaded_ = true;
}

bool CrossDaysKtrfSession::ResolveSceneKey(const std::string &sceneKey,
                                           CrossDaysKtrfScene *scene,
                                           Kotonoha_KtrfError *error) const {
  if (!opened_ || scene == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "session closed or scene output is null");
  }
  const auto it = sceneKeyToNode_.find(sceneKey);
  if (it == sceneKeyToNode_.end()) {
    return SetError(error, KOTONOHA_KTRF_ERROR_RANGE,
                    "Cross Days scene key not found in KTRF");
  }
  Kotonoha_KtrfNodeView view{};
  if (!Kotonoha_KtrfGetNodeView(&adapter_, it->second, &view, error))
    return false;
  scene->nodeIndex = view.node_index;
  scene->resourceIndex = view.resource_index;
  scene->sceneKey = sceneKey;
  scene->orsLogicalPath = "Script/" + sceneKey +
                          CrossDaysKtrfRuntimeProfile().assetExtension;
  scene->route = -1;
  scene->scene = -1;
  scene->episode = 0;
  return true;
}

bool CrossDaysKtrfSession::ActivateNode(std::uint32_t nodeIndex, int route,
                                        int scene, CrossDaysKtrfScene *outScene,
                                        Kotonoha_KtrfError *error) {
  if (!opened_) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "Cross Days KTRF session is not open");
  }
  if (!Kotonoha_KtrfRouterActivateNode(&adapter_.router, nodeIndex, error) ||
      !state_.WriteCoordinate(route, scene, error)) {
    return false;
  }
  if (outScene != nullptr) {
    return CurrentScene(outScene, error);
  }
  return true;
}

#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
bool CrossDaysKtrfSession::ResolveDebugNode(
    std::uint32_t nodeIndex, CrossDaysKtrfScene *out,
    Kotonoha_KtrfError *error) const {
  if (!opened_ || !out)
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "Cross Days debug node requires an open session");
  Kotonoha_KtrfNode node{};
  Kotonoha_KtrfNodeView view{};
  const char *id = nullptr;
  std::size_t len = 0;
  if (!Kotonoha_KtrfGetNode(&document_, nodeIndex, &node, error) ||
      !Kotonoha_KtrfGetNodeView(&adapter_, nodeIndex, &view, error) ||
      !Kotonoha_KtrfGetString(&document_, node.id_str, &id, &len, error))
    return false;
  if (view.kind != KOTONOHA_KTRF_NODE_SCENE || !view.scene_key)
    return SetError(error, KOTONOHA_KTRF_ERROR_FORMAT,
                    "Node is not a playable Cross Days scene");
  const std::string_view key(id, len);
  constexpr std::string_view prefix = "cd:node:r";
  const auto separator = key.find(":s", prefix.size());
  if (key.substr(0, prefix.size()) != prefix ||
      separator == std::string_view::npos)
    return SetError(error, KOTONOHA_KTRF_ERROR_FORMAT,
                    "Scene node has no Cross Days coordinate");
  const char *end = key.data() + key.size();
  int route = -1, scene = -1;
  const auto r = std::from_chars(key.data() + prefix.size(),
                                 key.data() + separator, route);
  const auto s = std::from_chars(key.data() + separator + 2, end, scene);
  if (r.ec != std::errc{} || r.ptr != key.data() + separator ||
      s.ec != std::errc{} || route < 0 || scene < 0 ||
      (s.ptr != end &&
       std::string_view(s.ptr, static_cast<std::size_t>(end - s.ptr))
               .substr(0, 5) != ":var_"))
    return SetError(error, KOTONOHA_KTRF_ERROR_FORMAT,
                    "Invalid Cross Days scene coordinate");
  out->nodeIndex = view.node_index;
  out->resourceIndex = view.resource_index;
  out->route = route;
  out->scene = scene;
  out->episode = CrossDaysComputeEpisode(route, scene);
  out->sceneKey.assign(view.scene_key, view.scene_key_length);
  out->orsLogicalPath = "Script/" + out->sceneKey +
                        CrossDaysKtrfRuntimeProfile().assetExtension;
  return true;
}

void CrossDaysKtrfSession::SwapDebugSession(
    CrossDaysKtrfSession &other) noexcept {
  using std::swap;
  swap(document_, other.document_);
  swap(adapter_, other.adapter_);
  swap(state_, other.state_);
  swap(backRules_, other.backRules_);
  swap(sceneKeyToNode_, other.sceneKeyToNode_);
  swap(coordToNode_, other.coordToNode_);
  swap(spCheckpoints_, other.spCheckpoints_);
  swap(persistedSpRecords_, other.persistedSpRecords_);
  swap(persistedSpCheckpoints_, other.persistedSpCheckpoints_);
  swap(persistedSpTableLoaded_, other.persistedSpTableLoaded_);
  swap(countedScriptKeys_, other.countedScriptKeys_);
  swap(pendingHooks_, other.pendingHooks_);
  swap(pendingEndings_, other.pendingEndings_);
  swap(opened_, other.opened_);
  auto rebind = [](CrossDaysKtrfSession &session) {
    if (!session.opened_)
      return;
    auto &a = session.adapter_;
    a.document = &session.document_;
    a.router.document = &session.document_;
    a.router.runtime.document = &session.document_;
    a.callbacks.userdata = &session;
    a.router.runtime.callbacks.userdata = &a;
    session.state_.adapter_ = &a;
  };
  rebind(*this);
  rebind(other);
}
#endif

bool CrossDaysKtrfSession::BindLocalizationNodes(
    CrossDaysLocalization *localization, std::size_t *boundCount,
    std::string *errorOut) const {
  if (!opened_ || localization == nullptr) {
    if (errorOut != nullptr)
      *errorOut = "KTRF session closed or localization pointer is null";
    return false;
  }
  std::size_t count = 0u;
  for (const auto &kv : sceneKeyToNode_) {
    const std::string logicalPath =
        "Script/" + kv.first + CrossDaysKtrfRuntimeProfile().assetExtension;
    int provisionalId = -1;
    if (!localization->RegisterProvisionalScriptId(logicalPath, &provisionalId,
                                                   errorOut)) {
      return false;
    }
    if (!localization->BindKtrfMigrationId(
            logicalPath, static_cast<int>(kv.second), errorOut)) {
      return false;
    }
    ++count;
  }
  if (boundCount != nullptr)
    *boundCount = count;
  return true;
}

std::size_t CrossDaysKtrfSession::CountReadProgressScripts(
    const std::unordered_set<std::string> &readKeys) const {
  std::size_t hits = 0u;
  for (const auto &key : countedScriptKeys_) {
    if (readKeys.find(key) != readKeys.end()) {
      ++hits;
    }
  }
  return hits;
}

} // namespace CrossDays
