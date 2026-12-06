#include <CrossDays/CrossDaysGameRuntime.hpp>

#if !defined(KOTONOHA_DISTRIBUTION_BUILD)

#include <Kotonoha/Filesystem/StoragePaths.hpp>
#include <Kotonoha/parsers/KtrfTyped.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace CrossDays {
namespace {

void Check(bool success, const Kotonoha_KtrfError &error) {
  if (!success)
    throw std::runtime_error(error.message[0] ? error.message
                                               : "Cross Days KTRF error");
}

std::string NodeId(const Kotonoha_KtrfDocument *doc, std::uint32_t index) {
  Kotonoha_KtrfNode node{};
  Kotonoha_KtrfError error{};
  const char *id = nullptr;
  std::size_t size = 0;
  Check(Kotonoha_KtrfGetNode(doc, index, &node, &error), error);
  Check(Kotonoha_KtrfGetString(doc, node.id_str, &id, &size, &error), error);
  return std::string(id, size);
}

// Resolve with the same path and extension precedence as the ORS player.
void AddSceneMedia(const CrossDaysScenePlayer &player,
                   const OrsScript &script,
                   std::vector<std::string> &assets) {
  const auto add = [&](const std::string &path,
                       const std::vector<std::string> &ext) {
    const auto id = player.ResolveMediaAssetId(path, ext);
    if (!id.empty() && std::find(assets.begin(), assets.end(), id) == assets.end())
      assets.push_back(id);
    return !id.empty();
  };
  for (const auto &ev : script.events) {
    switch (ev.kind) {
    case OrsCommandKind::CreateBG:
      add(ev.resourcePath, {".PNG", ".png", ".BMP", ".bmp"});
      break;
    case OrsCommandKind::PlayMovie:
      add(ev.resourcePath, {".WMV", ".wmv", ".MP4", ".mp4"});
      break;
    case OrsCommandKind::PlayVoice:
    case OrsCommandKind::PlaySe:
      add(ev.resourcePath, {".OGG", ".ogg", ".WAV", ".wav"});
      break;
    case OrsCommandKind::PlayBgm: {
      const bool intro = add(ev.resourcePath + "_INT", {".OGG", ".ogg"});
      const bool loop = add(ev.resourcePath + "_LOOP", {".OGG", ".ogg"});
      if (!intro && !loop)
        add(ev.resourcePath, {".OGG", ".ogg"});
      break;
    }
    default:
      break;
    }
  }
}

} // namespace

std::vector<Kotonoha::DebugNode> CrossDaysGameRuntime::debugNodes() const {
  std::vector<Kotonoha::DebugNode> result;
  const auto *doc = session_.Document();
  if (!doc)
    return result;
  const auto *nodes = Kotonoha_KtrfFindSection(doc, "NODE");
  if (!nodes)
    return result;
  result.reserve(nodes->item_count);
  for (std::uint32_t i = 0; i < nodes->item_count; ++i) {
    CrossDaysKtrfScene scene{};
    Kotonoha_KtrfError error{};
    if (!session_.ResolveDebugNode(i, &scene, &error))
      continue;
    result.push_back({std::to_string(i), scene.sceneKey + " | " + NodeId(doc, i),
                      {scene.orsLogicalPath}});
  }
  return result;
}

std::optional<std::vector<std::string>>
CrossDaysGameRuntime::debugNodeAssets(const std::string &id) const {
  if (!scenePlayer_ || !assets_)
    return std::nullopt;
  std::uint32_t index = KOTONOHA_KTRF_NULL_INDEX;
  const auto parsed = std::from_chars(id.data(), id.data() + id.size(), index);
  if (parsed.ec != std::errc{} || parsed.ptr != id.data() + id.size())
    return std::nullopt;
  CrossDaysKtrfScene scene{};
  Kotonoha_KtrfError error{};
  Check(session_.ResolveDebugNode(index, &scene, &error), error);
  std::vector<std::string> result{scene.orsLogicalPath};
  if (scenePlayer_->IsLoaded() &&
      CrossDaysLocalization::NormalizeScriptKey(scene.orsLogicalPath) ==
          CrossDaysLocalization::NormalizeScriptKey(
              scenePlayer_->NarrativeState().scriptLogicalPath)) {
    AddSceneMedia(*scenePlayer_, scenePlayer_->Script(), result);
  } else {
    const auto resolved = scenePlayer_->ResolveMediaAssetId(
        scene.orsLogicalPath, {".ORS", ".ors"});
    if (resolved.empty())
      throw std::runtime_error("Cannot resolve node ORS: " + scene.orsLogicalPath);
    const auto bytes = assets_->read(resolved);
    OrsScript script;
    OrsParseError parseError;
    if (!CrossDaysOrsParser::ParseCp932Bytes(bytes.data(), bytes.size(),
                                             &script, &parseError))
      throw std::runtime_error("Cannot parse node ORS: " + parseError.message);
    AddSceneMedia(*scenePlayer_, script, result);
  }
  return result;
}

void CrossDaysGameRuntime::FinishDebugNavigation(
    const CrossDaysKtrfScene &scene) {
  gameplayTransition_ = {};
  menuAnim_ = {};
  ResetChoiceOverlayImmediate();
  scenePlayer_->ClearAllPauseHolds();
  pausedByFocusLoss_ = false;
  manualNavPauseHoldActive_ = false;
  backDoublePressArmed_ = false;
  playbackSpeedIndex_ = 0;
  scenePlayer_->SetPlaybackRate(1.0);
  if (persistence_)
    scenePlayer_->SetCurrentSceneAlreadyRead(
        persistence_->IsScriptRead(scene.sceneKey));
  telopActive_ = false;
  telopElapsedSec_ = 0.0;
  menuBarOpen_ = false;
  menuBarOpenedByHover_ = false;
  menuBarFadeAlpha_ = 0.0f;
  returnScreen_ = InteractiveScreen::Title;
  statusBanner_ = "Debug scene " + scene.sceneKey;
  lastError_.clear();
  CompleteScreenNavigationImmediate(InteractiveScreen::Playing, screen_);
  SetState(Kotonoha::GameState::Gameplay);
  scenePlayer_->Advance(engine_->GetRenderer(), 0.0);
  SyncChoiceOverlayOnActivate();
  SyncEnginePause();
  lastTickNs_ = SDL_GetTicksNS();
}

void CrossDaysGameRuntime::debugJumpToNode(const std::string &id) {
  if (!bridge_ || !scenePlayer_ || !engine_ || !session_.IsOpen())
    throw std::logic_error("Cross Days routing is not initialized");
  if (bridge_->IsReplayActive())
    throw std::logic_error("Exit Replay before jumping to a story node");
  if (id.empty())
    throw std::invalid_argument("Select a Cross Days scene node");

  std::uint32_t index = KOTONOHA_KTRF_NULL_INDEX;
  Kotonoha_KtrfError error{};
  const auto numeric =
      std::from_chars(id.data(), id.data() + id.size(), index);
  if (numeric.ec != std::errc{} ||
      numeric.ptr != id.data() + id.size()) {
    if (id.find_first_not_of("0123456789") == std::string::npos)
      throw std::out_of_range("Cross Days node index");
    if (id.compare(0, 8, "cd:node:") == 0) {
      const auto *doc = session_.Document();
      const auto *nodes = Kotonoha_KtrfFindSection(doc, "NODE");
      index = KOTONOHA_KTRF_NULL_INDEX;
      if (nodes) {
        for (std::uint32_t i = 0; i < nodes->item_count; ++i) {
          if (NodeId(doc, i) == id) {
            index = i;
            break;
          }
        }
      }
    } else {
      CrossDaysKtrfScene resolved{};
      Check(session_.ResolveSceneKey(id, &resolved, &error), error);
      index = resolved.nodeIndex;
    }
  }
  CrossDaysKtrfScene target{};
  Check(session_.ResolveDebugNode(index, &target, &error), error);
  std::string loadError;
  if (!bridge_->DebugLoadNode(target, true, &loadError))
    throw std::runtime_error(loadError);
  uiModels_.ClearBackLog();
  FinishDebugNavigation(bridge_->ActiveScene());
}

void CrossDaysGameRuntime::debugRestartScene() {
  if (!bridge_ || !scenePlayer_ || !engine_ || !scenePlayer_->IsLoaded() ||
      screen_ != InteractiveScreen::Playing)
    throw std::logic_error("There is no active Cross Days scene to restart");
  if (bridge_->IsReplayActive())
    throw std::logic_error("Exit Replay before restarting a story scene");
  // Retain exact physical node and runtime coordinate, even for variant nodes.
  CrossDaysKtrfScene current{};
  Kotonoha_KtrfError error{};
  Check(session_.CurrentScene(&current, &error), error);
  std::string loadError;
  if (!bridge_->DebugLoadNode(current, false, &loadError))
    throw std::runtime_error(loadError);
  FinishDebugNavigation(bridge_->ActiveScene());
}

bool CrossDaysGameRuntime::hasCustomKtrf() const { return true; }

void CrossDaysGameRuntime::loadKtrf(const std::string &path) {
  if (!bridge_ || !scenePlayer_ || !engine_ || !session_.IsOpen())
    throw std::logic_error("Cross Days routing is not initialized");
  if (bridge_->IsReplayActive())
    throw std::logic_error("Exit Replay before replacing the story graph");

  CrossDaysKtrfSession candidate;
  Kotonoha_KtrfError error{};
  Check(candidate.OpenFile(path.c_str(), false, &error), error);
  CrossDaysKtrfScene start{};
  Check(candidate.ResetNewGame(&start, &error), error);
  // The Cross Days coordinate index and Back rules need real route IDs.
  const auto *nodes = Kotonoha_KtrfFindSection(candidate.Document(), "NODE");
  if (nodes) {
    for (std::uint32_t i = 0; i < nodes->item_count; ++i) {
      Kotonoha_KtrfNodeView view{};
      Check(Kotonoha_KtrfGetNodeView(candidate.Adapter(), i, &view, &error),
            error);
      if (view.kind != KOTONOHA_KTRF_NODE_SCENE)
        continue;
      CrossDaysKtrfScene target{};
      Check(candidate.ResolveDebugNode(i, &target, &error), error);
    }
  }
  for (const auto &global : session_.State().ExportGlobalIntegers()) {
    Check(candidate.State().WriteGlobalInt(global.first, global.second, &error),
          error);
  }

  // Candidate is fully parsed, initialized and bound before swapping. Keep the
  // old graph alive until the incoming ORS has loaded successfully.
  CrossDaysLocalization candidateLocalization = localization_;
  CrossDaysLocalization replacementBindings;
  std::string loadError;
  if (!candidate.BindLocalizationNodes(&replacementBindings, nullptr,
                                      &loadError) ||
      !candidateLocalization.AdoptDebugScriptIdentities(replacementBindings,
                                                        &loadError))
    throw std::runtime_error(loadError);
  session_.SwapDebugSession(candidate);
  using std::swap;
  swap(localization_, candidateLocalization);
  bool loaded = false;
  try {
    loaded = bridge_->DebugLoadCurrentScene(&loadError);
  } catch (...) {
    swap(localization_, candidateLocalization);
    session_.SwapDebugSession(candidate);
    throw;
  }
  if (!loaded) {
    swap(localization_, candidateLocalization);
    session_.SwapDebugSession(candidate);
    throw std::runtime_error(loadError);
  }
  uiModels_.ClearBackLog();
  FinishDebugNavigation(bridge_->ActiveScene());
}

void CrossDaysGameRuntime::dumpKtrf(const std::string &path) const {
  const auto *doc = session_.Document();
  if (!doc || !doc->bytes || doc->size == 0)
    throw std::logic_error("No Cross Days KTRF document is loaded");
  const std::filesystem::path output(path);
  if (output.empty() || output.extension() != ".ktnroute")
    throw std::invalid_argument("Choose a new .ktnroute output file");
  // Never overwrite any route or other existing file from the DEV applet.
  // This also protects the immutable laboratory baseline from aliases.
  std::error_code ec;
  if (std::filesystem::exists(output, ec) || ec)
    throw std::runtime_error("KTRF dump requires a new output path");
  Kotonoha::writeTextFileAtomically(
      path, std::string(reinterpret_cast<const char *>(doc->bytes), doc->size));
}

bool CrossDaysGameRuntime::usesTimedNodeClock() const { return true; }

std::optional<double> CrossDaysGameRuntime::debugNodeSeconds() const {
  if (screen_ == InteractiveScreen::Playing && scenePlayer_ &&
      scenePlayer_->IsLoaded())
    return scenePlayer_->PositionSeconds();
  return std::nullopt;
}

bool CrossDaysGameRuntime::advanceStoryTime(double seconds) {
  if (!std::isfinite(seconds) || seconds <= 0.0 || seconds > 60.0)
    return false;
  if (!engine_ || !scenePlayer_ || screen_ != InteractiveScreen::Playing ||
      !scenePlayer_->IsLoaded() || IsInputLockedByTransition())
    return false;

  // Forward stepping must execute native ordered ORS events. Seek() resets
  // recorded choices and is consequently unsuitable for a forward debug step.
  // Release only the engine's pause hold, never native modal/focus/manual holds.
  const auto hold = CrossDaysScenePlayer::PauseReason::EngineDebug;
  scenePlayer_->ReleasePauseHold(hold);
  if (scenePlayer_->IsPaused()) {
    SyncEnginePause();
    return false;
  }
  const auto generation = scenePlayer_->SceneLoadGeneration();
  double remaining = seconds;
  try {
    while (remaining > 1e-8 && screen_ == InteractiveScreen::Playing &&
           scenePlayer_->IsLoaded() && !IsInputLockedByTransition() &&
           scenePlayer_->SceneLoadGeneration() == generation) {
      if (scenePlayer_->IsPaused())
        break;
      const double amount = std::min(remaining, 1.0 / 24.0);
      const double rate = scenePlayer_->PlaybackRate();
      if (!std::isfinite(rate) || rate <= 0.0)
        break;
      StepSimulation(amount / rate);
      remaining -= amount;
    }
  } catch (...) {
    SyncEnginePause();
    throw;
  }
  SyncEngineGameState();
  SyncEnginePause();
  lastTickNs_ = SDL_GetTicksNS();
  return remaining < seconds;
}

bool CrossDaysGameRuntime::AdvanceDebugEvent() {
  if (!scenePlayer_ || !scenePlayer_->IsLoaded() ||
      screen_ != InteractiveScreen::Playing)
    return false;
  const double position = scenePlayer_->PositionSeconds();
  double target = scenePlayer_->DurationSeconds();
  // An unresolved prompt is an input boundary, not a dialogue cue. A
  // deliberate timed step can still advance its authored timeout.
  const auto &choice = scenePlayer_->NarrativeState().activeChoice;
  if (choice.active && !scenePlayer_->HasRecordedChoiceDecision())
    throw std::logic_error("Resolve the active choice or use a timed step");
  for (const auto &event : scenePlayer_->Script().events) {
    if (!event.hasStartTick)
      continue;
    switch (event.kind) {
    case OrsCommandKind::PrintText:
    case OrsCommandKind::SetSELECT:
    case OrsCommandKind::CreateBG:
    case OrsCommandKind::PlayMovie:
    case OrsCommandKind::PlayVoice:
    case OrsCommandKind::PlayBgm:
    case OrsCommandKind::PlaySe:
    case OrsCommandKind::BlackFade:
    case OrsCommandKind::WhiteFade:
    case OrsCommandKind::Next:
    case OrsCommandKind::Exit:
    case OrsCommandKind::EndRoll: {
      const double at = CrossDaysOrsParser::TickToSeconds(event.startTick);
      if (at > position + 1e-7)
        target = std::min(target, at);
      break;
    }
    default:
      break;
    }
  }
  return advanceStoryTime(
      std::clamp(target - position, 1.0 / 24.0, 60.0));
}

} // namespace CrossDays

#endif
