#pragma once

#include <Kotonoha/Prefetch/Prefetch.hpp>
#include <Kotonoha/core/AssetProvider.hpp>
#include <Kotonoha/core/Scene.hpp>
#include <Kotonoha/localization/Translation.hpp>
#include <Kotonoha/integrations/RichPresence.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Kotonoha {

class Engine;
class SplashScreen;
class SplashChainloader;

enum class GameState { Splash, Menu, Gameplay };

struct DebugNode {
  std::string id;
  std::string label;
  std::vector<std::string> assets;
};

struct DebugAudioAsset {
  std::string id;
  std::string character;
  std::string text;
};

// Window/taskbar icon description resolved once by Engine when the SDL window
// is created. `assetId` goes through AssetProvider (so overlays and caching
// work, matching the public asset API); `path` is a direct filesystem path.
// Both may be supplied: the engine tries the asset id first and falls back to
// the path, then to the shared engine brand icon.
struct WindowIcon {
  std::string assetId;
  std::filesystem::path path;
};

class Runtime {
public:
  const std::string name;
  const std::string version;
  const std::string identify;

protected:
  GameState currentState = GameState::Splash;

  // REA-identified logo/icon file name supplied by a game port. Resolved from
  // that game's local game-assets directory first, then from engine assets.
  // No commercial binary is versioned: the port only names the file.
  std::string windowIconAssetName_;

  // Vetores de cenas divididos por estado
  std::vector<Scene *> splashScenes;
  std::vector<Scene *> menuScenes;
  std::vector<Scene *> gameplayScenes;

  // Cross-port predictive prefetch. The Scheduler runs as a manifest-driven
  // dispatcher: only hints built from preload.json's `nodes` graph can become
  // backend requests. Every dispatched id is therefore a real
  // FetchAssetProvider asset path, never a debugNode()/"8005:1505" label.
  Prefetch::Scheduler prefetchScheduler_;
  Prefetch::WasmBackend wasmPrefetchBackend_;
#if !defined(__EMSCRIPTEN__)
  Prefetch::NativeBackend nativePrefetchBackend_;
#endif
  std::string lastPredictiveNode_;
  std::size_t predictiveTransitions_ = 0;
  // First-run manifest seed ("*") is used once for unrecognized labels.
  bool manifestSeedDispatched_ = false;
  // An authored preload.json owns predictive scene loading in JavaScript:
  // it knows the recorded byte ranges and the weighted `next` edges. The
  // C++ Scheduler then only keeps transition state (no duplicate HTTP burst).
  // Without a guide, the manifest seed is dispatched by the Scheduler.
  bool authoredPrefetchGraph_ = false;
  // Keys of the `nodes` map published by KotonohaPreloadCache.js.
  std::unordered_set<std::string> recognizedPrefetchNodes_;

  // Publishes one story transition. Always notifies the browser cache (its
  // recorder keeps building future preload.json guides); observes the C++
  // Scheduler only when the id is a recognized graph node. Called by update().
  void publishPredictiveNode(std::string node);
  // Parses the compact graph exported by the JS preload cache and registers
  // node -> asset hints. Pure C++ so native tests can exercise the integration.
  // `authored` marks a preload.json graph (JS owns dispatch); the default seed
  // graph keeps the existing C++ dispatch behaviour.
  void registerPrefetchGraph(std::string_view graph, bool authored = false);

private:
  std::unique_ptr<SplashChainloader> splash;
  Engine *splashEngine = nullptr;

  // Engine-owned startup splash gate. These hooks are deliberately non-virtual
  // so no port can bypass the shared splash by overriding init()/initSplash().
  Engine *pendingInitEngine_ = nullptr;
  bool pendingInit_ = false;
  bool engineSplashActive_ = false;
  GameState startupState_ = GameState::Splash;
  // Set only while the deferred init is dispatching: the base initSplash()
  // hook must not register a second copy of the shared splash scene.
  bool suppressInitSplashScene_ = false;

  // Builds the shared splash scene without dispatching to the virtual hook.
  void installEngineSplashScene(Engine &engine);

public:
  Runtime(std::string name, std::string version, std::string identify);
  virtual ~Runtime();
  // Called by a port with the icon file that the original game actually uses
  // (e.g. "snowrad.ico"). Resolution stays in the engine; passing an empty
  // name restores the shared brand fallback.
  void setWindowIconAsset(std::string name) {
    windowIconAssetName_ = std::move(name);
  }
  // Resolves one REA-identified icon name through the game's local assets,
  // then engine assets, generic candidates and the shared brand fallback.
  // Ports may call this from windowIcon() without duplicating any loading.
  WindowIcon windowIconFor(const std::string &name) const;
  // Engine-owned prefetch wiring. Called by Engine after runtime.init() and
  // once per frame, so ports with custom init/update loops still publish a
  // stable node and install the authored/preload graph before play starts.
  void installPrefetch();
#if !defined(__EMSCRIPTEN__)
  // Binds the bounded native worker and registers the first asset IDs as a
  // one-shot manifest seed. Games may call prefetchAsset() for precise hints.
  void installNativePrefetch(const std::vector<std::string> &assetIds,
                             Prefetch::NativeBackend::Warmer warmer);
  void prefetchAsset(const std::string &id);
#endif
  void publishCurrentPredictiveNode();
  // Native script menus may poll pointer-down and pointer-up on different
  // frames.
  virtual bool continuousTouch() const { return false; }
  // Games with a native, authored mobile menu button can own rendering and
  // activation rather than using the engine's generic InGameMenu component.
  virtual bool ownsMobileMenuButton() const { return false; }
  virtual bool preferExclusiveFullscreen() const { return false; }

  // Engine-owned startup splash. beginEngineSplash() shows the shared brand
  // splash and defers the port's init() until it finishes; pumpEngineSplash()
  // advances the scene and runs that deferred init exactly once. Ports with a
  // custom splash of their own can query deferringEngineSplash() to avoid
  // showing the shared image twice.
  void beginEngineSplash(Engine &engine);
  void pumpEngineSplash();
  // Explicit startup completion for headless callers and deterministic tests.
  void finishEngineSplash();
  bool engineSplashActive() const { return engineSplashActive_; }
  void renderEngineSplash(RendererRef renderer, float scale);
  void releaseEngineSplashRendererResources();
  void handleEngineSplashEvent(EventRef event);
  bool deferringEngineSplash() const { return suppressInitSplashScene_; }

  // Ciclo de inicialização
  virtual void init(Engine &engine);
  virtual void initGlobal(Engine &engine);
  // Default: the engine splash (splashPictures()); when it ends the runtime
  // switches to GameState::Menu.
  virtual void initSplash(Engine &engine);
  // Splash media shown by the default splash. The first matching asset among
  // SPLASH.MP4, SPLASH.MOV, SPLASH.WEBM, and SPLASH.PNG is used unless
  // overridden. Videos play their embedded audio when present.
  virtual std::vector<std::filesystem::path> splashPictures() const;
  // Optional per-game window icon. Default: a game-named icon under the
  // engine assets ("icons/<game>.png", with an optional "-64" high-DPI
  // variant), falling back to the shared "icon.png" brand asset. Games with
  // their own icon override this and return either an AssetProvider id or a
  // filesystem path; Engine owns the single SDL_SetWindowIcon call.
  virtual WindowIcon windowIcon() const;
  virtual void initMenu(Engine &engine);
  virtual void initGameplay(Engine &engine);

  // Ciclos de renderização divididos
  virtual void render(RendererRef renderer, float scale);
  virtual void renderSplash(RendererRef renderer, float scale);
  virtual void renderMenu(RendererRef renderer, float scale);
  virtual void renderGameplay(RendererRef renderer, float scale);

  virtual void update();
  virtual bool onEvent(EventRef event);
  virtual bool onScreenEvent(EventRef event);
  virtual std::string diagnostic() const { return {}; }
  // Human-readable title of the currently loaded game when known from game
  // metadata or scripts (e.g. Gameexe.ini #CAPTION, System.title, system.ini
  // title, script caption, EditionTitle). Empty defers to EngineOptions::gameTitle
  // (for generic multi-game runtimes) and then Runtime::name.
  virtual std::string gameTitle() const { return {}; }
  // True when Runtime::name identifies a generic multi-game engine rather than
  // a single specific game. When true, Engine prefers an external launcher or
  // folder title over Runtime::name whenever gameTitle() is empty.
  virtual bool hasGenericRuntimeName() const { return false; }
  // Optional Discord Rich Presence data supplied by the running game. The
  // Engine owns the session and never publishes paths, saves or dialogue.
  virtual Integrations::PresenceDescriptor presenceDescriptor() const {
    return {Integrations::kDefaultDiscordApplicationId, {}, name};
  }
  virtual std::string_view presenceDetails() const { return {}; }
  virtual bool handleNewGameAction() { return false; }
  virtual bool handleAdvanceAction() { return false; }
  virtual bool advanceStoryTime(double) { return false; }
  virtual bool handleBackAction() { return false; }
  virtual bool handleBacklogAction() { return false; }
  virtual void renderScreen(RendererRef renderer, float scale);
  virtual void renderBackground(RendererRef renderer, float scale);
  // Games with scene transactions can retain the fully composed Novel raster
  // in an engine-owned target. Readiness means a primary image/video drew.
  virtual bool useOwnedNarrativeTarget() const { return false; }
  // Keep SDL_ttf dialogue at native output resolution, even when the user
  // requests a reduced intermediate render scale for game imagery.
  virtual bool requiresNativeTextResolution() const { return false; }
  // Optional game-authored vertical presentation inside the normal Novel
  // canvas. 1.0 fills the fitted canvas; e.g. 0.75 keeps the whole frame but
  // compresses it into the centered 75%, leaving black bands above/below.
  // The physical window and generic engine Settings UI remain unchanged.
  virtual float narrativePresentationHeightScale() const { return 1.0f; }
  virtual bool narrativeFrameDrawable() const { return false; }
  virtual bool narrativeBoundaryFrame() const { return false; }
  virtual std::string narrativeVisualOwner() const { return {}; }
  // Called on the Novel target after an outgoing frame has been composed.
  // Native/modal overlays stay above a retained narrative surface.
  virtual void renderNarrativeOverlay(RendererRef, float) {}
  virtual bool devPauseRequested() const { return false; }
  virtual bool devConsumeStep() { return false; }
  virtual void devIdle() {}
  virtual void devControlPump(RendererRef) {}
  virtual void devInputProcessed(EventRef) {}
  // Native game options can hide forced subtitles independently of the
  // engine-wide setting. Other games allow them by default.
  virtual bool allowForcedSubtitles() const { return true; }
  // Novel-space UI, drawn after story content and forced subtitles.
  virtual void renderOverlay(RendererRef renderer, float scale);
  virtual void saveGame(const std::string &path);
  virtual void loadGame(const std::string &path);

  // Game texts by translation route (the Translation section id), for
  // Engine::dumpTranslation. Games with their own script formats return their
  // texts here and look them up with Engine::GetTranslation().text(route, ...).
  virtual Translation::SourceTexts translationSources() const { return {}; }

  virtual int translationRoute() const;
  // Original keys currently presented by a native script runtime. Used to
  // follow the exact dialogue/choice in the live translation editor.
  virtual std::vector<std::string> activeTranslationKeys() const { return {}; }
  virtual std::vector<int> translationRoutes() const { return {}; }
  virtual std::vector<std::string> translationTexts(int route) const {
    auto sources = translationSources();
    auto found = sources.find(route);
    return found == sources.end() ? std::vector<std::string>{}
                                  : std::move(found->second);
  }

  // Current story position of games with their own interpreter (script,
  // label, route...), shown as the node by the debug overlay and MCP. Empty
  // means the engine VNManager node is used. The engine's event clock resets
  // whenever this position changes.
  virtual std::string debugNode() const { return {}; }
  // Exact identity in debugNodes(), independent of subtitle/asset scene keys.
  virtual std::string debugNodeSelectionId() const { return debugNode(); }
  // Preserve upstream dialogue accessors for native script runtimes.
  // Kirikiri, Luca System and PMAIL override these to expose their current
  // dialogue to the engine without requiring a VNTextBox update.
  virtual std::string dialogueText() const { return {}; }
  virtual std::string dialogueSpeaker() const { return {}; }
  // Optional stable identity for the shared node clock. Native interpreters
  // can keep one clock across multiple instruction positions in a node; an
  // empty key uses debugNode() as the clock identity.
  virtual std::string nodeClockKey() const { return {}; }
  // Timed native scripts expose their own node clock. Standard interpreters
  // use the engine clock, keyed by debugNode() or nodeClockKey().
  virtual bool usesTimedNodeClock() const { return false; }
  virtual std::optional<double> debugNodeSeconds() const {
    return std::nullopt;
  }
  virtual std::vector<DebugNode> debugNodes() const { return {}; }
  // When native scripts expose a scenario-specific node catalog, this key
  // changes as the active scenario changes. Empty means static/no automatic
  // refresh, keeping expensive catalogs lazy for other ports.
  virtual std::string debugNodeCatalogKey() const { return {}; }
  // Expensive native asset references can be resolved for the selected node
  // alone. nullopt preserves the assets provided by the existing node list.
  virtual std::optional<std::vector<std::string>>
  debugNodeAssets(const std::string &) const { return std::nullopt; }
  // Logical audio IDs belonging to the active scene. Archive runtimes can
  // expose virtual IDs that do not exist as loose files.
  virtual std::vector<DebugAudioAsset> debugSceneAudio() { return {}; }
  virtual std::optional<AudioClip> debugOriginalAudio(const std::string &) {
    return std::nullopt;
  }
  // Lets runtimes discard media prepared before a debug tool changed the
  // engine's mounted overlay.
  virtual void debugOverlayAssetChanged(const std::string &) {}
  // Games with an explicit profile directory can keep authoring output in
  // that same profile, including when a test uses an isolated Documents root.
  virtual std::filesystem::path debugAssetOverlayDirectory() const { return {}; }
  virtual void debugJumpToNode(const std::string &) {
    throw std::runtime_error("This runtime does not support node jumps");
  }
  virtual void debugRestartScene() {
    const auto current = debugNode();
    if (current.empty())
      throw std::runtime_error("There is no active scene to restart");
    debugJumpToNode(current);
  }
  virtual bool hasCustomKtrf() const { return false; }
  virtual void loadKtrf(const std::string &) {
    throw std::runtime_error("This runtime does not support custom KTRF");
  }
  virtual void dumpKtrf(const std::string &) const {
    throw std::runtime_error("This runtime does not support custom KTRF");
  }

  // Size of the logical render area (novel space) for this game. Engine
  // components are fitted into it from the 1280x720 design space.
  virtual SDL_Point viewport() const { return {1280, 720}; }
  // Games may map their complete authored grid to the whole native output.
  virtual SDL_RendererLogicalPresentation novelLogicalPresentation() const {
    return SDL_LOGICAL_PRESENTATION_LETTERBOX;
  }
  // Logical size a Novel scene draws in; it is fitted into viewport().
  // Default: the 1280x720 design space for engine components, the viewport
  // itself for the rest. Games override it for their native resolution.
  virtual SDL_FPoint sceneSize(const Scene &scene) const;
  // Renders / dispatches one Novel scene inside its sceneSize() frame.
  virtual void renderScene(Scene &scene, RendererRef renderer, float scale) const;
  bool dispatchEvent(Scene &scene, EventRef event) const;

  GameState GetState() const { return currentState; }
  void SetState(GameState newState) { currentState = newState; }

  // Adiciona a cena ao vetor correspondente ao estado especificado
  void AddScene(Scene *scene, GameState state) {
    if (!scene)
      return;
    switch (state) {
    case GameState::Splash:
      splashScenes.push_back(scene);
      break;
    case GameState::Menu:
      menuScenes.push_back(scene);
      break;
    case GameState::Gameplay:
      gameplayScenes.push_back(scene);
      break;
    }
  }

  // Adiciona a cena ao vetor do estado atual (ou a todos no initGlobal)
  void AddScene(Scene *scene) { AddScene(scene, currentState); }

  // Registra uma cena de jogo em todos os estados.
  void AddGlobalScene(Scene *scene) {
    if (!scene)
      return;
    splashScenes.push_back(scene);
    menuScenes.push_back(scene);
    gameplayScenes.push_back(scene);
  }

  void ClearScenes() {
    splashScenes.clear();
    menuScenes.clear();
    gameplayScenes.clear();
  }

  const std::vector<Scene *> &GetScenes(GameState state) const {
    switch (state) {
    case GameState::Splash:
      return splashScenes;
    case GameState::Menu:
      return menuScenes;
    case GameState::Gameplay:
      return gameplayScenes;
    }
    throw std::invalid_argument("Unknown game state");
  }

  const std::vector<Scene *> &GetActiveScenes() const {
    return GetScenes(currentState);
  }

  // Engine-wide pause, including debug, settings, MCP and active scene modals.
  bool isStoryPaused() const;
  bool hasPausingScene() const {
    for (const auto *scene : GetActiveScenes())
      if (scene && scene->pausesStory())
        return true;
    return false;
  }

  void RemoveScene(Scene *scene) {
    if (!scene)
      return;

    auto remove_from = [scene](std::vector<Scene *> &scenes) {
      scenes.erase(std::remove(scenes.begin(), scenes.end(), scene),
                   scenes.end());
    };

    remove_from(splashScenes);
    remove_from(menuScenes);
    remove_from(gameplayScenes);
  }

  // Stable identity published to the prefetch system. Declared last to keep
  // the virtual table layout compatible with already-built game modules.
  virtual std::string predictiveNode() const;
  // A supplied list is authoritative for this node's speculative dependencies.
  // nullopt lets the browser use an externally authored or recorded graph.
  virtual std::optional<std::vector<std::string>> predictiveAssets() const {
    return std::nullopt;
  }
};

} // namespace Kotonoha
