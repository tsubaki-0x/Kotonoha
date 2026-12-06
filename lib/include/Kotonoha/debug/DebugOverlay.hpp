#pragma once
#include <Kotonoha/events/InputActions.hpp>

#include <Kotonoha/core/Clock.hpp>
#include <Kotonoha/core/SDL.hpp>
#include <Kotonoha/localization/Translation.hpp>
#include <Kotonoha/media/SaveImage.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace Kotonoha {

class Engine;
class AudioChannel;
class VoiceDubbingApplet;
struct DebugNode;
namespace ImGuiTheme {
class ShaderFilePicker;
}

struct DebugSettings {
  // The HUD is opt-in: the shipped game presentation must be clean by default.
  // F9 / F8 still toggle these overlays for debugging and development builds.
  bool showFPS = false;
  bool showNodeClock = false;
  bool ignorePause = false;
  std::string fpsLabel = "FPS";
  std::string nodeLabel = "Node";
  std::string clockLabel = "Event clock";
};

class DebugOverlay {
  Engine &engine;
  TouchPointer touchPointer;
  DebugSettings settings;
  bool visible = false;
  Clock frameClock;
  double elapsed = 0, frames = 0, fps = 0;
  float contentScale = 0;
  float upscaleFactor = 1;
  int selectedNode = -1;
  char exportPath[1024] = "translation.json";
  std::string status;
  bool statusError = false;
  char logFilter[128]{};
  int minimumLogPriority = SDL_LOG_PRIORITY_INFO;
  bool followLogs = true;
  std::unique_ptr<ImGuiTheme::ShaderFilePicker> shaderPicker;
  std::unique_ptr<VoiceDubbingApplet> dubbingApplet;
  char ktrfPath[1024] = "story.ktnroute";
  std::string selectedRuntimeNode;
  char runtimeNodeFilter[64]{};
  // Node lists are expensive (whole KTRF graphs); refreshed on demand only.
  std::vector<DebugNode> cachedRuntimeNodes, cachedEngineNodes;
  bool nodesStale = true;
  std::string lastNodeCatalogKey;
  std::string cachedAssetNode;
  std::vector<std::string> cachedNodeAssets;
  void refreshNodes();
  char assetPath[1024]{};
  std::string previewAsset;
  std::string previewError;
  bool dumpOriginalAsset = false;
  std::string assetDumpStatus;
  bool assetDumpError = false;
  float previewSeconds = 0;
  TexturePtr previewTexture;
  AudioStreamPtr previewAudio;
  std::shared_ptr<AudioChannel> previewChannel;
  std::vector<std::string> browsedAssets;
  bool showAssetTextViewer = false;
  std::string textAssetId;
  std::vector<Uint8> textAssetBytes;
  std::string textAssetContent;
  std::string textAssetError;
  int textAssetEncoding = 0;
  bool textAssetTruncated = false;
  bool showTranslationWindow = false;
  bool showOptionsWindow = false;
  bool showDubbingWindow = false;
  bool showInfoWindow = false;
  bool showInspectorWindow = false;
  std::string lastRuntimeNode;
  std::string selectedTransNodeStr;
  bool followActiveTranslation = false;
  bool scrollActiveTranslation = false, scrollActiveTranslationNode = false;
  std::string trackedTranslationNode, trackedTranslationKey;
  std::vector<std::string> availableVNFonts;
  std::vector<std::string> availableUIFonts;
  std::string uiFontDraft;
  std::string loadedFontPath;
  bool uiFontDraftReady = false;
  char transSearchFilter[128]{};
  Translation::SourceTexts cachedManagerSources;
  Translation::SourceTexts cachedRuntimeSources;
  std::vector<std::string> cachedAllNodeKeys;
  bool transSourcesStale = true;
  std::string lastTranslationCatalogKey;
  void refreshTranslationSources();
  void drawKtrfTools();
  void drawRuntimeNodes(const std::vector<DebugNode> &nodes);
  void drawAssets(const std::vector<std::string> &assets);
  void openAssetTextViewer(const std::string &id);
  void decodeAssetText();
  void drawAssetTextViewer();
  void stopPreviewAudio();
  void drawInspector();
  void drawTranslationExport();
  void drawTranslationEditor();
  void drawTranslationWindow();
  void drawAppletHub();
  void drawInspectorWindow();
  void drawOptionsWindow();
  void drawDubbingWindow();
  void drawInfoWindow();
  void drawMenuBar();
  void takeScreenshot(RendererRef renderer);
  bool screenshotPending = false;
  ImageFormat screenshotFormat = ImageFormat::Png;
  void drawInterfaceTools();
  void drawAudioTools();
  void drawDubbingTools();
  void drawDisplayTools();
  void drawDialogueTools();
  void drawLogs();
  void applyUIFont(const std::string &fontPath);
  void drawForcedSubtitlesGenerator();
  std::string forcedSubsStatus;
  // The ImGui context, backend bindings and (potentially very large) font
  // atlas are created only when the debug UI is first shown. The HUD uses the
  // engine's own UI, so startup never pays for CJK atlas construction.
  bool imguiReady_ = false;
  void ensureImGui();

public:
  explicit DebugOverlay(Engine &engine);
  ~DebugOverlay();
  DebugOverlay(const DebugOverlay &) = delete;
  DebugOverlay &operator=(const DebugOverlay &) = delete;

  bool handleEvent(EventRef event);
  void update();
  void renderHUD(RendererRef renderer);
  void renderMenu(RendererRef renderer);
  // Frame padding from the engine's own ImGui context. Callers linked against
  // a separate ImGui copy must not query ImGui::GetStyle() directly: the
  // engine's context lives in the runtime library, not in the test executable.
  float framePaddingX() const;
  void openOptions() { showOptionsWindow = true; }
  // Same lazy lookup used by the inspector; never activate the selected node.
  const std::vector<std::string> &selectedNodeAssets(const DebugNode &node);
  void invalidateSelectedNodeAssets() { cachedAssetNode.clear(); }
  void invalidateNodeInventory() {
    nodesStale = transSourcesStale = true;
    invalidateSelectedNodeAssets();
  }
  bool isVisible() const {
    return visible || showInspectorWindow || showOptionsWindow ||
           showTranslationWindow || showDubbingWindow || showInfoWindow ||
           showAssetTextViewer;
  }
  bool pausesStory() const { return isVisible() && !settings.ignorePause; }
  void setVisible(bool value);
  DebugSettings &getSettings() { return settings; }
  const DebugSettings &getSettings() const { return settings; }
  void trackActiveTranslation();
  std::string nodeClockText(bool eventClock = true,
                            bool nodeClock = true) const;
  std::string performanceText(bool milliseconds = true) const;
  std::pair<std::string, std::string> hudText(float width) const;
  void reloadFonts(const std::string &fontPath);
};

} // namespace Kotonoha
