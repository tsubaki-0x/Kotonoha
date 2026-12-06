#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysDisplayOptionsPolicy.hpp>

#include <Kotonoha/Filesystem/StoragePaths.hpp>
#include <Kotonoha/core/Log.hpp>
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
#include <Kotonoha/debug/DebugOverlay.hpp>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <limits>
#include <sstream>
#include <stdexcept>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#undef DrawText
#endif

namespace CrossDays {
namespace {

// Retail 0x40f9b0 / 0x414190 / 0x414b20 use integer millisecond
// arithmetic on the alpha byte, not rounded floating-point interpolation.
float TransitionBlackAlpha(double elapsedSec, double durationSec,
                           bool fadeIn) noexcept {
  const auto durationMs = std::max(1LL, std::llround(durationSec * 1000.0));
  const auto elapsedMs = static_cast<long long>(std::floor(
      std::clamp(elapsedSec * 1000.0, 0.0,
                 static_cast<double>(durationMs)) + 1e-9));
  const auto ramp = elapsedMs * 255 / durationMs;
  return static_cast<float>(fadeIn ? 255 - ramp : ramp) / 255.0f;
}

bool TryGetDisplayIdForIndex(int index, SDL_DisplayID *outDisplayId) {
  if (outDisplayId == nullptr || index < 0)
    return false;
  int count = 0;
  SDL_DisplayID *displays = SDL_GetDisplays(&count);
  const bool available = displays != nullptr && index < count;
  if (available)
    *outDisplayId = displays[index];
  if (displays != nullptr)
    SDL_free(displays);
  return available && *outDisplayId != SDL_DisplayID{};
}

SDL_DisplayID DisplayIdForIndex(int index) {
  SDL_DisplayID displayId{};
  (void)TryGetDisplayIdForIndex(index, &displayId);
  return displayId;
}

Kotonoha::DisplayModeChoice CurrentDisplayModeChoice(
    const Kotonoha::EngineSettings &settings,
    const SDL_DisplayMode *desktopMode) {
  Kotonoha::DisplayModeChoice choice{};
  if (settings.mode == Kotonoha::WindowMode::Borderless &&
      desktopMode != nullptr) {
    choice.width = desktopMode->w;
    choice.height = desktopMode->h;
    choice.refreshRate = desktopMode->refresh_rate;
  } else if (settings.mode == Kotonoha::WindowMode::Exclusive) {
    choice.width = settings.fullscreenWidth > 0 ? settings.fullscreenWidth
                                                : settings.width;
    choice.height = settings.fullscreenHeight > 0 ? settings.fullscreenHeight
                                                   : settings.height;
    choice.refreshRate = settings.refreshRate > 0.0f
                             ? settings.refreshRate
                             : (desktopMode ? desktopMode->refresh_rate : 0.0f);
  } else {
    choice.width = settings.width > 0 ? settings.width
                                     : (desktopMode ? desktopMode->w : 0);
    choice.height = settings.height > 0 ? settings.height
                                        : (desktopMode ? desktopMode->h : 0);
    choice.refreshRate = desktopMode ? desktopMode->refresh_rate
                                     : settings.refreshRate;
  }
  return choice;
}

// The native 16:9 picture occupies the central 450/600 of Standard.
// Menus, CMAPs and choices already use the same full-width 800x600 mapping.
class ScenePresentationScope {
  SDL_Renderer *renderer_ = nullptr;
  SDL_Rect viewport_{}, clip_{};
  float sx_ = 1, sy_ = 1;
  bool viewportSet_ = false, clipSet_ = false;
public:
  ScenePresentationScope(Kotonoha::RendererRef renderer, ResolutionGrid grid) {
    if (grid != ResolutionGrid::Res800x600) return;
    renderer_ = &renderer;
    viewportSet_ = SDL_RenderViewportSet(renderer_);
    clipSet_ = SDL_RenderClipEnabled(renderer_);
    SDL_GetRenderViewport(renderer_, &viewport_);
    SDL_GetRenderClipRect(renderer_, &clip_);
    SDL_GetRenderScale(renderer_, &sx_, &sy_);
    const SDL_Rect area{0, 120, 1280, 720}; // viewport y * 0.75 = 90
    SDL_SetRenderClipRect(renderer_, nullptr);
    if (!SDL_SetRenderScale(renderer_, sx_, sy_ * 0.75f) ||
        !SDL_SetRenderViewport(renderer_, &area)) {
      restore();
      throw std::runtime_error("Standard scene presentation: " + std::string(SDL_GetError()));
    }
  }
  ~ScenePresentationScope() { restore(); }
  ScenePresentationScope(const ScenePresentationScope &) = delete;
  void restore() noexcept {
    if (!renderer_) return;
    SDL_SetRenderScale(renderer_, sx_, sy_);
    SDL_SetRenderViewport(renderer_, viewportSet_ ? &viewport_ : nullptr);
    SDL_SetRenderClipRect(renderer_, clipSet_ ? &clip_ : nullptr);
    renderer_ = nullptr;
  }
};

std::filesystem::path DefaultIsolatedDir(const char *leaf) {
  const auto base = Kotonoha::documentsDirectory("org.kotonoha.crossdays");
  return base / leaf;
}

std::vector<std::filesystem::path> FontCandidates() {
  std::vector<std::filesystem::path> candidates;
  try {
    candidates.push_back(Kotonoha::FileResolver::font("NotoSansJP-Regular.ttf"));
  } catch (const std::exception &) {
  }
  if (const char *base = SDL_GetBasePath()) {
    const std::filesystem::path bp(base);
    candidates.push_back(bp / "assets" / "fonts" / "NotoSansJP-Regular.ttf");
    candidates.push_back(bp / "NotoSansJP-Regular.ttf");
  }
  candidates.push_back(std::filesystem::path(CROSS_DAYS_SOURCE_DIR) / ".." /
                       ".." / "assets" / "fonts" / "NotoSansJP-Regular.ttf");
  candidates.push_back(R"(C:\Windows\Fonts\YuGothM.ttc)");
  candidates.push_back(R"(C:\Windows\Fonts\meiryo.ttc)");
  candidates.push_back(R"(C:\Windows\Fonts\msgothic.ttc)");
  candidates.push_back(R"(C:\Windows\Fonts\segoeui.ttf)");
  candidates.push_back(R"(C:\Windows\Fonts\arial.ttf)");
  return candidates;
}

std::string ResolveFontPath() {
  std::error_code ec;
  for (const auto &c : FontCandidates()) {
    if (c.empty() || !std::filesystem::exists(c, ec))
      continue;
    // Reject tiny synthetic test stub fonts (e.g. 1.2 KB SvgTestFont.ttf).
    const auto sz = std::filesystem::file_size(c, ec);
    if (ec || sz < 65536u)
      continue;
    return c.string();
  }
  return {};
}

bool EqualsNoCaseAscii(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0u; i < a.size(); ++i) {
    char ca = a[i];
    char cb = b[i];
    if (ca >= 'A' && ca <= 'Z')
      ca = static_cast<char>(ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z')
      cb = static_cast<char>(cb - 'A' + 'a');
    if (ca != cb)
      return false;
  }
  return true;
}

bool NearlyEqualDisplayValue(float a, float b) noexcept {
  return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) <= 0.01f;
}

void CopyDisplayOptionsFields(Kotonoha::EngineSettings &target,
                              const Kotonoha::EngineSettings &source) {
  target.width = source.width;
  target.height = source.height;
  target.display = source.display;
  target.mode = source.mode;
  target.fullscreenWidth = source.fullscreenWidth;
  target.fullscreenHeight = source.fullscreenHeight;
  target.refreshRate = source.refreshRate;
  target.resizable = source.resizable;
  target.vsync = source.vsync;
  target.upscaling = source.upscaling;
  // Custom shader paths are outside the owner-approved built-in preset UI.
  target.upscaling.shaderFiles.clear();
}

bool SameDisplayOptionsFields(const Kotonoha::EngineSettings &a,
                              const Kotonoha::EngineSettings &b) noexcept {
  return a.width == b.width && a.height == b.height &&
         a.display == b.display && a.mode == b.mode &&
         a.fullscreenWidth == b.fullscreenWidth &&
         a.fullscreenHeight == b.fullscreenHeight &&
         NearlyEqualDisplayValue(a.refreshRate, b.refreshRate) &&
         a.resizable == b.resizable && a.vsync == b.vsync &&
         a.upscaling.backend == b.upscaling.backend &&
         a.upscaling.preset == b.upscaling.preset &&
         NearlyEqualDisplayValue(a.upscaling.factor, b.upscaling.factor) &&
         a.upscaling.shaderFiles == b.upscaling.shaderFiles;
}

} // namespace

CrossDaysGameRuntime::CrossDaysGameRuntime(
    CrossDaysLaunchConfig config,
    std::shared_ptr<Kotonoha::AssetProvider> injectedAssets)
    : Kotonoha::Runtime("Cross Days", "0.5.0", "org.kotonoha.crossdays"),
      config_(std::move(config)), assets_(std::move(injectedAssets)),
      activeRes_(config_.initialResolution) {}

CrossDaysGameRuntime::~CrossDaysGameRuntime() { Shutdown(); }

void CrossDaysGameRuntime::Shutdown() {
  // If the user exits while the 15-second display confirmation is open, do
  // not persist a mode/resolution that was never accepted.
  DiscardDisplayOptionsDraft();
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  if (debugTranslationListener_) {
    RemoveScene(debugTranslationListener_.get());
    debugTranslationListener_.reset();
  }
#endif
  // Exact CrossDays.exe 0x401d80 -> 0x438ea0 + GlobalFlag persistence flush:
  // atomically persist Config.DAT & dirty GlobalFlag.DAT cleanly before teardown!
  if (persistence_) {
    PersistConfigBestEffort();
    std::string flushErr;
    (void)persistence_->FlushGlobalFlagIfDirty(&flushErr);
  }
  ResetCursorIdleAndShow();
  StopMenuBgm();
  if (bootVideoPlayer_) {
    bootVideoPlayer_->stop();
    bootVideoPlayer_.reset();
  }
  if (surfaceResolver_) {
    surfaceResolver_->Shutdown();
    surfaceResolver_.reset();
  }
  if (scenePlayer_) {
    scenePlayer_->CancelPendingPrefetches();
    scenePlayer_->StopStandaloneVoice();
    scenePlayer_->Stop(false);
  }
  bridge_.reset();
  scenePlayer_.reset();
  titleFont_.reset();
  headingFont_.reset();
  uiFont_.reset();
  smallFont_.reset();
  engine_ = nullptr;
}

void CrossDaysGameRuntime::LoadFonts() {
  if (!TTF_WasInit() && !TTF_Init()) {
    return;
  }
  const std::string fontPath = ResolveFontPath();
  if (fontPath.empty())
    return;
  titleFont_.reset(TTF_OpenFont(fontPath.c_str(), 44.0f));
  headingFont_.reset(TTF_OpenFont(fontPath.c_str(), 26.0f));
  if (headingFont_)
    TTF_SetFontStyle(headingFont_.get(), TTF_STYLE_BOLD);
  uiFont_.reset(TTF_OpenFont(fontPath.c_str(), 19.0f));
  smallFont_.reset(TTF_OpenFont(fontPath.c_str(), 15.0f));
}

void CrossDaysGameRuntime::LoadRetailCmaps() {
  if (!surfaceResolver_)
    return;
  // Pre-warm core retail CMAPs for the active resolution grid.
  (void)surfaceResolver_->LoadCmapForGrid("TITLE/TITLE", activeRes_);
  (void)surfaceResolver_->LoadCmapForGrid("EXIT/POPUP", activeRes_);
  (void)surfaceResolver_->LoadMenuBarCmap(activeRes_);
  (void)surfaceResolver_->LoadCmapForGrid("SAVELOAD/SAVELOAD", activeRes_);
  (void)surfaceResolver_->LoadCmapForGrid("REPLAY/REPLAY", activeRes_);
  (void)surfaceResolver_->LoadCmapForGrid("BACKLOG/BACKLOG", activeRes_);
  (void)surfaceResolver_->LoadCmapForGrid("OPTION/OPTION", activeRes_);
  (void)surfaceResolver_->LoadCmapForGrid("OPTION/SOMCON", activeRes_);
  (void)surfaceResolver_->LoadCmapForGrid("OPTION/DISPLAY", activeRes_);
  (void)surfaceResolver_->LoadCmapForGrid("OPTION/DISPLAY_POPUP", activeRes_);
  (void)surfaceResolver_->LoadCmapForGrid("ROUTEMAP/ROUTEMAP01", activeRes_);
  (void)surfaceResolver_->LoadCmapForGrid("ROUTEMAP/ROUTEMAP02", activeRes_);
  (void)surfaceResolver_->LoadCmapForGrid("ROUTEMAP/ROUTEMAP03", activeRes_);
  (void)surfaceResolver_->LoadCmapForGrid("ROUTEMAP/ROUTEMAP04", activeRes_);
  (void)surfaceResolver_->LoadSelectCmap(1, activeRes_);
  (void)surfaceResolver_->LoadSelectCmap(2, activeRes_);
}

void CrossDaysGameRuntime::init(Kotonoha::Engine &engine) {
  engine_ = &engine;
  displayProfileAuthoritative_ = engine_->HasStoredSettings();

  // Defense in depth for non-main/test launch paths. The normal Windows entry
  // point sanitizes the JSON before Engine construction; this catches an
  // injected provider/runtime that bypasses that entry point before the first
  // game frame can be rendered.
  if (!engine_->GetSettings().upscaling.shaderFiles.empty()) {
    auto safeSettings = engine_->GetSettings();
    safeSettings.upscaling.shaderFiles.clear();
    engine_->applySettings(safeSettings, false);
  }

  // 1. Mount Layer 1 (21 untouched retail GPKs) + optional Layer 2 (read-only
  //    exact Ex01.gpk English patch resources via --english-patch or sibling
  //    "Packs - english" auto-discovery). Precedence: Layer 2 -> Layer 1.
  if (!assets_) {
    if (config_.packsDir.empty()) {
      throw std::runtime_error(
          "CrossDaysGameRuntime requires --packs <dir> pointing to the 21 "
          "untouched retail GPKs");
    }
    StkPidxError gpkErr{};
    auto mounted = CrossDaysAssetProvider::CreateFromRetailDirectory(
        config_.packsDir, &gpkErr);
    if (!mounted) {
      throw std::runtime_error("Failed to mount retail 21 GPKs: " +
                               gpkErr.message);
    }

    std::filesystem::path patchPath = config_.englishPatchPath;
    if (patchPath.empty()) {
      std::filesystem::path exeDir;
      if (const char *base = SDL_GetBasePath())
        exeDir = std::filesystem::path(base);
      patchPath =
          CrossDaysEnglishPatchLayer::DiscoverPatchPath(config_.packsDir, exeDir);
    }
    if (!patchPath.empty()) {
      StkPidxError patchErr{};
      auto patchLayer =
          CrossDaysEnglishPatchLayer::OpenFromPath(patchPath, &patchErr);
      if (patchLayer) {
        patchLayer->SetEnabled(config_.uiLanguage != "ja");
        mounted->AttachEnglishPatchLayer(std::move(patchLayer));
      } else if (!config_.englishPatchPath.empty()) {
        throw std::runtime_error("Failed to mount Layer 2 English patch (" +
                                 patchPath.string() + "): " + patchErr.message);
      }
    }
    assets_.reset(mounted.release());
  }

  // The engine and native player must inspect the identical mounted archive provider.
  assets_->setTextureUpscalePrewarm(false);
  engine.SetAssetProvider(assets_);

  // 2. Load authentic STARTSCRIPT.INI & FILMENGINE.INI boot/telop settings.
  bootConfig_ = CrossDaysBootConfig::LoadFromProvider(assets_.get());

  // 3. Load Cross Days KTRF (REQ-003).
  std::filesystem::path ktrfPath = config_.ktrfPath;
  if (ktrfPath.empty()) {
    if (const char *base = SDL_GetBasePath()) {
      const std::filesystem::path bp(base);
      const auto inGameAssets = bp / "game-assets" / "cross-days.ktnroute";
      const auto nextToExe = bp / "cross-days.ktnroute";
      if (std::filesystem::exists(inGameAssets))
        ktrfPath = inGameAssets;
      else if (std::filesystem::exists(nextToExe))
        ktrfPath = nextToExe;
    }
  }
  if (ktrfPath.empty()) {
    ktrfPath = std::filesystem::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
               "cross-days.ktnroute";
  }
  Kotonoha_KtrfError kerr{};
  if (!session_.OpenFile(ktrfPath.string().c_str(), true, &kerr)) {
    throw std::runtime_error(std::string("Failed to open cross-days.ktnroute: ") +
                             kerr.message);
  }

  // 4. UI locale (REQ-001) strictly decoupled from narrative localization (REQ-004).
  uiCatalog_.SetLocale(config_.uiLanguage);
  localization_.SetUiLocale(config_.uiLanguage);
  (void)session_.BindLocalizationNodes(&localization_);
  if (!config_.translationJsonPath.empty()) {
    std::string trErr;
    const std::string narLang =
        config_.narrativeLanguage.empty() ? "en" : config_.narrativeLanguage;
    if (!localization_.LoadJsonFile(config_.translationJsonPath.string(),
                                    narLang, &trErr)) {
      lastError_ = "Translation load warning: " + trErr;
    }
  }

  // 5. Isolated disposable persistence (REQ-002).
  const auto docsDir = config_.documentsDir.empty()
                           ? DefaultIsolatedDir("documents")
                           : config_.documentsDir;
  const auto cfgDir = config_.configDir.empty() ? DefaultIsolatedDir("config")
                                                : config_.configDir;
  persistence_ = std::make_unique<CrossDaysPersistence>(docsDir, cfgDir);
  bool gfExisted = false;
  std::string gfErr;
  if (!persistence_->LoadGlobalFlagFromDisk(&gfExisted, &gfErr)) {
    lastError_ = "GlobalFlag load warning (starting clean): " + gfErr;
  }
  (void)persistence_->SyncGlobalFlagToSession(&session_, &kerr);

  CrossDaysConfigData loadedCfg{};
  bool cfgExisted = false;
  std::string cfgErr;
  if (persistence_->LoadConfigDat(&loadedCfg, &cfgExisted, &cfgErr) &&
      cfgExisted) {
    options_ = CrossDaysUiModels::ConfigDatToOptions(loadedCfg, &autoMode_);
    fullscreen_ = options_.fullscreen;
    if (!options_.widescreen16x9 ||
        (options_.windowWidth == 800 && options_.windowHeight == 600)) {
      activeRes_ = ResolutionGrid::Res800x600;
    } else if (options_.windowWidth == 800 && options_.windowHeight == 450) {
      activeRes_ = ResolutionGrid::Res800x450;
    } else if (options_.windowWidth == 1024 && options_.windowHeight == 576) {
      activeRes_ = ResolutionGrid::Res1024x576;
    } else {
      activeRes_ = ResolutionGrid::Res1280x720;
    }
  }

  // 6. Scene player (A5-C fixed audio), Gameplay bridge & Faithful UI Resolver!
  scenePlayer_ = std::make_unique<CrossDaysScenePlayer>(
      engine, assets_, speakers_, &localization_, persistence_.get());
  scenePlayer_->SetPrintTextCallback(
      [this](const std::string &sceneKey, std::size_t ordinal,
             const std::string &speakerId, const std::string &displayText) {
        BackLogEntry entry;
        entry.sceneKey = sceneKey;
        entry.eventOrdinal = ordinal;
        entry.canonicalSpeakerId = speakerId;
        entry.textUtf8 = displayText;
        if (scenePlayer_) {
          entry.voiceAssetId =
              scenePlayer_->FindVoiceAssetForPrintTextOrdinal(ordinal);
        }
        uiModels_.AppendBackLog(std::move(entry));
      });
  scenePlayer_->SetUnreadEndRollSpeedResetCallback(
      [this]() { SetExplicitPlaybackSpeed(0); });
  bridge_ = std::make_unique<CrossDaysGameplayBridge>(session_, *scenePlayer_,
                                                      persistence_.get());
  surfaceResolver_ =
      std::make_unique<CrossDaysUiSurfaceResolver>(engine, assets_);

#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  InitializeDebugContent();
#endif
  LoadFonts();
  LoadRetailCmaps();
  ApplyOptionsToRuntime();
  if (cfgExisted) {
    // Once the isolated Engine profile exists, it owns every display field
    // (Windowed/Borderless/Exclusive, resolution, refresh, resizable and VSync).
    // Config.DAT's legacy FullScreen boolean is only a migration fallback for
    // installations that have not yet accepted a Display Options profile.
    if (DisplayOptionsPolicy::ShouldUseStoredDisplayProfile(
            engine_->HasStoredSettings())) {
      fullscreen_ =
          engine_->GetSettings().mode != Kotonoha::WindowMode::Windowed;
      options_.fullscreen = fullscreen_;
    } else {
      (void)ApplyNativeWindowMode(fullscreen_);
    }
  } else {
    fullscreen_ = engine_->GetSettings().mode != Kotonoha::WindowMode::Windowed;
    options_.fullscreen = fullscreen_;
  }
  RefreshTitleBackground();

  // 7. Authentic boot entry: Logo -> OP -> Title when enabled by STARTSCRIPT.INI
  //    (skipped cleanly in headlessSmoke or explicit --skip-intro).
  if (!config_.headlessSmoke && !config_.skipIntro && bootConfig_.logoView &&
      surfaceResolver_ &&
      !surfaceResolver_->ResolveSystemAsset(bootConfig_.ResolvedLogoAsset())
           .empty()) {
    StartBootSequence();
  } else {
    NavigateTo(InteractiveScreen::Title, false);
  }
  SyncEngineGameState();
}

void CrossDaysGameRuntime::initSplash(Kotonoha::Engine &) {}
void CrossDaysGameRuntime::initMenu(Kotonoha::Engine &) {}
void CrossDaysGameRuntime::initGameplay(Kotonoha::Engine &) {}

void CrossDaysGameRuntime::ApplyOptionsToRuntime() {
  if (!engine_)
    return;
  auto settings = engine_->GetSettings();
  settings.masterMuted = options_.masterMuted;
  settings.channelVolumes["bgm"] = options_.bgmVolume;
  settings.channelVolumes["se"] = options_.seVolume;
  settings.channelVolumes["voice"] = options_.voiceVolume;
  settings.channelVolumes["movie"] = 1.0f;
  if (settings.masterMuted != engine_->GetSettings().masterMuted ||
      settings.channelVolumes != engine_->GetSettings().channelVolumes)
    engine_->applySettings(settings, false);

  if (scenePlayer_) {
    scenePlayer_->SetMenVoiceMuted(!options_.menVoiceEnabled);
    scenePlayer_->SetSubtitlesVisible(options_.textViewEnabled);
    scenePlayer_->SetSkipReadOnly(options_.skipReadOnly);
    scenePlayer_->SetSomEnabled(options_.useSom);
  }
}

bool CrossDaysGameRuntime::ApplyNativeWindowMode(bool fullscreen) {
  if (!engine_) return false;
  auto settings = engine_->GetSettings();
  // Retail FullScreen is a popup window covering the selected monitor's
  // desktop rectangle (SystemMenu.exe 0x4079e0: WS_POPUP|WS_VISIBLE and
  // SetWindowPos to the monitor bounds), not an exclusive display-mode switch.
  // SDL's equivalent is desktop/borderless fullscreen; do not require an
  // enumerated exclusive mode for the legacy Config.DAT boolean.
  settings.mode = fullscreen ? Kotonoha::WindowMode::Borderless
                             : Kotonoha::WindowMode::Windowed;
  try {
    engine_->applySettings(settings, displayProfileAuthoritative_);
    fullscreen_ = fullscreen;
    options_.fullscreen = fullscreen;
    return true;
  } catch (const std::exception &error) {
    lastError_ = error.what();
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Cross Days window mode: %s", error.what());
    fullscreen_ = (SDL_GetWindowFlags(&engine_->GetWindow()) & SDL_WINDOW_FULLSCREEN) != 0;
    options_.fullscreen = fullscreen_;
    return false;
  }
}

bool CrossDaysGameRuntime::ToggleExclusiveWindowMode() {
  if (!engine_)
    return false;

  auto settings = engine_->GetSettings();
  if (fullscreen_) {
    // Alt+Enter exits either legacy borderless fullscreen or exclusive mode.
    settings.mode = Kotonoha::WindowMode::Windowed;
  } else {
    SDL_DisplayID displayId{};
    if (!TryGetDisplayIdForIndex(settings.display, &displayId)) {
      lastError_ = "The selected display is no longer available.";
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                   "Cross Days Alt+Enter: %s", lastError_.c_str());
      return false;
    }
    const SDL_DisplayMode *desktop = SDL_GetDesktopDisplayMode(displayId);
    const auto availableModes =
        Kotonoha::DisplayModeCatalog::Enumerate(displayId);
    int width = settings.fullscreenWidth;
    int height = settings.fullscreenHeight;
    float refreshRate = settings.refreshRate;
    const bool selectedModeAvailable =
        width > 0 && height > 0 &&
        DisplayOptionsPolicy::IsExactDisplayModeAvailable(
            availableModes, width, height, refreshRate);
    if (!selectedModeAvailable && desktop != nullptr &&
        !availableModes.empty()) {
      // Alt+Enter without an accepted explicit mode uses the current desktop
      // mode, but never invents a mode when SDL reports none.
      width = desktop->w;
      height = desktop->h;
      refreshRate = desktop->refresh_rate;
    }
    if (width <= 0 || height <= 0 || availableModes.empty() ||
        !DisplayOptionsPolicy::IsExactDisplayModeAvailable(
            availableModes, width, height, refreshRate)) {
      lastError_ =
          "No exact exclusive display mode is available for Alt+Enter.";
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                   "Cross Days Alt+Enter: %s", lastError_.c_str());
      return false;
    }
    settings.mode = Kotonoha::WindowMode::Exclusive;
    settings.fullscreenWidth = width;
    settings.fullscreenHeight = height;
    settings.refreshRate = refreshRate;
  }

  try {
    // Alt+Enter is an explicit accepted mode change, unlike Display Options'
    // unconfirmed preview. Persist it so the legacy Config.DAT boolean cannot
    // downgrade Exclusive back to Borderless at the next startup.
    engine_->applySettings(settings, true);
    displayProfileAuthoritative_ = true;
    fullscreen_ = settings.mode != Kotonoha::WindowMode::Windowed;
    options_.fullscreen = fullscreen_;
    return true;
  } catch (const std::exception &error) {
    lastError_ = error.what();
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Cross Days Alt+Enter: %s", error.what());
    fullscreen_ =
        (SDL_GetWindowFlags(&engine_->GetWindow()) & SDL_WINDOW_FULLSCREEN) != 0;
    options_.fullscreen = fullscreen_;
    return false;
  }
}

void CrossDaysGameRuntime::SetDisplayOptionsStatus(std::string text,
                                                   double durationSec) {
  displayStatus_ = std::move(text);
  displayStatusUntilSec_ = runtimeTimelineSec_ + std::max(0.0, durationSec);
}

void CrossDaysGameRuntime::RefreshDisplayModeChoices() {
  displayModeChoices_.clear();
  if (!engine_)
    return;
  const auto &settings = displayOptionsDraftActive_ ? displaySettingsDraft_
                                                     : engine_->GetSettings();
  displayModeChoices_ = Kotonoha::DisplayModeCatalog::Enumerate(
      DisplayIdForIndex(settings.display));
  if (settings.mode == Kotonoha::WindowMode::Windowed) {
    const SDL_DisplayMode *desktop =
        SDL_GetDesktopDisplayMode(DisplayIdForIndex(settings.display));
    const float desktopRefresh = desktop != nullptr ? desktop->refresh_rate : 0.0f;
    std::vector<Kotonoha::DisplayModeChoice> unique;
    unique.reserve(displayModeChoices_.size());
    for (auto choice : displayModeChoices_) {
      const bool duplicate = std::any_of(
          unique.begin(), unique.end(), [&](const auto &existing) {
            return existing.width == choice.width &&
                   existing.height == choice.height;
          });
      if (duplicate)
        continue;
      if (std::isfinite(desktopRefresh) && desktopRefresh > 0.0f)
        choice.refreshRate = desktopRefresh;
      unique.push_back(choice);
    }
    displayModeChoices_ = std::move(unique);
  }
}

bool CrossDaysGameRuntime::OpenDisplayOptionsPopup(
    DisplayOptionsPopupKind kind) {
  if (!engine_ || kind == DisplayOptionsPopupKind::None ||
      kind == DisplayOptionsPopupKind::Confirmation)
    return false;

  displayPopupItems_.clear();
  displayPopupItemEnabled_.clear();
  displayPopupSelectedIndex_ = -1;
  displayPopupScrollOffset_ = 0;
  displayPopupHoverIndex_ = -1;

  const auto &current = displayOptionsDraftActive_ ? displaySettingsDraft_
                                                   : engine_->GetSettings();
  switch (kind) {
  case DisplayOptionsPopupKind::Resolution: {
    RefreshDisplayModeChoices();
    if (displayModeChoices_.empty()) {
      SetDisplayOptionsStatus(
          uiCatalog_.Text("ui.display.status.no_modes"));
      return false;
    }
    const SDL_DisplayID displayId = DisplayIdForIndex(current.display);
    const SDL_DisplayMode *desktop = SDL_GetDesktopDisplayMode(displayId);
    displayPopupTitle_ = uiCatalog_.Text("ui.display.select_resolution");
    for (const auto &choice : displayModeChoices_) {
      displayPopupItems_.push_back(
          Kotonoha::DisplayModeCatalog::Label(choice));
      displayPopupItemEnabled_.push_back(true);
    }
    const auto currentMode = CurrentDisplayModeChoice(current, desktop);
    displayPopupSelectedIndex_ = DisplayOptionsPolicy::FindExactSelectedModeIndex(
        displayModeChoices_, currentMode.width, currentMode.height,
        currentMode.refreshRate);
    if (displayPopupSelectedIndex_ >= 0 &&
        displayPopupSelectedIndex_ <
            static_cast<int>(displayPopupItems_.size())) {
      displayPopupItems_[static_cast<std::size_t>(displayPopupSelectedIndex_)] +=
          " (current)";
    }
    break;
  }
  case DisplayOptionsPopupKind::Upscaler: {
    displayPopupTitle_ = uiCatalog_.Text("ui.display.select_upscaler");
    static constexpr std::array<Kotonoha::UpscaleBackend, 5> kBackends = {
        Kotonoha::UpscaleBackend::None, Kotonoha::UpscaleBackend::Linear,
        Kotonoha::UpscaleBackend::MPV, Kotonoha::UpscaleBackend::MetalFX,
        Kotonoha::UpscaleBackend::Auto};
    for (const auto backend : kBackends) {
      const bool supported = engine_->GetUpscaler().supports(backend);
      std::string label = Kotonoha::UpscaleBackendName(backend);
      if (!supported)
        label += " " + uiCatalog_.Text("ui.display.unavailable");
      displayPopupItems_.push_back(std::move(label));
      displayPopupItemEnabled_.push_back(supported);
      if (backend == current.upscaling.backend) {
        displayPopupSelectedIndex_ =
            static_cast<int>(displayPopupItems_.size()) - 1;
      }
    }
    break;
  }
  case DisplayOptionsPopupKind::ShaderPreset: {
    if (!engine_->GetUpscaler().supports(Kotonoha::UpscaleBackend::MPV)) {
      SetDisplayOptionsStatus(
          uiCatalog_.Text("ui.display.status.shader_requires_mpv"));
      return false;
    }
    displayPopupTitle_ =
        uiCatalog_.Text("ui.display.select_shader_preset");
    const auto presets = Kotonoha::UpscalePresets();
    for (const auto preset : presets) {
      displayPopupItems_.push_back(Kotonoha::UpscalePresetName(preset));
      displayPopupItemEnabled_.push_back(true);
      if (preset == current.upscaling.preset) {
        displayPopupSelectedIndex_ =
            static_cast<int>(displayPopupItems_.size()) - 1;
      }
    }
    break;
  }
  case DisplayOptionsPopupKind::None:
  case DisplayOptionsPopupKind::Confirmation:
    return false;
  }

  if (displayPopupItems_.empty())
    return false;
  constexpr int kVisibleRows = 7;
  const int maxOffset = std::max(
      0, static_cast<int>(displayPopupItems_.size()) - kVisibleRows);
  displayPopupScrollOffset_ = std::clamp(
      displayPopupSelectedIndex_ >= 0 ? displayPopupSelectedIndex_ - 3 : 0,
      0, maxOffset);
  displayPopupHoverIndex_ =
      displayPopupSelectedIndex_ >= 0
          ? displayPopupSelectedIndex_
          : displayPopupScrollOffset_;
  displayPopupKind_ = kind;
  hoveredCmapId_ = -1;
  return true;
}

void CrossDaysGameRuntime::CloseDisplayOptionsPopup() {
  if (displayPopupKind_ == DisplayOptionsPopupKind::Confirmation &&
      displayConfirmationPending_) {
    RevertDisplayOptionsChanges();
    return;
  }
  displayPopupKind_ = DisplayOptionsPopupKind::None;
  displayPopupItems_.clear();
  displayPopupItemEnabled_.clear();
  displayPopupTitle_.clear();
  displayPopupSelectedIndex_ = -1;
  displayPopupScrollOffset_ = 0;
  displayPopupHoverIndex_ = -1;
  hoveredCmapId_ = -1;
}

bool CrossDaysGameRuntime::ScrollDisplayOptionsPopup(int delta) {
  if (displayPopupKind_ == DisplayOptionsPopupKind::None ||
      displayPopupItems_.empty() || delta == 0)
    return false;
  constexpr int kVisibleRows = 7;
  const int maxOffset = std::max(
      0, static_cast<int>(displayPopupItems_.size()) - kVisibleRows);
  const int previousOffset = displayPopupScrollOffset_;
  displayPopupScrollOffset_ = std::clamp(displayPopupScrollOffset_ + delta,
                                         0, maxOffset);
  if (displayPopupHoverIndex_ < displayPopupScrollOffset_ ||
      displayPopupHoverIndex_ >= displayPopupScrollOffset_ + kVisibleRows) {
    displayPopupHoverIndex_ = displayPopupScrollOffset_;
  }
  hoveredCmapId_ =
      displayPopupHoverIndex_ >= 0 &&
              displayPopupHoverIndex_ <
                  static_cast<int>(displayPopupItems_.size())
          ? displayPopupHoverIndex_ - displayPopupScrollOffset_ + 1
          : -1;
  return displayPopupScrollOffset_ != previousOffset;
}

bool CrossDaysGameRuntime::ApplyDisplaySettings(
    const Kotonoha::EngineSettings &settings) {
  if (!engine_)
    return false;
  auto sanitized = engine_->GetSettings();
  CopyDisplayOptionsFields(sanitized, settings);
  const bool wasMaximized =
      sanitized.mode == Kotonoha::WindowMode::Windowed &&
      (SDL_GetWindowFlags(&engine_->GetWindow()) & SDL_WINDOW_MAXIMIZED) != 0;
  const auto before = engine_->GetSettings();
  const bool restoreMaximizedWindow =
      wasMaximized && (before.width != sanitized.width ||
                       before.height != sanitized.height);
  try {
    if (restoreMaximizedWindow)
      (void)SDL_RestoreWindow(&engine_->GetWindow());
    // This is a live preview. Never persist here: geometry changes still need
    // the user's Keep decision, and timeout/close must remain disk-neutral.
    engine_->applySettings(sanitized, false);
    fullscreen_ =
        engine_->GetSettings().mode != Kotonoha::WindowMode::Windowed;
    options_.fullscreen = fullscreen_;
    return true;
  } catch (const std::exception &error) {
    if (restoreMaximizedWindow)
      (void)SDL_MaximizeWindow(&engine_->GetWindow());
    lastError_ = error.what();
    SetDisplayOptionsStatus(
        uiCatalog_.Text("ui.display.status.failed"));
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Cross Days Display Options apply failed: %s", error.what());
    return false;
  }
}

void CrossDaysGameRuntime::UpdateDisplayOptionsDraftDirty() {
  displayOptionsDirty_ =
      displayOptionsDraftActive_ &&
      !SameDisplayOptionsFields(displaySettingsDraft_, displaySettingsBaseline_);
}

bool CrossDaysGameRuntime::BeginDisplayOptionsDraft() {
  if (!engine_)
    return false;
  if (displayConfirmationPending_)
    RevertDisplayOptionsChanges();
  else
    CloseDisplayOptionsPopup();
  if (displayConfirmationPending_)
    return false;
  displaySettingsBaseline_ = engine_->GetSettings();
  displaySettingsDraft_ = displaySettingsBaseline_;
  displaySettingsDraft_.upscaling.shaderFiles.clear();
  displayOptionsDraftActive_ = true;
  displayOptionsDirty_ = false;
  displayRollbackFailed_ = false;
  displayFocusedCmapId_ = 1;
  RefreshDisplayModeChoices();
  return true;
}

bool CrossDaysGameRuntime::DiscardDisplayOptionsDraft() {
  if (displayConfirmationPending_) {
    RevertDisplayOptionsChanges();
    if (displayConfirmationPending_)
      return false;
  } else {
    CloseDisplayOptionsPopup();
  }
  if (engine_) {
    displaySettingsBaseline_ = engine_->GetSettings();
    displaySettingsDraft_ = displaySettingsBaseline_;
    displaySettingsDraft_.upscaling.shaderFiles.clear();
  }
  displayOptionsDraftActive_ = false;
  displayOptionsDirty_ = false;
  displayFocusedCmapId_ = -1;
  displayModeChoices_.clear();
  displayRollbackFailed_ = false;
  return true;
}

void CrossDaysGameRuntime::OpenDisplayOptionsConfirmation() {
  displayRollbackFailed_ = false;
  displayPopupKind_ = DisplayOptionsPopupKind::Confirmation;
  displayPopupTitle_ = uiCatalog_.Text("ui.display.confirm_title");
  displayPopupItems_ = {uiCatalog_.Text("ui.display.confirm_keep"),
                        uiCatalog_.Text("ui.display.confirm_revert")};
  displayPopupItemEnabled_ = {true, true};
  displayPopupSelectedIndex_ = -1;
  displayPopupScrollOffset_ = 0;
  displayPopupHoverIndex_ = 0;
  hoveredCmapId_ = 1;
}

bool CrossDaysGameRuntime::ConfirmDisplayOptionsChanges() {
  if (!displayConfirmationPending_ || !engine_)
    return false;
  if (displayRollbackFailed_)
    return false;
  try {
    // The preview was applied with persist=false. This is the first point at
    // which a geometry-changing transaction may reach the settings file.
    engine_->saveSettings();
  } catch (const std::exception &error) {
    lastError_ = error.what();
    SetDisplayOptionsStatus(
        uiCatalog_.Text("ui.display.status.failed"));
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Cross Days Display Options Keep/save failed: %s",
                 error.what());
    return false;
  }
  displayProfileAuthoritative_ = true;
  const bool legacyFullscreenChanged =
      (displaySettingsRollback_.mode != Kotonoha::WindowMode::Windowed) !=
      (engine_->GetSettings().mode != Kotonoha::WindowMode::Windowed);
  if (legacyFullscreenChanged)
    PersistConfigBestEffort();
  displayConfirmationPending_ = false;
  displayRollbackFailed_ = false;
  displayConfirmationDeadlineSec_ = 0.0;
  displayPopupKind_ = DisplayOptionsPopupKind::None;
  displayPopupItems_.clear();
  displayPopupItemEnabled_.clear();
  displayPopupTitle_.clear();
  displayPopupSelectedIndex_ = -1;
  displayPopupScrollOffset_ = 0;
  displayPopupHoverIndex_ = -1;
  hoveredCmapId_ = -1;
  displaySettingsBaseline_ = engine_->GetSettings();
  displaySettingsDraft_ = displaySettingsBaseline_;
  displaySettingsDraft_.upscaling.shaderFiles.clear();
  displayOptionsDirty_ = false;
  SetDisplayOptionsStatus(uiCatalog_.Text("ui.display.status.kept"));
  return true;
}

void CrossDaysGameRuntime::RevertDisplayOptionsChanges() {
  if (!displayConfirmationPending_)
    return;
  const auto rollback = displaySettingsRollback_;
  if (!engine_ || !ApplyDisplaySettings(rollback)) {
    // Keep the modal open and retryable. Never report Reverted or discard the
    // rollback snapshot when SDL/driver restoration itself fails.
    displayRollbackFailed_ = true;
    fullscreen_ = rollback.mode != Kotonoha::WindowMode::Windowed;
    options_.fullscreen = fullscreen_;
    displayPopupKind_ = DisplayOptionsPopupKind::Confirmation;
    displayPopupTitle_ = uiCatalog_.Text("ui.display.confirm_title");
    displayPopupItems_ = {uiCatalog_.Text("ui.display.confirm_keep"),
                          uiCatalog_.Text("ui.display.confirm_revert")};
    displayPopupItemEnabled_ = {false, true};
    displayPopupSelectedIndex_ = -1;
    displayPopupScrollOffset_ = 0;
    displayPopupHoverIndex_ = 1;
    hoveredCmapId_ = 2;
    displayConfirmationDeadlineSec_ = runtimeTimelineSec_ + 15.0;
    SetDisplayOptionsStatus(
        uiCatalog_.Text("ui.display.status.failed"), 15.0);
    return;
  }
  displayConfirmationPending_ = false;
  displayRollbackFailed_ = false;
  displayConfirmationDeadlineSec_ = 0.0;
  displayPopupKind_ = DisplayOptionsPopupKind::None;
  displayPopupItems_.clear();
  displayPopupItemEnabled_.clear();
  displayPopupTitle_.clear();
  displayPopupSelectedIndex_ = -1;
  displayPopupScrollOffset_ = 0;
  displayPopupHoverIndex_ = -1;
  hoveredCmapId_ = -1;
  if (engine_) {
    displaySettingsBaseline_ = engine_->GetSettings();
    displaySettingsDraft_ = displaySettingsBaseline_;
    displaySettingsDraft_.upscaling.shaderFiles.clear();
    displayOptionsDirty_ = false;
    SetDisplayOptionsStatus(uiCatalog_.Text("ui.display.status.reverted"));
  }
}

bool CrossDaysGameRuntime::CommitDisplayOptionsDraft() {
  if (!engine_ || !displayOptionsDraftActive_)
    return false;
  UpdateDisplayOptionsDraftDirty();
  if (!displayOptionsDirty_) {
    SetDisplayOptionsStatus(uiCatalog_.Text("ui.display.status.no_changes"));
    return true;
  }

  const auto previous = engine_->GetSettings();
  const bool geometryChanged = DisplayOptionsPolicy::RequiresKeepRevert(
      previous, displaySettingsDraft_);
  if (geometryChanged) {
    SDL_DisplayID displayId{};
    if (!TryGetDisplayIdForIndex(displaySettingsDraft_.display, &displayId)) {
      lastError_ = "The selected display is no longer available.";
      SetDisplayOptionsStatus(
          uiCatalog_.Text("ui.display.status.display_unavailable"));
      return false;
    }
    if (displaySettingsDraft_.mode == Kotonoha::WindowMode::Exclusive) {
      const auto availableModes =
          Kotonoha::DisplayModeCatalog::Enumerate(displayId);
      const int width = displaySettingsDraft_.fullscreenWidth > 0
                            ? displaySettingsDraft_.fullscreenWidth
                            : displaySettingsDraft_.width;
      const int height = displaySettingsDraft_.fullscreenHeight > 0
                             ? displaySettingsDraft_.fullscreenHeight
                             : displaySettingsDraft_.height;
      if (!DisplayOptionsPolicy::IsExactDisplayModeAvailable(
              availableModes, width, height,
              displaySettingsDraft_.refreshRate)) {
        lastError_ =
            "The selected resolution/refresh rate is no longer available.";
        SetDisplayOptionsStatus(
            uiCatalog_.Text("ui.display.status.mode_unavailable"));
        return false;
      }
    }
  }
  if (!ApplyDisplaySettings(displaySettingsDraft_))
    return false;

  if (geometryChanged) {
    displaySettingsRollback_ = previous;
    displayConfirmationPending_ = true;
    displayConfirmationDeadlineSec_ = runtimeTimelineSec_ + 15.0;
    OpenDisplayOptionsConfirmation();
    SetDisplayOptionsStatus(
        uiCatalog_.Text("ui.display.status.confirm_remaining") + " 15s", 15.0);
  } else {
    try {
      // Non-geometry settings do not need a Keep/Revert timer, but APPLY is
      // still a persistent commit. Roll the live values back if the atomic
      // profile write fails so the UI never claims an uncommitted success.
      engine_->saveSettings();
    } catch (const std::exception &error) {
      const std::string saveError = error.what();
      if (!ApplyDisplaySettings(previous)) {
        lastError_ = saveError + "; live rollback failed: " + lastError_;
      } else {
        lastError_ = saveError;
      }
      SetDisplayOptionsStatus(
          uiCatalog_.Text("ui.display.status.failed"));
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                   "Cross Days Display Options APPLY/save failed: %s",
                   lastError_.c_str());
      return false;
    }
    displayProfileAuthoritative_ = true;
    displaySettingsBaseline_ = engine_->GetSettings();
    displaySettingsDraft_ = displaySettingsBaseline_;
    displaySettingsDraft_.upscaling.shaderFiles.clear();
    displayOptionsDirty_ = false;
    SetDisplayOptionsStatus(uiCatalog_.Text("ui.display.status.applied"));
  }
  return true;
}

void CrossDaysGameRuntime::MoveDisplayOptionsFocus(int dx, int dy) {
  struct FocusRow {
    std::array<int, 7> ids{};
    std::array<float, 7> centers{};
    int count = 0;
  };
  static constexpr std::array<FocusRow, 6> kRows = {{
      {{{17, 0, 0, 0, 0, 0, 0}}, {{749.0f, 0, 0, 0, 0, 0, 0}}, 1},
      {{{1, 0, 0, 0, 0, 0, 0}}, {{400.0f, 0, 0, 0, 0, 0, 0}}, 1},
      {{{2, 3, 4, 5, 0, 0, 0}}, {{112.0f, 285.0f, 490.0f, 663.0f, 0, 0, 0}}, 4},
      {{{6, 7, 0, 0, 0, 0, 0}}, {{207.0f, 585.0f, 0, 0, 0, 0, 0}}, 2},
      {{{8, 9, 10, 11, 12, 13, 14}},
       {{163.0f, 242.0f, 321.0f, 400.0f, 479.0f, 558.0f, 637.0f}}, 7},
      {{{15, 16, 0, 0, 0, 0, 0}}, {{510.0f, 680.0f, 0, 0, 0, 0, 0}}, 2},
  }};
  if (displayFocusedCmapId_ < 1 || displayFocusedCmapId_ > 17)
    displayFocusedCmapId_ = 1;

  int rowIndex = 1;
  int itemIndex = 0;
  float currentCenter = 400.0f;
  for (std::size_t row = 0; row < kRows.size(); ++row) {
    for (int item = 0; item < kRows[row].count; ++item) {
      if (kRows[row].ids[static_cast<std::size_t>(item)] ==
          displayFocusedCmapId_) {
        rowIndex = static_cast<int>(row);
        itemIndex = item;
        currentCenter = kRows[row].centers[static_cast<std::size_t>(item)];
      }
    }
  }

  if (dx != 0) {
    const int count = kRows[static_cast<std::size_t>(rowIndex)].count;
    itemIndex = (itemIndex + dx + count) % count;
  } else if (dy != 0) {
    rowIndex = (rowIndex + dy + static_cast<int>(kRows.size())) %
               static_cast<int>(kRows.size());
    const auto &target = kRows[static_cast<std::size_t>(rowIndex)];
    float bestDistance = std::numeric_limits<float>::max();
    itemIndex = 0;
    for (int item = 0; item < target.count; ++item) {
      const float distance = std::abs(
          target.centers[static_cast<std::size_t>(item)] - currentCenter);
      if (distance < bestDistance) {
        bestDistance = distance;
        itemIndex = item;
      }
    }
  }
  displayFocusedCmapId_ =
      kRows[static_cast<std::size_t>(rowIndex)]
          .ids[static_cast<std::size_t>(itemIndex)];
  hoveredCmapId_ = -1;
}

void CrossDaysGameRuntime::MoveDisplayOptionsFocusTab(int direction) {
  static constexpr std::array<int, 17> kOrder = {
      17, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  auto it = std::find(kOrder.begin(), kOrder.end(), displayFocusedCmapId_);
  int index = it == kOrder.end() ? 1 : static_cast<int>(it - kOrder.begin());
  index = (index + (direction < 0 ? -1 : 1) +
           static_cast<int>(kOrder.size())) %
          static_cast<int>(kOrder.size());
  displayFocusedCmapId_ = kOrder[static_cast<std::size_t>(index)];
  hoveredCmapId_ = -1;
}

bool CrossDaysGameRuntime::SelectDisplayOptionsPopupItem(int index) {
  if (!engine_ || displayPopupKind_ == DisplayOptionsPopupKind::None ||
      index < 0 || index >= static_cast<int>(displayPopupItems_.size()))
    return false;
  if (index < static_cast<int>(displayPopupItemEnabled_.size()) &&
      !displayPopupItemEnabled_[static_cast<std::size_t>(index)]) {
    SetDisplayOptionsStatus(
        uiCatalog_.Text("ui.display.unavailable"));
    return false;
  }

  if (displayPopupKind_ == DisplayOptionsPopupKind::Confirmation) {
    if (index == 0) {
      return ConfirmDisplayOptionsChanges();
    }
    if (index == 1) {
      RevertDisplayOptionsChanges();
      return true;
    }
    return false;
  }

  auto settings = displayOptionsDraftActive_ ? displaySettingsDraft_
                                              : engine_->GetSettings();
  switch (displayPopupKind_) {
  case DisplayOptionsPopupKind::Resolution: {
    if (index >= static_cast<int>(displayModeChoices_.size()))
      return false;
    const SDL_DisplayID displayId = DisplayIdForIndex(settings.display);
    const SDL_DisplayMode *desktop = SDL_GetDesktopDisplayMode(displayId);
    if (!DisplayOptionsPolicy::SelectResolution(
            settings, displayModeChoices_[static_cast<std::size_t>(index)],
            desktop ? desktop->w : 0, desktop ? desktop->h : 0,
            desktop ? desktop->refresh_rate : 0.0f)) {
      SetDisplayOptionsStatus(
          uiCatalog_.Text("ui.display.status.failed"));
      return false;
    }
    // A windowed client cannot choose a physical refresh rate; retain the
    // active desktop rate while applying the selected client dimensions.
    if (settings.mode == Kotonoha::WindowMode::Windowed && desktop != nullptr)
      settings.refreshRate = desktop->refresh_rate;
    break;
  }
  case DisplayOptionsPopupKind::Upscaler: {
    static constexpr std::array<Kotonoha::UpscaleBackend, 5> kBackends = {
        Kotonoha::UpscaleBackend::None, Kotonoha::UpscaleBackend::Linear,
        Kotonoha::UpscaleBackend::MPV, Kotonoha::UpscaleBackend::MetalFX,
        Kotonoha::UpscaleBackend::Auto};
    if (index >= static_cast<int>(kBackends.size()))
      return false;
    const auto backend = kBackends[static_cast<std::size_t>(index)];
    if (!engine_->GetUpscaler().supports(backend)) {
      SetDisplayOptionsStatus(
          uiCatalog_.Text("ui.display.unavailable"));
      return false;
    }
    settings.upscaling.backend = backend;
    settings.upscaling.shaderFiles.clear();
    break;
  }
  case DisplayOptionsPopupKind::ShaderPreset: {
    if (!engine_->GetUpscaler().supports(Kotonoha::UpscaleBackend::MPV)) {
      SetDisplayOptionsStatus(
          uiCatalog_.Text("ui.display.status.shader_requires_mpv"));
      return false;
    }
    const auto presets = Kotonoha::UpscalePresets();
    if (index >= static_cast<int>(presets.size()))
      return false;
    settings.upscaling.backend = Kotonoha::UpscaleBackend::MPV;
    settings.upscaling.preset = presets[static_cast<std::size_t>(index)];
    settings.upscaling.factor = std::max(2.0f, settings.upscaling.factor);
    settings.upscaling.shaderFiles.clear();
    break;
  }
  case DisplayOptionsPopupKind::None:
  case DisplayOptionsPopupKind::Confirmation:
    return false;
  }

  const bool wasWindowedResolution =
      displayPopupKind_ == DisplayOptionsPopupKind::Resolution &&
      settings.mode == Kotonoha::WindowMode::Windowed;
  displaySettingsDraft_ = settings;
  displaySettingsDraft_.upscaling.shaderFiles.clear();
  UpdateDisplayOptionsDraftDirty();
  CloseDisplayOptionsPopup();
  if (wasWindowedResolution)
    SetDisplayOptionsStatus(
        uiCatalog_.Text("ui.display.status.refresh_desktop"));
  else if (displayOptionsDirty_)
    SetDisplayOptionsStatus(uiCatalog_.Text("ui.display.status.pending"));
  else
    SetDisplayOptionsStatus(uiCatalog_.Text("ui.display.status.no_changes"));
  return true;
}

CrossDaysDisplayOptionsViewState
CrossDaysGameRuntime::BuildDisplayOptionsViewState() const {
  CrossDaysDisplayOptionsViewState st;
  st.hoveredCmapId = hoveredCmapId_;
  st.focusedCmapId = displayFocusedCmapId_;
  st.dirty = displayOptionsDirty_;
  st.popupOpen = displayPopupKind_ != DisplayOptionsPopupKind::None;
  st.popupTitle = displayPopupTitle_;
  st.popupItems = displayPopupItems_;
  st.popupItemEnabled = displayPopupItemEnabled_;
  st.popupSelectedIndex = displayPopupSelectedIndex_;
  st.popupScrollOffset = displayPopupScrollOffset_;
  st.englishLabels = (uiCatalog_.Locale() != "ja");
  if (displayConfirmationPending_) {
    st.confirmationSecondsRemaining = std::max(
        0, static_cast<int>(std::ceil(displayConfirmationDeadlineSec_ -
                                      runtimeTimelineSec_)));
    st.statusText = uiCatalog_.Text("ui.display.status.confirm_remaining") +
                    " " + std::to_string(st.confirmationSecondsRemaining) +
                    "s";
  } else if (!displayStatus_.empty() &&
             runtimeTimelineSec_ < displayStatusUntilSec_) {
    st.statusText = displayStatus_;
  } else if (displayOptionsDirty_) {
    st.statusText = uiCatalog_.Text("ui.display.status.pending");
  } else if (displayPopupKind_ == DisplayOptionsPopupKind::Resolution &&
             displayOptionsDraftActive_ &&
             displaySettingsDraft_.mode == Kotonoha::WindowMode::Windowed) {
    st.statusText = uiCatalog_.Text("ui.display.status.refresh_desktop");
  }

  if (!engine_)
    return st;

  const auto &settings = displayOptionsDraftActive_ ? displaySettingsDraft_
                                                     : engine_->GetSettings();
  st.resizable = settings.resizable;
  st.vsync = settings.vsync;
  st.upscaleFactor = settings.upscaling.factor;
#if defined(KOTONOHA_ENABLE_UPSCALER) && KOTONOHA_ENABLE_UPSCALER
  st.upscalingEnabled = true;
#else
  st.upscalingEnabled = false;
#endif
  st.shaderPresetEnabled = st.upscalingEnabled &&
                           engine_->GetUpscaler().supports(
                               Kotonoha::UpscaleBackend::MPV);

  const SDL_DisplayID displayId = DisplayIdForIndex(settings.display);
  const SDL_DisplayMode *desktop = SDL_GetDesktopDisplayMode(displayId);
  const auto currentMode = CurrentDisplayModeChoice(settings, desktop);
  if (currentMode.refreshRate > 0.01f) {
    st.resolutionValue = Kotonoha::DisplayModeCatalog::Label(currentMode);
  } else {
    std::ostringstream label;
    label << currentMode.width << " x " << currentMode.height;
    st.resolutionValue = label.str();
  }
  if (!st.resolutionValue.empty())
    st.resolutionValue += " (current)";

  const auto backend = settings.upscaling.backend;
  const auto resolved = engine_->GetUpscaler().resolve(backend);
  st.upscalerValue = Kotonoha::UpscaleBackendName(backend);
  if (backend == Kotonoha::UpscaleBackend::Auto) {
    st.upscalerValue += " -> ";
    st.upscalerValue += Kotonoha::UpscaleBackendName(resolved);
  }
  st.shaderPresetValue =
      Kotonoha::UpscalePresetName(settings.upscaling.preset);
  return st;
}

void CrossDaysGameRuntime::PersistConfigBestEffort() {
  if (!persistence_)
    return;
  const auto layout = CrossDaysUiLayout::ForGrid(activeRes_);
  options_.windowWidth = layout.width;
  options_.windowHeight = layout.height;
  options_.widescreen16x9 = (activeRes_ != ResolutionGrid::Res800x600);
  options_.fullscreen = fullscreen_;
  auto cfg = CrossDaysUiModels::OptionsToConfigDat(options_, autoMode_);
  std::string err;
  (void)persistence_->SaveConfigDatAtomic(cfg, &err);
}

void CrossDaysGameRuntime::RefreshTitleBackground() {
  titleBgAssetId_.clear();
  if (!assets_)
    return;

  std::vector<std::string> candidates;
  if (bootConfig_.endBgView && persistence_) {
    const auto audit = persistence_->ComputeAudit(&session_);
    if (audit.allClear) {
      candidates.push_back("System/TITLE/END_ALL-COMPLETE_VER01.PNG");
    }
    const auto endings = CrossDaysUiModels::BuildEndingsModel(*persistence_);
    if (audit.lastEndNo >= 0 &&
        static_cast<std::size_t>(audit.lastEndNo) < endings.size() &&
        endings[static_cast<std::size_t>(audit.lastEndNo)].unlocked) {
      candidates.push_back(
          endings[static_cast<std::size_t>(audit.lastEndNo)].titleBgAsset);
    }
  }
  if (!bootConfig_.titleBaseFile.empty()) {
    candidates.push_back(bootConfig_.titleBaseFile);
  }
  candidates.push_back("System/TITLE/TITLEBASE.PNG");

  for (const auto &c : candidates) {
    if (surfaceResolver_) {
      const std::string resolved = surfaceResolver_->ResolveSystemAsset(c);
      if (!resolved.empty()) {
        titleBgAssetId_ = resolved;
        return;
      }
    } else if (assets_->contains(c)) {
      titleBgAssetId_ = c;
      return;
    }
  }
}

void CrossDaysGameRuntime::StartMenuBgmIfNeeded(const std::string &bgmKey) {
  if (!engine_ || !assets_ || bgmKey.empty() || !scenePlayer_)
    return;
  if (EqualsNoCaseAscii(activeMenuBgmKey_, bgmKey) && menuBgmPlayer_ &&
      menuBgmPlayer_->isOpen()) {
    return;
  }
  const std::string intro =
      scenePlayer_->ResolveMediaAssetId(bgmKey + "_INT", {".OGG", ".ogg"});
  const std::string loop =
      scenePlayer_->ResolveMediaAssetId(bgmKey + "_LOOP", {".OGG", ".ogg"});
  const std::string single =
      (intro.empty() && loop.empty())
          ? scenePlayer_->ResolveMediaAssetId(bgmKey, {".OGG", ".ogg"})
          : std::string{};
  const std::string first = !intro.empty() ? intro : (!loop.empty() ? loop : single);
  if (first.empty())
    return;
  try {
    if (!menuBgmPlayer_) {
      menuBgmPlayer_ =
          std::make_unique<Kotonoha::MediaPlayer>(engine_->GetAudio());
    }
    menuBgmPlayer_->stop();
    menuBgmPlayer_->open(*assets_, first, true, "bgm");
    menuBgmPlayer_->setBufferSeconds(2.0);
    menuBgmPlayer_->setPaused(false);
    menuBgmPlayer_->update(engine_->GetRenderer());
    activeMenuBgmKey_ = bgmKey;
    activeMenuBgmLoopAsset_ = !loop.empty() ? loop : single;
  } catch (const std::exception &) {
    ResetCursorIdleAndShow();
  StopMenuBgm();
  }
}

void CrossDaysGameRuntime::StopMenuBgm() {
  if (menuBgmPlayer_) {
    menuBgmPlayer_->stop();
    menuBgmPlayer_.reset();
  }
  activeMenuBgmKey_.clear();
  activeMenuBgmLoopAsset_.clear();
}

void CrossDaysGameRuntime::StartBootSequence() {
  screen_ = InteractiveScreen::BootLogo;
  bootElapsedSec_ = 0.0;
  ResetCursorIdleAndShow();
  StopMenuBgm();
  if (bootVideoPlayer_)
    bootVideoPlayer_->stop();

  if (bootConfig_.movieView && engine_ && assets_ && surfaceResolver_) {
    const std::string logoWmv =
        surfaceResolver_->ResolveSystemAsset(bootConfig_.ResolvedLogoAsset());
    if (!logoWmv.empty()) {
      try {
        if (!bootVideoPlayer_) {
          bootVideoPlayer_ =
              std::make_unique<Kotonoha::MediaPlayer>(engine_->GetAudio());
        }
        bootVideoPlayer_->open(*assets_, logoWmv, false, "movie");
        bootVideoPlayer_->setPaused(false);
        bootVideoPlayer_->update(engine_->GetRenderer(), 0.0);
      } catch (const std::exception &) {
        if (bootVideoPlayer_)
          bootVideoPlayer_->stop();
      }
    }
  }
}

float CrossDaysGameRuntime::ComputeBootLogoFadeAlpha() const noexcept {
  // Exact CrossDays.exe FUN_0040fad0 5-step Logo FSM timing:
  //   case 1: 1.0s fade-in (0.0 -> 1.0)
  //   case 2: WMV playback or 4.0s static PNG hold (1.0)
  //   case 3: 1.0s fade-out (1.0 -> 0.0) -> total 6.0s for static PNG
  if (screen_ != InteractiveScreen::BootLogo)
    return 1.0f;
  if (bootElapsedSec_ < 1.0) {
    return static_cast<float>(std::clamp(bootElapsedSec_, 0.0, 1.0));
  }
  if (!bootVideoPlayer_ || !bootVideoPlayer_->isOpen()) {
    if (bootElapsedSec_ >= 5.0) {
      return static_cast<float>(std::clamp(6.0 - bootElapsedSec_, 0.0, 1.0));
    }
  }
  return 1.0f;
}

void CrossDaysGameRuntime::AdvanceBootMedia(double dtSeconds) {
  if (!engine_)
    return;
  bootElapsedSec_ += dtSeconds;
  if (screen_ == InteractiveScreen::BootLogo) {
    auto finishBootLogo = [&]() {
      if (persistence_)
        persistence_->SetFlagLogo(true);
      const std::string opWmv =
          surfaceResolver_
              ? surfaceResolver_->ResolveSystemAsset("SYSTEM/CROSSDAYSOP.WMV")
              : std::string{};
      if (bootConfig_.movieView && !opWmv.empty()) {
        screen_ = InteractiveScreen::BootOpening;
        bootElapsedSec_ = 0.0;
        try {
          if (!bootVideoPlayer_) {
            bootVideoPlayer_ =
                std::make_unique<Kotonoha::MediaPlayer>(engine_->GetAudio());
          }
          bootVideoPlayer_->open(*assets_, opWmv, false, "movie");
          bootVideoPlayer_->setPaused(false);
          bootVideoPlayer_->update(engine_->GetRenderer(), 0.0);
        } catch (const std::exception &) {
          NavigateTo(InteractiveScreen::Title, false);
        }
      } else {
        NavigateTo(InteractiveScreen::Title, false);
      }
    };
    if (bootVideoPlayer_ && bootVideoPlayer_->isOpen()) {
      bootVideoPlayer_->update(engine_->GetRenderer(), bootElapsedSec_);
      if (bootVideoPlayer_->finished()) {
        bootVideoPlayer_->stop();
        finishBootLogo();
      }
    } else if (bootElapsedSec_ >= 6.0) {
      finishBootLogo();
    }
  } else if (screen_ == InteractiveScreen::BootOpening) {
    if (bootVideoPlayer_ && bootVideoPlayer_->isOpen()) {
      bootVideoPlayer_->update(engine_->GetRenderer(), bootElapsedSec_);
      if (bootVideoPlayer_->finished()) {
        bootVideoPlayer_->stop();
        NavigateTo(InteractiveScreen::Title, false);
      }
    } else {
      NavigateTo(InteractiveScreen::Title, false);
    }
  }
}

void CrossDaysGameRuntime::TriggerTelopIfEligible(int route, int scene,
                                                  int episode) {
  if (CrossDaysBootConfig::ShouldTriggerEpisodeTelop(route, scene)) {
    telopActive_ = true;
    telopEpisode_ = std::clamp(episode, 1, 4);
    telopElapsedSec_ = 0.0;
  } else {
    telopActive_ = false;
    telopElapsedSec_ = 0.0;
  }
}

bool CrossDaysGameRuntime::IsEnglishPatchLayerActive() const noexcept {
  const auto *cdProvider =
      dynamic_cast<const CrossDaysAssetProvider *>(assets_.get());
  return cdProvider != nullptr && cdProvider->IsEnglishPatchActive();
}

void CrossDaysGameRuntime::PlayUiSfxBestEffort(UiSfxKind kind,
                                               const char *actionTag,
                                               int cmapId) {
  if (surfaceResolver_ && engine_) {
    if (surfaceResolver_->PlayUiSfx(kind, engine_->GetRenderer())) {
      ++uiSfxTriggerCount_;
      uiSfxHistory_.push_back(UiSfxEventRecord{
          screen_, actionTag != nullptr ? std::string(actionTag) : std::string{},
          cmapId, kind, CrossDaysUiSurfaceResolver::UiSfxAssetId(kind)});
    }
  }
}

bool CrossDaysGameRuntime::IsMenuBarButtonEnabled(
    int buttonIndex) const noexcept {
  // Exact SystemMenu.dll FUN_1000c9c0 button-enabled predicate:
  //  - 0..3 (Auto, Pause, Back, Skip), 12..13 (Options, TopMenu): always on
  //  - 4..8 (Speed x1..x5): host+0xc0 false && host+0x70 true; SetSELECT
  //    modal gate applies to keyboard speed, not these mouse buttons.
  //  - 9..11 (Save, Load, BackLog): !IsReplayActive
  if (buttonIndex < 0 || buttonIndex > 13)
    return false;
  if (buttonIndex <= 3 || buttonIndex == 12 || buttonIndex == 13)
    return true;
  if (buttonIndex >= 4 && buttonIndex <= 8) {
    const bool skipAllowed = scenePlayer_ && scenePlayer_->IsSkipAllowedNow();
    return skipAllowed;
  }
  if (buttonIndex >= 9 && buttonIndex <= 11) {
    return !(bridge_ && bridge_->IsReplayActive());
  }
  return false;
}

void CrossDaysGameRuntime::TriggerMenuBarHoverNote(int buttonIndex,
                                                   int cmapId) {
  if (!surfaceResolver_ || !engine_)
    return;
  const int noteNum = menuBarNoteIndex_ + 1; // 1..41
  std::string resolvedAsset;
  const int slot = surfaceResolver_->PlayMenuBarNote(
      noteNum, engine_->GetRenderer(), &resolvedAsset);
  const bool poolFull =
      (slot < 0) &&
      (surfaceResolver_->ActiveMenuBarNoteSlotCount() >=
       CrossDaysUiSurfaceResolver::kMenuBarNotePoolSize);

  MenuBarNoteEventRecord rec{};
  rec.noteNumber1Based = noteNum;
  rec.cmapId = cmapId;
  rec.buttonIndex = buttonIndex;
  rec.poolSlot = slot;
  rec.droppedPoolFull = poolFull;
  rec.assetId = resolvedAsset.empty()
                    ? CrossDaysUiSurfaceResolver::MenuBarNoteAssetId(noteNum)
                    : resolvedAsset;
  rec.gameplayPaused = scenePlayer_ && scenePlayer_->IsPaused();
  rec.gameplayRate = scenePlayer_ ? scenePlayer_->PlaybackRate() : 1.0;
  rec.grid = activeRes_;
  rec.timelineSeconds = runtimeTimelineSec_;
  menuBarNoteHistory_.push_back(std::move(rec));

  // Exact SystemMenu.dll FUN_1000dc30: +0x90 increments 0..40 wrapping 40->0.
  menuBarNoteIndex_ =
      (menuBarNoteIndex_ + 1 >= CrossDaysUiSurfaceResolver::kMenuBarNoteCount)
          ? 0
          : (menuBarNoteIndex_ + 1);
}

std::size_t CrossDaysGameRuntime::ActiveMenuBarNoteSlotCount() const noexcept {
  return surfaceResolver_ ? surfaceResolver_->ActiveMenuBarNoteSlotCount() : 0u;
}

std::size_t CrossDaysGameRuntime::PeakMenuBarNoteSlotCount() const noexcept {
  return surfaceResolver_ ? surfaceResolver_->PeakMenuBarNoteSlotCount() : 0u;
}

void CrossDaysGameRuntime::BeginGameplayFadeOut(PendingGameplayEntryKind kind,
                                                int slotOrIndex,
                                                std::string targetKey,
                                                double durationSec) {
  // Exact CrossDays.exe FUN_0040fe80 case 3 / FUN_004100c0 case 5 /
  // FUN_00414bf0 case 8 / FUN_00411740:1145:
  // lock inputs, keep TitleBGM/SystemBGM playing during linear fade-to-black,
  // hold solid black while initializing target, then run 1000ms Gameplay/Title
  // fade-in from black (0x4161b0 + FUN_00414b20:342-355 / FUN_0040fe80 case 0).
  menuAnim_ = {};
  gameplayTransition_ = {};
  gameplayTransition_.phase = GameplayTransitionPhase::FadeOutToBlack;
  gameplayTransition_.kind = kind;
  gameplayTransition_.slotOrIndex = slotOrIndex;
  gameplayTransition_.targetKey = std::move(targetKey);
  gameplayTransition_.elapsedSec = 0.0;
  gameplayTransition_.durationSec = std::max(0.05, durationSec);
  gameplayTransition_.holdElapsedSec = 0.0;
  // START has lookahead=0 (0x416d8d/8f, 0x4162a7..be), then waits
  // for the first nonzero story tick. Other entry holds remain unchanged.
  gameplayTransition_.holdDurationSec =
      kind == PendingGameplayEntryKind::NewGameFromTitle ? 0.0 : 0.05;
  gameplayTransition_.blackAlpha = 0.0f;
  gameplayTransition_.committed = false;
  hoveredCmapId_ = -1;
  hoveredBackLogRow_ = -1;
  menuBarHoveredButton_ = -1;
  ResetCursorIdleAndShow();
}

void CrossDaysGameRuntime::BeginManualSceneTransition(
    PendingGameplayEntryKind kind) {
  // Exact CrossDays.exe FUN_00414140 + FUN_00417a80 + FUN_00414b20:342-355:
  //   Stage 1 (case 0..1): pause FilmEngine (FUN_004135d0), lock inputs,
  //     1000ms linear fade-out to black (FUN_00414220 -> FUN_00414190(1,1000)).
  //   Stage 2 (case 2..4): hide HUD (FUN_00413550), execute Skip/Back/SuperSkip
  //     atomically while SOLID BLACK (alpha=1.0), hold solid black 100ms
  //     (Sleep(100) at FUN_00417a80:140).
  //   Stage 3 (case 5 -> FUN_00414b20:342-355): resume FilmEngine (FUN_00413640),
  //     restore HUD (FUN_004134c0), 1000ms linear fade-in from black (1->0)
  //     while the destination scene plays LIVE!
  if (scenePlayer_) {
    if (scenePlayer_->HasPauseHold(CrossDaysScenePlayer::PauseReason::Manual)) {
      scenePlayer_->ReleasePauseHold(CrossDaysScenePlayer::PauseReason::Manual);
    }
    scenePlayer_->AcquirePauseHold(
        CrossDaysScenePlayer::PauseReason::ModalOverlay);
    manualNavPauseHoldActive_ = true;
  }
  menuAnim_ = {};
  gameplayTransition_ = {};
  gameplayTransition_.phase = GameplayTransitionPhase::FadeOutToBlack;
  gameplayTransition_.kind = kind;
  gameplayTransition_.slotOrIndex = -1;
  gameplayTransition_.elapsedSec = 0.0;
  gameplayTransition_.durationSec = 1.0;
  gameplayTransition_.holdElapsedSec = 0.0;
  gameplayTransition_.holdDurationSec = 0.10; // Exact Sleep(100) at FUN_00417a80:140
  gameplayTransition_.blackAlpha = 0.0f;
  gameplayTransition_.committed = false;
  hoveredCmapId_ = -1;
  hoveredBackLogRow_ = -1;
  menuBarHoveredButton_ = -1;
  ResetCursorIdleAndShow();
}

bool CrossDaysGameRuntime::CommitPendingGameplayEntry(std::string *errorOut) {
  const auto kind = gameplayTransition_.kind;
  const int slotOrIndex = gameplayTransition_.slotOrIndex;
  const std::string targetKey = gameplayTransition_.targetKey;
  const bool inBlackHold =
      (gameplayTransition_.phase == GameplayTransitionPhase::BlackHoldInit);
  if (!inBlackHold) {
    gameplayTransition_ = {};
  } else {
    gameplayTransition_.committed = true;
  }

  auto fail = [&](std::string msg) {
    lastError_ = msg;
    if (errorOut != nullptr)
      *errorOut = std::move(msg);
    if (manualNavPauseHoldActive_ && scenePlayer_) {
      scenePlayer_->ReleasePauseHold(
          CrossDaysScenePlayer::PauseReason::ModalOverlay);
      manualNavPauseHoldActive_ = false;
    }
    if (inBlackHold) {
      gameplayTransition_ = {};
    }
    return false;
  };

  if (kind == PendingGameplayEntryKind::ExitGame) {
    if (persistence_) {
      PersistConfigBestEffort();
      std::string err;
      (void)persistence_->FlushGlobalFlagIfDirty(&err);
    }
    ResetCursorIdleAndShow();
  StopMenuBgm();
    if (scenePlayer_)
      scenePlayer_->Stop(false);
    manualNavPauseHoldActive_ = false;
    gameplayTransition_ = {};
    quitRequested_ = true;
    return true;
  }
  if (kind == PendingGameplayEntryKind::ReturnToTitle) {
    if (bridge_)
      bridge_->StopReplay();
    backDoublePressArmed_ = false;
    manualNavPauseHoldActive_ = false;
    gameplayTransition_ = {};
    CompleteScreenNavigationImmediate(InteractiveScreen::Title,
                                      InteractiveScreen::Playing);
    return true;
  }
  if (kind == PendingGameplayEntryKind::ManualSkip) {
    return ExecuteManualSkipImmediate(errorOut);
  }
  if (kind == PendingGameplayEntryKind::ManualSuperSkip) {
    return ExecuteManualSuperSkipImmediate(errorOut);
  }
  if (kind == PendingGameplayEntryKind::ManualBackRewind) {
    return ExecuteManualBackRewindImmediate(errorOut);
  }
  if (kind == PendingGameplayEntryKind::ManualBackPrevious) {
    return ExecuteManualBackPreviousImmediate(errorOut);
  }

  if (kind == PendingGameplayEntryKind::NewGameFromTitle) {
    uiModels_.ClearBackLog();
    bridge_->StopReplay();
    SetExplicitPlaybackSpeed(0);
    GameplayBridgeAdvanceReport rep{};
    std::string err;
    if (!bridge_->StartNewGame(&rep, &err))
      return fail(err);
    uiModels_.BeginBackLogScene(rep.scene.sceneKey);
    Kotonoha_KtrfError kerr{};
    (void)persistence_->SyncGlobalFlagToSession(&session_, &kerr);
    scenePlayer_->SetCurrentSceneAlreadyRead(
        persistence_->IsScriptRead(rep.scene.sceneKey));
    TriggerTelopIfEligible(rep.scene.route, rep.scene.scene, rep.scene.episode);
    ResetChoiceOverlayImmediate();
    menuBarOpen_ = false;
    menuBarFadeAlpha_ = 0.0f;
    statusBanner_ = "Playing " + rep.scene.sceneKey;
    CompleteScreenNavigationImmediate(InteractiveScreen::Playing, screen_);
    if (engine_)
      scenePlayer_->Advance(engine_->GetRenderer(), 0.0);
    return true;
  }
  if (kind == PendingGameplayEntryKind::LoadSlot) {
    CrossDaysSaveSlotSummary sum{};
    std::string err;
    // Exact CrossDays.exe FUN_0041bfd0 -> FUN_0041bce0: reset the visual
    // BackLog vector/map before parsing the incoming SLog, not after loading
    // its final scene. A load must not retain lines from the abandoned branch.
    uiModels_.ClearBackLog();
    CrossDaysSaveSlotSummary preview{};
    const auto slotPreviews =
        persistence_->ListSaveSlots(CrossDaysPersistence::kRetailMaxSaveSlots);
    const auto previewIt = std::find_if(
        slotPreviews.begin(), slotPreviews.end(),
        [slotOrIndex](const CrossDaysSaveSlotSummary &slot) {
          return slot.slotIndex == slotOrIndex && slot.occupied;
        });
    CrossDaysScenePlayer::PreparedScene preparedScene{};
    bool hasPreparedScene = false;
    if (previewIt != slotPreviews.end() && !previewIt->sceneKey.empty()) {
      preview = *previewIt;
      if (!scenePlayer_->PrepareSceneFromProvider(
              "Script/" + preview.sceneKey, &preparedScene, &err))
        return fail(err);
      hasPreparedScene = true;
    }
    if (!persistence_->LoadSlot(slotOrIndex, &session_, &sum, &err))
      return fail(err);
    if (!hasPreparedScene)
      return fail("Loaded SLog slot has no preflighted tag-1 ORS scene");
    SetExplicitPlaybackSpeed(0);
    GameplayBridgeAdvanceReport rep{};
    if (!bridge_->LoadPreparedCurrentScene(std::move(preparedScene), &rep,
                                           &err))
      return fail(err);
    uiModels_.BeginBackLogScene(rep.scene.sceneKey);
    scenePlayer_->SetCurrentSceneAlreadyRead(
        persistence_->IsScriptRead(rep.scene.sceneKey));
    telopActive_ = false;
    menuBarOpen_ = false;
    menuBarFadeAlpha_ = 0.0f;
    ResetChoiceOverlayImmediate();
    statusBanner_ = "Loaded slot " + std::to_string(slotOrIndex + 1);
    CompleteScreenNavigationImmediate(InteractiveScreen::Playing, screen_);
    if (engine_)
      scenePlayer_->Advance(engine_->GetRenderer(), 0.0);
    return true;
  }
  if (kind == PendingGameplayEntryKind::ReplayItem) {
    const auto &playlists = CrossDaysUiModels::CanonicalReplayPlaylists();
    const auto it = playlists.find(targetKey);
    if (it == playlists.end())
      return fail("Unknown Replay playlist: " + targetKey);
    SetExplicitPlaybackSpeed(0);
    std::string err;
    if (!bridge_->StartReplayPlaylist(it->second, &err))
      return fail(err);
    if (persistence_)
      persistence_->SetReplayReadSuppression(true);
    scenePlayer_->SetCurrentSceneAlreadyRead(true);
    scenePlayer_->SetChoicesSuppressed(true);
    ResetChoiceOverlayImmediate();
    telopActive_ = false;
    menuBarOpen_ = false;
    menuBarFadeAlpha_ = 0.0f;
    CompleteScreenNavigationImmediate(InteractiveScreen::Playing, screen_);
    if (engine_)
      scenePlayer_->Advance(engine_->GetRenderer(), 0.0);
    return true;
  }
  if (kind == PendingGameplayEntryKind::RouteMapCheckpoint) {
    SetExplicitPlaybackSpeed(0);
    GameplayBridgeAdvanceReport rep{};
    std::string err;
    if (!bridge_->JumpToCheckpoint(targetKey, &rep, &err))
      return fail(err);
    uiModels_.BeginBackLogScene(rep.scene.sceneKey);
    scenePlayer_->SetChoicesSuppressed(false);
    ResetChoiceOverlayImmediate();
    scenePlayer_->SetCurrentSceneAlreadyRead(
        persistence_->IsScriptRead(rep.scene.sceneKey));
    TriggerTelopIfEligible(rep.scene.route, rep.scene.scene, rep.scene.episode);
    menuBarOpen_ = false;
    menuBarFadeAlpha_ = 0.0f;
    CompleteScreenNavigationImmediate(InteractiveScreen::Playing, screen_);
    if (engine_)
      scenePlayer_->Advance(engine_->GetRenderer(), 0.0);
    return true;
  }
  return false;
}

std::string CrossDaysGameRuntime::FormatCurrentTimestampLabel(
    const std::string &sceneKey, int episode) const {
  std::time_t now = std::time(nullptr);
  std::tm tmBuf{};
#if defined(_WIN32)
  localtime_s(&tmBuf, &now);
#else
  localtime_r(&now, &tmBuf);
#endif
  char buf[96];
  std::snprintf(buf, sizeof(buf), "%04d/%02d/%02d %02d:%02d  Ep.%d (%s)",
                tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
                tmBuf.tm_hour, tmBuf.tm_min, episode, sceneKey.c_str());
  return buf;
}

namespace {

bool IsTopLevelMenuOrPopupScreen(InteractiveScreen s) noexcept {
  return s == InteractiveScreen::Save || s == InteractiveScreen::Load ||
         s == InteractiveScreen::Replay || s == InteractiveScreen::RouteMap ||
         s == InteractiveScreen::BackLog || s == InteractiveScreen::Options ||
         s == InteractiveScreen::SomCon || s == InteractiveScreen::ExitConfirm ||
         s == InteractiveScreen::TitleConfirm;
}

bool IsInMenuConfirmPopupScreen(InteractiveScreen s) noexcept {
  return s == InteractiveScreen::OverwriteConfirm ||
         s == InteractiveScreen::LoadConfirm;
}

} // namespace

void CrossDaysGameRuntime::ResetCursorIdleAndShow() {
  cursorIdleElapsedSec_ = 0.0;
  if (cursorHiddenByIdle_) {
    cursorHiddenByIdle_ = false;
    if (!config_.headlessSmoke) {
      (void)SDL_ShowCursor();
    }
  }
}

void CrossDaysGameRuntime::ExitReplayToReplayMenu() {
  // Exact SystemMenu.dll FUN_1000dc30:205-209 (host+0xb8 && host+0xf8 ->
  // host+0x38(-1); host+0xb0(8)) + CrossDays.exe FUN_00414bf0 case 8:
  // Right-click or ESC during Replay exits cleanly back to the Replay menu!
  PlayUiSfxBestEffort(UiSfxKind::Cancel, "replay.exit", -1);
  if (bridge_)
    bridge_->StopReplay();
  if (scenePlayer_) {
    scenePlayer_->Stop(false);
    scenePlayer_->StopStandaloneVoice();
    scenePlayer_->ClearAllPauseHolds();
    scenePlayer_->SetChoicesSuppressed(false);
  }
  if (persistence_) {
    persistence_->SetReplayReadSuppression(false);
  }
  pausedByFocusLoss_ = false;
  manualNavPauseHoldActive_ = false;
  backDoublePressArmed_ = false;
  ResetChoiceOverlayImmediate();
  menuBarOpen_ = false;
  menuBarOpenedByHover_ = false;
  menuBarFadeAlpha_ = 0.0f;
  gameplayTransition_ = {};
  ResetCursorIdleAndShow();
  returnScreen_ = InteractiveScreen::Title;
  NavigateTo(InteractiveScreen::Replay, false);
}

void CrossDaysGameRuntime::CompleteScreenNavigationImmediate(
    InteractiveScreen next, InteractiveScreen prevScreen) {
  screen_ = next;
  SyncEngineGameState();
  hoveredCmapId_ = -1;
  hoveredBackLogRow_ = -1;
  menuBarHoveredButton_ = -1;
  ResetCursorIdleAndShow();
  // Exact CrossDays.exe FUN_0040fe80 case 0: entering Title from Boot/OP or
  // Gameplay runs a 1000ms linear fade-in from solid black (skipped when
  // returning to Title from Options/Load/Replay/Exit!).
  const bool titleFromBootOrGame =
      (next == InteractiveScreen::Title) &&
      (prevScreen == InteractiveScreen::BootLogo ||
       prevScreen == InteractiveScreen::BootOpening ||
       prevScreen == InteractiveScreen::Playing ||
       (prevScreen == InteractiveScreen::TitleConfirm &&
        returnScreen_ == InteractiveScreen::Playing));
  if (titleFromBootOrGame && ShouldUseAuthenticGameplayFade()) {
    titleEntranceBlackFadeActive_ = true;
    titleEntranceBlackFadeElapsed_ = 0.0;
    titleEntranceBlackAlpha_ = 1.0f;
  } else {
    titleEntranceBlackFadeActive_ = false;
    titleEntranceBlackFadeElapsed_ = 0.0;
    titleEntranceBlackAlpha_ = 0.0f;
  }

  if (next == InteractiveScreen::Title) {
    ResetChoiceOverlayImmediate();
    menuBarOpen_ = false;
    menuBarFadeAlpha_ = 0.0f;
  }

  if (next != InteractiveScreen::BootLogo &&
      next != InteractiveScreen::BootOpening && bootVideoPlayer_) {
    bootVideoPlayer_->stop();
  }

  if (scenePlayer_) {
    if (next == InteractiveScreen::Playing) {
      ResetCursorIdleAndShow();
  StopMenuBgm();
      scenePlayer_->StopStandaloneVoice();
      // Exact CrossDays.exe FUN_00411d30 refcounted resume: releasing the
      // ModalOverlay hold NEVER clobbers an active Manual or FocusLoss pause!
      scenePlayer_->ReleasePauseHold(
          CrossDaysScenePlayer::PauseReason::ModalOverlay);
      const bool replayActive = (bridge_ && bridge_->IsReplayActive());
      scenePlayer_->SetChoicesSuppressed(replayActive);
      if (persistence_)
        persistence_->SetReplayReadSuppression(replayActive);
    } else if (next == InteractiveScreen::Title) {
      scenePlayer_->Stop(false);
      scenePlayer_->ClearAllPauseHolds();
      pausedByFocusLoss_ = false;
      scenePlayer_->SetChoicesSuppressed(false);
      if (persistence_) {
        persistence_->SetReplayReadSuppression(false);
        std::string err;
        (void)persistence_->FlushGlobalFlagIfDirty(&err);
      }
      RefreshTitleBackground();
      if (!config_.headlessSmoke) {
        StartMenuBgmIfNeeded(bootConfig_.titleBgm);
      }
    } else {
      // Overlay / system menu while playing acquires ModalOverlay pause hold.
      scenePlayer_->AcquirePauseHold(
          CrossDaysScenePlayer::PauseReason::ModalOverlay);
      // Exact FUN_004100c0:250 & FUN_00414bf0:44: ExitConfirm keeps TitleBGM
      // (and neither ExitConfirm nor TitleConfirm starts SystemBGM).
      if (returnScreen_ == InteractiveScreen::Title && !config_.headlessSmoke &&
          next != InteractiveScreen::ExitConfirm &&
          next != InteractiveScreen::TitleConfirm) {
        StartMenuBgmIfNeeded(bootConfig_.systemBgm);
      }
    }
  }
}

void CrossDaysGameRuntime::NavigateTo(InteractiveScreen next,
                                      bool rememberReturn) {
  const InteractiveScreen prevScreen = screen_;
  if (next == InteractiveScreen::SomCon &&
      prevScreen != InteractiveScreen::SomCon) {
    if (!BeginDisplayOptionsDraft())
      return;
    RefreshDisplayModeChoices();
  } else if (prevScreen == InteractiveScreen::SomCon &&
             next != InteractiveScreen::SomCon) {
    if (!DiscardDisplayOptionsDraft())
      return;
  } else if (displayPopupKind_ != DisplayOptionsPopupKind::None) {
    CloseDisplayOptionsPopup();
  }
  const bool loadToRouteMap =
      (prevScreen == InteractiveScreen::Load &&
       next == InteractiveScreen::RouteMap);
  if (loadToRouteMap) {
    routeMapOpenedFromLoad_ = true;
  } else if (next != InteractiveScreen::RouteMap) {
    routeMapOpenedFromLoad_ = false;
  }
  const bool optionsToSomCon =
      (prevScreen == InteractiveScreen::Options &&
       next == InteractiveScreen::SomCon);
  if (optionsToSomCon) {
    somConOpenedFromOptions_ = true;
  } else if (next != InteractiveScreen::SomCon) {
    somConOpenedFromOptions_ = false;
  }
  if (rememberReturn && !loadToRouteMap && !optionsToSomCon &&
      prevScreen != InteractiveScreen::SomCon &&
      prevScreen != InteractiveScreen::ExitConfirm &&
      prevScreen != InteractiveScreen::TitleConfirm &&
      prevScreen != InteractiveScreen::OverwriteConfirm &&
      prevScreen != InteractiveScreen::LoadConfirm) {
    returnScreen_ = prevScreen;
  }

  if (!ShouldUseAuthenticMenuAnimations()) {
    menuAnim_ = {};
    CompleteScreenNavigationImmediate(next, prevScreen);
    return;
  }

  // Exact SystemMenu.dll FUN_10008c90:692-699 & FUN_1000bbc0:297-304:
  // In-menu Save/Load confirmation popups appear/dismiss INSTANTLY (0ms) at
  // full opacity directly inside the parent Save/Load menu (zero SYSBASE anim).
  if ((prevScreen == InteractiveScreen::Save &&
       next == InteractiveScreen::OverwriteConfirm) ||
      (prevScreen == InteractiveScreen::OverwriteConfirm &&
       next == InteractiveScreen::Save) ||
      (prevScreen == InteractiveScreen::Load &&
       next == InteractiveScreen::LoadConfirm) ||
      (prevScreen == InteractiveScreen::LoadConfirm &&
       next == InteractiveScreen::Load)) {
    menuAnim_ = {};
    CompleteScreenNavigationImmediate(next, prevScreen);
    return;
  }

  // Exact CrossDays.exe FUN_004100c0 case 2 (500ms from Title) &
  // FUN_00414bf0 case 2 (750ms from Playing): SYSBASE.PNG top-down vertical
  // unroll + alpha 0->1, then mount menu at instant full opacity!
  if ((prevScreen == InteractiveScreen::Title ||
       prevScreen == InteractiveScreen::Playing) &&
      IsTopLevelMenuOrPopupScreen(next)) {
    if (prevScreen == InteractiveScreen::Playing && scenePlayer_) {
      scenePlayer_->AcquirePauseHold(
          CrossDaysScenePlayer::PauseReason::ModalOverlay);
    }
    menuAnim_ = {};
    menuAnim_.phase = MenuAnimationPhase::OpeningUnroll;
    menuAnim_.targetScreen = next;
    menuAnim_.hasChainedNext = false;
    menuAnim_.elapsedSec = 0.0;
    menuAnim_.durationSec =
        (prevScreen == InteractiveScreen::Playing) ? 0.75 : 0.50;
    menuAnim_.heightFraction = 0.0f;
    menuAnim_.alpha = 0.0f;
    hoveredCmapId_ = -1;
    hoveredBackLogRow_ = -1;
    menuBarHoveredButton_ = -1;
    return;
  }

  // Exact CrossDays.exe FUN_004100c0 case 7 & FUN_00414bf0 case 6:
  // Closing a top-level menu/popup back to Title or Playing unmounts the menu
  // immediately and fades full-height SYSBASE.PNG from alpha 1->0 over 500ms!
  if ((IsTopLevelMenuOrPopupScreen(prevScreen) ||
       IsInMenuConfirmPopupScreen(prevScreen)) &&
      (next == InteractiveScreen::Title ||
       next == InteractiveScreen::Playing) &&
      next == returnScreen_) {
    // Keep gameplay paused & MenuBar hidden until the 500ms close fade ends
    // (exact FUN_00414bf0 case 6 -> case 7).
    screen_ = next;
    SyncEngineGameState();
    hoveredCmapId_ = -1;
    hoveredBackLogRow_ = -1;
    menuBarHoveredButton_ = -1;
    if (scenePlayer_)
      scenePlayer_->StopStandaloneVoice();
    if (next == InteractiveScreen::Title) {
      RefreshTitleBackground();
      if (!config_.headlessSmoke) {
        StartMenuBgmIfNeeded(bootConfig_.titleBgm);
      }
    }
    menuAnim_ = {};
    menuAnim_.phase = MenuAnimationPhase::ClosingFadeOut;
    menuAnim_.targetScreen = next;
    menuAnim_.hasChainedNext = false;
    menuAnim_.elapsedSec = 0.0;
    menuAnim_.durationSec = 0.50;
    menuAnim_.heightFraction = 1.0f;
    menuAnim_.alpha = 1.0f;
    return;
  }

  // Exact CrossDays.exe FUN_004100c0 / FUN_00414bf0 sibling menu switch
  // (Options <-> SomCon, Load <-> RouteMap): 500ms close fade -> 500/750ms open!
  if (IsTopLevelMenuOrPopupScreen(prevScreen) &&
      IsTopLevelMenuOrPopupScreen(next) && prevScreen != next) {
    screen_ = returnScreen_;
    SyncEngineGameState();
    hoveredCmapId_ = -1;
    hoveredBackLogRow_ = -1;
    menuBarHoveredButton_ = -1;
    menuAnim_ = {};
    menuAnim_.phase = MenuAnimationPhase::ClosingFadeOut;
    menuAnim_.targetScreen = returnScreen_;
    menuAnim_.chainedNextScreen = next;
    menuAnim_.hasChainedNext = true;
    menuAnim_.elapsedSec = 0.0;
    menuAnim_.durationSec = 0.50;
    menuAnim_.heightFraction = 1.0f;
    menuAnim_.alpha = 1.0f;
    return;
  }

  menuAnim_ = {};
  CompleteScreenNavigationImmediate(next, prevScreen);
}

void CrossDaysGameRuntime::RenderMenuBaseSheetOverlay(
    Kotonoha::RendererRef renderer) {
  if (menuAnim_.phase == MenuAnimationPhase::None || menuAnim_.alpha <= 0.001f)
    return;
  const float hBase =
      std::clamp(menuAnim_.heightFraction, 0.0f, 1.0f) * 450.0f;
  if (hBase <= 0.01f)
    return;

  if (surfaceResolver_) {
    const std::string resolved =
        surfaceResolver_->ResolveSystemAsset("System/SYSTEM/SYSBASE.PNG");
    if (!resolved.empty()) {
      UiRenderPlan sheetPlan;
      sheetPlan.screenId = "base_sheet_anim";
      UiDrawOp op;
      op.kind = UiDrawKind::FullTexture;
      op.textureAssetId = resolved;
      op.dstBase = {0.0f, 0.0f, 800.0f, hBase};
      op.alpha = static_cast<std::uint8_t>(
          std::clamp(std::lround(menuAnim_.alpha * 255.0f), 0L, 255L));
      sheetPlan.ops.push_back(std::move(op));
      surfaceResolver_->ExecutePlan(renderer, sheetPlan, activeRes_, false,
                                    uiFont_.get(), smallFont_.get(), 1.0f);
      return;
    }
  }
  // Fallback solely for synthetic unit tests lacking System/SYSTEM/SYSBASE.PNG
  const auto layout = CrossDaysUiLayout::ForGrid(activeRes_);
  const SDL_FRect dst =
      layout.ProjectToLogical1280x720(0.0f, 0.0f, 800.0f, hBase);
  const std::uint8_t a = static_cast<std::uint8_t>(
      std::clamp(std::lround(menuAnim_.alpha * 200.0f), 0L, 255L));
  SDL_SetRenderDrawBlendMode(&renderer, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(&renderer, 20, 28, 36, a);
  SDL_RenderFillRect(&renderer, &dst);
}

void CrossDaysGameRuntime::SetExplicitPlaybackSpeed(
    int index, bool armMenuBarSpeedSpriteRefresh) {
  // FUN_004136e0: explicit speed selection synchronizes both index words,
  // but if +0x36c already equals the request it only writes +0x370 and skips
  // rate/audio work. The caller's MenuBar +0x24 latch is still independent.
  const int requestedIndex = std::clamp(index, 0, 4);
  const bool changed = requestedIndex != playbackSpeedIndex_;
  savedPlaybackSpeedIndex_ = requestedIndex;
  if (changed) {
    playbackSpeedIndex_ = requestedIndex;
    if (scenePlayer_)
      scenePlayer_->SetPlaybackRate(
          CrossDaysScenePlayer::kOriginalSpeedTable[playbackSpeedIndex_]);
  }
  if (armMenuBarSpeedSpriteRefresh) {
    // CrossDays.exe 0x414f40 / 0x411e10 call MenuBar vtable +0x24(1)
    // after host+0x74(index). Retail stores this as the +0x88 dirty latch;
    // geometry is refreshed later by SystemMenu.dll 0x1000dc30.
    menuBarSpeedSpriteRefreshPending_ = true;
  }
}

void CrossDaysGameRuntime::UpdateMenuBarSpeedSprite() {
  if (!menuBarSpeedSpriteRefreshPending_ ||
      screen_ != InteractiveScreen::Playing || !scenePlayer_ ||
      !scenePlayer_->IsLoaded()) {
    return;
  }
  // Retail 0x1000dc30 requires host+0xc0()==false and host+0x70()!=0 before
  // assigning geometry to this+0x7c and clearing +0x88. Static x86 at
  // CrossDays.exe 0x412610 proves host+0xc0 tests main+0x430 (EndRoll),
  // main+0x12c (active script context) and host+0x18 (script-read query);
  // IsSkipAllowedNow models that composite with the loaded-scene invariant.
  if (!scenePlayer_->IsSkipAllowedNow())
    return;
  menuBarSpeedSpriteIndex_ = playbackSpeedIndex_;
  menuBarSpeedSpriteRefreshPending_ = false;
}

void CrossDaysGameRuntime::RestoreSavedPlaybackSpeed() {
  // FUN_00413890 restores the engine's saved index without replacing it.
  playbackSpeedIndex_ = savedPlaybackSpeedIndex_;
  if (scenePlayer_)
    scenePlayer_->SetPlaybackRate(
        CrossDaysScenePlayer::kOriginalSpeedTable[playbackSpeedIndex_]);
}

void CrossDaysGameRuntime::ResetChoiceOverlayImmediate() {
  // Exact CrossDays.exe FUN_00417510 + FUN_00427bf0 (immediate clear on
  // Back / Load / Title / NewGame, restoring overridden speed if needed).
  if (choiceOverlay_.speedWasOverridden && !autoMode_ && scenePlayer_ &&
      scenePlayer_->IsSkipAllowedNow()) {
    RestoreSavedPlaybackSpeed();
  }
  choiceOverlay_ = {};
}

int CrossDaysGameRuntime::PickAutoModeChoiceIndex(int optionCount) {
  // Exact CrossDays.exe FUN_00419b20 (host+0xe4 != 0):
  //   srand(GetTickCount()); rand() % (optionCount + 1) - 1.
  // Retail MSVCR71.dll srand 0x7c366bdc / rand 0x7c366be9:
  // the first draw after seeding uses 32-bit wrapping multiply/add,
  // then extracts bits 16..30. Do not use the process-global RNG or an
  // unrelated deterministic sequence in tests.
  // Retail uses exactly rand() % (count + 1) - 1. With no pending
  // SetSELECT, count is zero and the only result is -1; clamping the count
  // to one would incorrectly make a non-choice scene randomly commit 0.
  const int span = std::max(0, optionCount) + 1;
  const std::uint32_t clockSeed =
#if defined(_WIN32)
      static_cast<std::uint32_t>(::GetTickCount());
#else
      static_cast<std::uint32_t>(SDL_GetTicks());
#endif
  const std::uint32_t seed = useDeterministicAutoChoiceSeed_
      ? autoChoiceSeed_ : clockSeed;
  const std::uint32_t next = seed * 214013u + 2531011u;
  const std::uint32_t r = (next >> 16u) & 0x7fffu;
  return static_cast<int>(r % static_cast<std::uint32_t>(span)) - 1;
}

void CrossDaysGameRuntime::SyncChoiceOverlayOnActivate() {
  if (!scenePlayer_)
    return;
  if (bridge_ && bridge_->IsReplayActive())
    return;
  const auto &ch = scenePlayer_->NarrativeState().activeChoice;
  if (!ch.active || ch.displayOptions.empty())
    return;
  if (choiceOverlay_.active && !choiceOverlay_.decided)
    return;

  // Exact CrossDays.exe FUN_00419b20 + FUN_00419a20 + FUN_004137b0:
  // Populate 1 or 2 choice slots; if !AutoMode, save speed and force x1!
  OriginalChoiceOverlayState next;
  next.active = true;
  next.decided = false;
  next.fading = false;
  next.hoveredIndex = -1;
  next.lastDecision = -2;
  next.scriptLogicalPath = scenePlayer_->NarrativeState().scriptLogicalPath;
  next.eventOrdinal = ch.eventOrdinal;
  next.sceneLoadGeneration = scenePlayer_->SceneLoadGeneration();
  if (!autoMode_) {
    // FUN_004137b0(0) is a no-op when already at x1: retain the
    // engine's previous saved index across prompts and natural Next.
    if (playbackSpeedIndex_ != 0) {
      savedPlaybackSpeedIndex_ = playbackSpeedIndex_;
      playbackSpeedIndex_ = 0;
      scenePlayer_->SetPlaybackRate(1.0);
      next.speedWasOverridden = true;
    }
  }
  for (std::size_t i = 0u; i < ch.displayOptions.size() && i < 2u; ++i) {
    CrossDaysOriginalChoiceSlot slot;
    slot.text = ch.displayOptions[i];
    slot.animState = 1;
    slot.animElapsedSec = 0.0;
    slot.hovered = false;
    next.slots.push_back(std::move(slot));
  }
  choiceOverlay_ = std::move(next);

  // Exact CrossDays.exe FUN_00428850 + Host Vtable Slot 60 (0x415f30):
  // On activation both modes capture the cursor hit index; AUTO suppresses
  // only the orange hover color in the render plan, not manual confirmation.
  if (lastMouseLogicalX_ >= 0.0f && lastMouseLogicalY_ >= 0.0f) {
    const int hitIdx =
        HitTestChoiceLogical(lastMouseLogicalX_, lastMouseLogicalY_);
    if (hitIdx >= 0 &&
        static_cast<std::size_t>(hitIdx) < choiceOverlay_.slots.size()) {
      choiceOverlay_.hoveredIndex = hitIdx;
      choiceOverlay_.slots[static_cast<std::size_t>(hitIdx)].hovered = true;
      hoveredCmapId_ = hitIdx + 1;
    }
  }
}

bool CrossDaysGameRuntime::FinalizeChoiceSelection(int choiceIndex) {
  // Exact CrossDays.exe FUN_00419b20 + FUN_00419ad0 + FUN_00427c00 + FUN_00428910:
  // Double-confirm guard (*(this+8) == 1) prevents any second confirmation!
  if (!scenePlayer_)
    return false;
  if (!choiceOverlay_.active) {
    SyncChoiceOverlayOnActivate();
  }
  if (!choiceOverlay_.active || choiceOverlay_.decided)
    return false;
  const int n = static_cast<int>(choiceOverlay_.slots.size());
  if (choiceIndex < -1 || choiceIndex >= n)
    return false;

  choiceOverlay_.decided = true;
  choiceOverlay_.active = false;
  choiceOverlay_.fading = true;
  choiceOverlay_.lastDecision = choiceIndex;
  choiceOverlay_.hoveredIndex = -1;

  // Record decision into scene player (FUN_0041e350) without aborting scene!
  (void)scenePlayer_->RecordChoiceDecision(choiceIndex);

  for (int i = 0; i < n; ++i) {
    auto &slot = choiceOverlay_.slots[static_cast<std::size_t>(i)];
    slot.animElapsedSec = 0.0;
    slot.hovered = false;
    if (choiceIndex >= 0 && i == choiceIndex) {
      slot.animState = 3; // 1.0s solid #FE4A1F hold + 1.0s #FE4A1F fade-out
    } else {
      slot.animState = 2; // 1.0s smooth #F0F0F0 fade-out
    }
  }

  // Exact SFX: choice >= 0 -> SeSelect (host+0x40(1)); -1 -> SeCancel (host+0x40(0))
  if (choiceIndex >= 0) {
    PlayUiSfxBestEffort(UiSfxKind::Select,
                        choiceIndex == 0 ? "choice.0" : "choice.1",
                        choiceIndex + 1);
  } else {
    PlayUiSfxBestEffort(UiSfxKind::Cancel, "choice.cancel", -1);
  }

  // FUN_00419ad0 checks AUTO at decision time and host+0x70, not
  // whether this particular prompt forced a lower speed.
  if (!autoMode_ && scenePlayer_->IsSkipAllowedNow())
    RestoreSavedPlaybackSpeed();
  choiceOverlay_.speedWasOverridden = false;
  return true;
}

int CrossDaysGameRuntime::HitTestChoiceLogical(float lx, float ly) const {
  // Exact CrossDays.exe FUN_004284c0:
  //   - When Full & Wide (1280x720 / 1024x576) and SELECT_1/2_*.CMAP is loaded,
  //     use exact CMAP ID - 1 (ID 1 -> 0, ID 2 -> 1).
  //   - Otherwise normalized full-screen (1-opt -> 0) or left/right half (2-opt).
  const int n = static_cast<int>(choiceOverlay_.slots.size());
  if (n <= 0)
    return -1;
  const auto layout = CrossDaysUiLayout::ForGrid(activeRes_);
  int gx = 0, gy = 0;
  if (!layout.Logical1280x720ToGridPixel(lx, ly, &gx, &gy))
    return -1;
  if (surfaceResolver_ && (activeRes_ == ResolutionGrid::Res1280x720 ||
                           activeRes_ == ResolutionGrid::Res1024x576)) {
    const CrossDaysCmap *cmap = surfaceResolver_->LoadSelectCmap(n, activeRes_);
    if (cmap != nullptr) {
      const int cx = (cmap->Width() == layout.width)
                         ? gx
                         : std::clamp(static_cast<int>(
                                          (static_cast<float>(gx) /
                                           static_cast<float>(layout.width)) *
                                          static_cast<float>(cmap->Width())),
                                      0, cmap->Width() - 1);
      const int cy = (cmap->Height() == layout.height)
                         ? gy
                         : std::clamp(static_cast<int>(
                                          (static_cast<float>(gy) /
                                           static_cast<float>(layout.height)) *
                                          static_cast<float>(cmap->Height())),
                                      0, cmap->Height() - 1);
      const int id = cmap->HitAt(cx, cy);
      if (id >= 1 && id <= n)
        return id - 1;
      return -1;
    }
  }
  if (n == 1)
    return 0;
  return (gx < layout.width / 2) ? 0 : 1;
}

void CrossDaysGameRuntime::OpenSaveSlotConfirmationOrWrite(int slotIndex) {
  if (!persistence_ || slotIndex < 0 ||
      slotIndex >= CrossDaysPersistence::kRetailMaxSaveSlots) {
    return;
  }
  const auto slots = persistence_->ListSaveSlots(
      CrossDaysPersistence::kRetailMaxSaveSlots);
  const bool occupied =
      static_cast<std::size_t>(slotIndex) < slots.size() &&
      slots[static_cast<std::size_t>(slotIndex)].occupied;
  if (occupied) {
    pendingConfirmSlot_ = slotIndex;
    PlayUiSfxBestEffort(UiSfxKind::Click, "save.slot.occupied", slotIndex);
    NavigateTo(InteractiveScreen::OverwriteConfirm, false);
    return;
  }
  const auto &cur = bridge_->ActiveScene();
  const std::string label =
      FormatCurrentTimestampLabel(cur.sceneKey, cur.episode);
  std::string err;
  if (persistence_->SaveSlotAtomic(slotIndex, session_, label, &err)) {
    (void)persistence_->FlushGlobalFlagIfDirty(&err);
    statusBanner_ = "Saved to slot " + std::to_string(slotIndex + 1);
    PlayUiSfxBestEffort(UiSfxKind::Click, "save.slot.write", slotIndex);
    NavigateTo(InteractiveScreen::Playing, false);
  } else {
    lastError_ = err;
  }
}

void CrossDaysGameRuntime::OpenLoadSlotConfirmationOrRead(int slotIndex) {
  if (!persistence_ || slotIndex < 0 ||
      slotIndex >= CrossDaysPersistence::kRetailMaxSaveSlots) {
    return;
  }
  const auto slots = persistence_->ListSaveSlots(
      CrossDaysPersistence::kRetailMaxSaveSlots);
  const bool occupied =
      static_cast<std::size_t>(slotIndex) < slots.size() &&
      slots[static_cast<std::size_t>(slotIndex)].occupied;
  if (!occupied) {
    // Exact SystemMenu.dll FUN_100084d0 + FUN_10007580: clicking an empty slot
    // in Load mode returns 0 and skips host+0x40 (100% SILENT).
    return;
  }
  PlayUiSfxBestEffort(UiSfxKind::Click, "load.slot.read", slotIndex);
  if (ShouldUseAuthenticGameplayFade()) {
    BeginGameplayFadeOut(PendingGameplayEntryKind::LoadSlot, slotIndex, {});
    return;
  }
  gameplayTransition_.kind = PendingGameplayEntryKind::LoadSlot;
  gameplayTransition_.slotOrIndex = slotIndex;
  (void)CommitPendingGameplayEntry();
}

void CrossDaysGameRuntime::HandleFinishedScene(bool preserveBgmOnSwap) {
  if (!scenePlayer_ || !scenePlayer_->IsFinished())
    return;
  backDoublePressArmed_ = false;

  if (bridge_->IsReplayActive()) {
    bool finished = false;
    std::string err;
    if (!bridge_->AdvanceReplayPlaylist(&finished, &err)) {
      lastError_ = err;
      bridge_->StopReplay();
      // Replay suppression is session-scoped, not scene-scoped. A failed
      // playlist handoff must release it just like ESC/RMB and natural end.
      scenePlayer_->SetChoicesSuppressed(false);
      if (persistence_)
        persistence_->SetReplayReadSuppression(false);
      if (manualNavPauseHoldActive_ && scenePlayer_) {
        scenePlayer_->ReleasePauseHold(
            CrossDaysScenePlayer::PauseReason::ModalOverlay);
        manualNavPauseHoldActive_ = false;
      }
      gameplayTransition_ = {};
      NavigateTo(InteractiveScreen::Replay, false);
      return;
    }
    if (finished) {
      scenePlayer_->Stop(false);
      // Stop() clears media/timeline state but intentionally does not own the
      // Replay session flag; release choice suppression at the terminal edge.
      scenePlayer_->SetChoicesSuppressed(false);
      if (persistence_)
        persistence_->SetReplayReadSuppression(false);
      if (manualNavPauseHoldActive_ && scenePlayer_) {
        scenePlayer_->ReleasePauseHold(
            CrossDaysScenePlayer::PauseReason::ModalOverlay);
        manualNavPauseHoldActive_ = false;
      }
      gameplayTransition_ = {};
      statusBanner_ = "Replay finished";
      NavigateTo(InteractiveScreen::Replay, false);
      return;
    }
    scenePlayer_->SetCurrentSceneAlreadyRead(true);
    if (engine_) {
      scenePlayer_->Advance(engine_->GetRenderer(), 0.0);
    }
    return;
  }

  // Mark completed scene as read in GlobalFlag & sync KTRF globals (in-memory
  // dirty flag — NO hot-path synchronous disk flush during mid-story [Next]!).
  const std::string finishedKey = bridge_->ActiveScene().sceneKey;
  if (!finishedKey.empty()) {
    persistence_->MarkScriptRead(finishedKey);
  }

  GameplayBridgeAdvanceReport rep{};
  std::string err;
  if (!bridge_->AdvanceFromFinishedScene(&rep, &err, preserveBgmOnSwap)) {
    lastError_ = err;
    statusBanner_ = "Route error: " + err;
    if (manualNavPauseHoldActive_ && scenePlayer_) {
      scenePlayer_->ReleasePauseHold(
          CrossDaysScenePlayer::PauseReason::ModalOverlay);
      manualNavPauseHoldActive_ = false;
    }
    gameplayTransition_ = {};
    NavigateTo(InteractiveScreen::Title, false);
    return;
  }

  (void)persistence_->SyncSessionToGlobalFlag(session_);
  for (std::int64_t endCode : rep.endings) {
    persistence_->RegisterEndingUnlocked(static_cast<int>(endCode));
  }
  // Exact CrossDays.exe RouteHost+0x2c (0x415eb0 -> FUN_0041bbe0 SLog::ClearHistory):
  // Episode/route boundary hook clears BackLog/SLog history ONLY (strictly
  // preserving session flags/feelings and all 23/23 clean New-Game endings!).
  for (const auto &hook : rep.hooks) {
    if (hook == "overflow.cross-days:clear-session" ||
        hook == "overflow.cross-days:clear-history") {
      uiModels_.ClearBackLog();
      break;
    }
  }

  if (rep.status == GameplayBridgeStatus::ReachedEnding ||
      rep.status == GameplayBridgeStatus::TerminalEnd) {
    // Guaranteed atomic flush on route ending / title return!
    std::string saveErr;
    (void)persistence_->FlushGlobalFlagIfDirty(&saveErr);
    RefreshTitleBackground();
    statusBanner_ = rep.endings.empty()
                        ? "Route completed"
                        : ("Ending " + std::to_string(rep.endings[0] + 1) +
                           " unlocked");
    if (gameplayTransition_.phase == GameplayTransitionPhase::BlackHoldInit) {
      // Already solid black from manual Skip/SuperSkip fade-out: enter Title
      // cleanly with its 1000ms entrance fade-in (no duplicate fade-out!).
      if (manualNavPauseHoldActive_ && scenePlayer_) {
        scenePlayer_->ReleasePauseHold(
            CrossDaysScenePlayer::PauseReason::ModalOverlay);
        manualNavPauseHoldActive_ = false;
      }
      gameplayTransition_ = {};
      CompleteScreenNavigationImmediate(InteractiveScreen::Title,
                                        InteractiveScreen::Playing);
    } else if (ShouldUseAuthenticGameplayFade()) {
      BeginGameplayFadeOut(PendingGameplayEntryKind::ReturnToTitle, -1, {},
                           1.0);
    } else {
      CompleteScreenNavigationImmediate(InteractiveScreen::Title,
                                        InteractiveScreen::Playing);
    }
    return;
  }

  if (rep.status == GameplayBridgeStatus::PlayingScene) {
    uiModels_.BeginBackLogScene(rep.scene.sceneKey);
    scenePlayer_->SetCurrentSceneAlreadyRead(
        persistence_->IsScriptRead(rep.scene.sceneKey));
    // Exact CrossDays.exe FUN_00417510:1364-1367: on [Next] scene swap, if the
    // incoming scene fails host+0x70() (unread with ENABLE SKIP = OFF), reset
    // playback speed back to x1!
    if (!scenePlayer_->IsSkipAllowedNow())
      SetExplicitPlaybackSpeed(0);
    // Authentic FUN_004132a0 episode Telop trigger ONLY (no per-scene banner!)
    TriggerTelopIfEligible(rep.scene.route, rep.scene.scene, rep.scene.episode);
    // A6-R6-P0.3: Execute tick-0 events & first visual decode immediately on
    // [Next] swap BEFORE the next Render() (matching CrossDays.exe FUN_00419590
    // + FUN_00419830(0) before Present()).
    if (engine_) {
      scenePlayer_->Advance(engine_->GetRenderer(), 0.0);
    }
  }
}

bool CrossDaysGameRuntime::ExecuteManualSkipImmediate(std::string *errorOut) {
  auto fail = [&](std::string msg) {
    lastError_ = msg;
    if (errorOut != nullptr)
      *errorOut = std::move(msg);
    return false;
  };
  if (!scenePlayer_ || !engine_)
    return fail("No active scene");
  if (bridge_ && bridge_->IsReplayActive())
    return false;
  if (!scenePlayer_->IsSkipCommandAllowedNow()) {
    return fail("Skip blocked during active choice");
  }
  if (scenePlayer_->HasPauseHold(CrossDaysScenePlayer::PauseReason::Manual)) {
    scenePlayer_->ReleasePauseHold(CrossDaysScenePlayer::PauseReason::Manual);
  }
  if (!scenePlayer_->RequestSkip(engine_->GetRenderer(),
                                 backDoublePressArmed_)) {
    return fail("Skip could not advance current scene");
  }
  if (scenePlayer_->IsFinished()) {
    // Exact FUN_00417a80:102-111: manual Skip across scene boundary clears
    // choice overlay & stops BGM cleanly while under solid black!
    ResetChoiceOverlayImmediate();
    HandleFinishedScene(false);
  }
  return true;
}

bool CrossDaysGameRuntime::ExecuteManualSuperSkipImmediate(
    std::string *errorOut) {
  auto fail = [&](std::string msg) {
    lastError_ = msg;
    if (errorOut != nullptr)
      *errorOut = std::move(msg);
    return false;
  };
  if (!scenePlayer_ || !engine_)
    return fail("No active scene");
  if (bridge_ && bridge_->IsReplayActive())
    return false;
  if (!scenePlayer_->IsSkipCommandAllowedNow()) {
    return fail("SuperSkip blocked during active choice");
  }
  if (scenePlayer_->HasPauseHold(CrossDaysScenePlayer::PauseReason::Manual)) {
    scenePlayer_->ReleasePauseHold(CrossDaysScenePlayer::PauseReason::Manual);
  }
  const auto hasFutureSuperSkipFrame = [&]() {
    const auto &narrative = scenePlayer_->NarrativeState();
    const auto sceneEndTick = static_cast<std::uint32_t>(std::floor(
        scenePlayer_->DurationSeconds() * 24.0 + 1e-9));
    return narrative.hasSkipFrame &&
           narrative.skipFrameTick != sceneEndTick &&
           narrative.currentTick <= narrative.skipFrameTick;
  };
  int safetySteps = 0;
  while (screen_ == InteractiveScreen::Playing && scenePlayer_ &&
         scenePlayer_->IsLoaded() && safetySteps < 256) {
    ++safetySteps;
    int automaticChoiceDecision =
        CrossDaysScenePlayer::kNoSuperSkipChoiceOverride;
    // Retail case 6 calls 0x419ea0 only on the endTick fallback. A future
    // SkipFRAME arm returns before AUTO/RNG and resumes on the next frame.
    if (autoMode_ && !hasFutureSuperSkipFrame()) {
      automaticChoiceDecision = PickAutoModeChoiceIndex(
          scenePlayer_->NextSuperSkipChoiceOptionCount());
    }
    const auto result = scenePlayer_->RequestSuperSkip(
        engine_->GetRenderer(), automaticChoiceDecision);
    if (result == CrossDaysScenePlayer::SuperSkipResult::FutureSkipFrame) {
      // Retail case6 future-SkipFRAME returns to FSM state4 without the
      // immediate 0x411f80 event flush. The next ordinary frame performs the
      // choice-controller poll followed by the due-event dispatcher.
      return true;
    }
    if (!scenePlayer_->IsFinished())
      break;
    ResetChoiceOverlayImmediate();
    HandleFinishedScene(false);
    if (screen_ != InteractiveScreen::Playing || !scenePlayer_ ||
        !scenePlayer_->IsLoaded()) {
      break;
    }
    if (!scenePlayer_->IsSkipAllowedNow() ||
        scenePlayer_->NarrativeState().activeChoice.active) {
      break;
    }
    // Case 6/7 SuperSkip chaining repeats the SuperSkip contract for each
    // newly loaded read scene. Downgrading here to normal case-3 Skip would
    // miss that scene's AUTO fallback decision and its immediate [Next] path.
  }
  return true;
}

bool CrossDaysGameRuntime::ExecuteManualBackRewindImmediate(
    std::string *errorOut) {
  auto fail = [&](std::string msg) {
    lastError_ = msg;
    if (errorOut != nullptr)
      *errorOut = std::move(msg);
    return false;
  };
  if (!bridge_ || !scenePlayer_ || !engine_)
    return fail("No active scene");
  if (bridge_->IsReplayActive())
    return false;
  // Exact CrossDays.exe FUN_00417a80 case 3 (mode==1) + SystemMenu.dll
  // 0x1000ca50: restart current scene from tick 0 (stopping BGM/SomCon/voices),
  // clear choice overlay, and arm the 72-tick (3.0s) double-press Back window!
  ResetChoiceOverlayImmediate();
  uiModels_.BeginBackLogScene(bridge_->ActiveScene().sceneKey, true);
  scenePlayer_->Seek(engine_->GetRenderer(), 0.0);
  telopActive_ = false;
  if (!bridge_->IsReplayActive()) {
    backDoublePressArmed_ = true;
  }
  return true;
}

bool CrossDaysGameRuntime::ExecuteManualBackPreviousImmediate(
    std::string *errorOut) {
  auto fail = [&](std::string msg) {
    lastError_ = msg;
    if (errorOut != nullptr)
      *errorOut = std::move(msg);
    return false;
  };
  if (!bridge_ || !scenePlayer_)
    return fail("No active scene");
  if (bridge_->IsReplayActive())
    return false;
  std::string err;
  GameplayBridgeAdvanceReport rep{};
  if (!bridge_->StepBack(&rep, &err))
    return fail(err);
  uiModels_.BeginBackLogScene(rep.scene.sceneKey, true);
  ResetChoiceOverlayImmediate();
  backDoublePressArmed_ = false;
  scenePlayer_->SetCurrentSceneAlreadyRead(
      persistence_->IsScriptRead(rep.scene.sceneKey));
  if (!scenePlayer_->IsSkipAllowedNow())
    SetExplicitPlaybackSpeed(0);
  telopActive_ = false;
  if (engine_) {
    scenePlayer_->Advance(engine_->GetRenderer(), 0.0);
  }
  return true;
}

bool CrossDaysGameRuntime::OnWindowCloseRequested() {
  // Exact CrossDays.exe 0x40f540 (WM_CLOSE) / 0x40f580 (Ctrl+Q) ->
  // FUN_004123f0(DAT_0048c984, 1) + SystemMenu.dll 0x1000c000 / 0x10004930 +
  // FUN_004100c0 / FUN_00414bf0:144-157:
  // NEVER terminate abruptly! Intercept close request & open authentic
  // ExitConfirm popup with exact state-dependent animation and guards.
  ++windowCloseInterceptCount_;
  if (quitRequested_ ||
      gameplayTransition_.kind == PendingGameplayEntryKind::ExitGame) {
    return true;
  }
  // Guard 1: If ExitConfirm is already open, consume close request cleanly
  // without duplicating popup or closing abruptly (exact 0x40f54e signed < 1).
  if (screen_ == InteractiveScreen::ExitConfirm) {
    return true;
  }
  // Guard 2: During active transition or menu animation, consume safely.
  if (IsInputLockedByTransition()) {
    return true;
  }
  // Guard 3: Exact 0x40f54e (*(app+0x1e8) == 0 < 1) during BootLogo/Opening:
  // consume WM_CLOSE without destroying window.
  if (screen_ == InteractiveScreen::BootLogo ||
      screen_ == InteractiveScreen::BootOpening) {
    return true;
  }
  if (screen_ == InteractiveScreen::Title) {
    NavigateTo(InteractiveScreen::ExitConfirm, true);
    return true;
  }
  if (screen_ == InteractiveScreen::Playing) {
    NavigateTo(InteractiveScreen::ExitConfirm, true);
    return true;
  }
  // Any active menu or sub-popup (Options, Replay, Save, Load, RouteMap,
  // BackLog, SomCon, TitleConfirm, OverwriteConfirm, LoadConfirm):
  // Exact MenuBase::vtable+0x2c(1) (0x10004930) -> close active menu (500ms
  // SYSBASE fade-out) and chain directly into ExitConfirm (500ms Title / 750ms
  // Gameplay unroll per FUN_004100c0 & FUN_00414bf0:144-149)!
  pendingConfirmSlot_ = -1;
  routeMapOpenedFromLoad_ = false;
  if (scenePlayer_)
    scenePlayer_->StopStandaloneVoice();
  if (ShouldUseAuthenticMenuAnimations()) {
    screen_ = returnScreen_;
    SyncEngineGameState();
    hoveredCmapId_ = -1;
    hoveredBackLogRow_ = -1;
    menuBarHoveredButton_ = -1;
    menuAnim_ = {};
    menuAnim_.phase = MenuAnimationPhase::ClosingFadeOut;
    menuAnim_.targetScreen = returnScreen_;
    menuAnim_.chainedNextScreen = InteractiveScreen::ExitConfirm;
    menuAnim_.hasChainedNext = true;
    menuAnim_.elapsedSec = 0.0;
    menuAnim_.durationSec = 0.50;
    menuAnim_.heightFraction = 1.0f;
    menuAnim_.alpha = 1.0f;
    return true;
  }
  CompleteScreenNavigationImmediate(InteractiveScreen::ExitConfirm, screen_);
  return true;
}

bool CrossDaysGameRuntime::TriggerCommand(const std::string &cmd,
                                          std::string *errorOut) {
  auto fail = [&](std::string msg) {
    lastError_ = msg;
    if (errorOut != nullptr)
      *errorOut = std::move(msg);
    return false;
  };
  // The retail modal bit is owned by the live SetSELECT controller
  // (host+0x19c), not by the visual choice overlay's fade/lifetime.
  const bool choiceActive =
      scenePlayer_ && scenePlayer_->NarrativeState().activeChoice.active;

  if (IsInputLockedByTransition()) {
    return fail("Transition or menu animation in progress");
  }
  if (cmd == "boot.skip") {
    NavigateTo(InteractiveScreen::Title, false);
    return true;
  }
  if (cmd == "title.new_game") {
    PlayUiSfxBestEffort(UiSfxKind::Click, "title.new_game", 1);
    if (ShouldUseAuthenticGameplayFade()) {
      BeginGameplayFadeOut(PendingGameplayEntryKind::NewGameFromTitle, -1, {});
      return true;
    }
    gameplayTransition_.kind = PendingGameplayEntryKind::NewGameFromTitle;
    return CommitPendingGameplayEntry(errorOut);
  }
  if (cmd == "title.load" || cmd == "bar.load") {
    if (cmd == "bar.load" &&
        ((bridge_ && bridge_->IsReplayActive()) || choiceActive)) {
      // CrossDays.exe 0x414f40 case 0x8004: Replay/modal gate is silent.
      return false;
    }
    PlayUiSfxBestEffort(UiSfxKind::Click, cmd.c_str(),
                        cmd == "bar.load" ? 11 : 2);
    NavigateTo(InteractiveScreen::Load, true);
    return true;
  }
  if (cmd == "bar.save") {
    if ((bridge_ && bridge_->IsReplayActive()) || choiceActive) {
      // CrossDays.exe 0x414f40 case 0x8003: Replay/modal gate is silent.
      return false;
    }
    PlayUiSfxBestEffort(UiSfxKind::Click, "bar.save", 10);
    NavigateTo(InteractiveScreen::Save, true);
    return true;
  }
  if (cmd == "title.replay") {
    // Authentic Cross Days behavior: REPLAY always opens from Title even with
    // 0 unlocked scenes (displaying retail teal "Cross Days" locked tiles;
    // clicking a locked tile inside Replay still plays Cancel SFX).
    PlayUiSfxBestEffort(UiSfxKind::Click);
    replayPage_ = 0;
    NavigateTo(InteractiveScreen::Replay, true);
    return true;
  }
  if (cmd == "title.routemap" || cmd == "title.route_map" ||
      cmd == "bar.routemap") {
    if (cmd == "bar.routemap" &&
        ((bridge_ && bridge_->IsReplayActive()) || choiceActive)) {
      // Ctrl+M is handled by the separate 0x41515c path, which rejects Replay;
      // the MenuBar action 0x8008 itself has only the modal +0x19c gate.
      return false;
    }
    PlayUiSfxBestEffort(UiSfxKind::Click);
    NavigateTo(InteractiveScreen::RouteMap, true);
    return true;
  }
  if (cmd == "title.options" || cmd == "bar.options") {
    if (cmd == "bar.options" && choiceActive)
      return false;
    PlayUiSfxBestEffort(UiSfxKind::Click);
    NavigateTo(InteractiveScreen::Options, true);
    return true;
  }
  if (cmd == "title.exit" || cmd == "bar.exit") {
    if (cmd == "bar.exit" &&
        ((bridge_ && bridge_->IsReplayActive()) || choiceActive))
      return false;
    PlayUiSfxBestEffort(UiSfxKind::Click);
    NavigateTo(InteractiveScreen::ExitConfirm, true);
    return true;
  }
  if (cmd == "bar.title") {
    if (choiceActive)
      return false;
    PlayUiSfxBestEffort(UiSfxKind::Click);
    NavigateTo(InteractiveScreen::TitleConfirm, true);
    return true;
  }
  if (cmd == "bar.backlog") {
    if ((bridge_ && bridge_->IsReplayActive()) || choiceActive) {
      // CrossDays.exe 0x414f40 case 0x8006: Replay/modal gate is silent.
      return false;
    }
    PlayUiSfxBestEffort(UiSfxKind::Click, "bar.backlog", 12);
    backLogScrollOffset_ = 0;
    NavigateTo(InteractiveScreen::BackLog, true);
    return true;
  }
  if (cmd == "bar.somcon" || cmd == "opt.somcon") {
    if (cmd == "bar.somcon" && choiceActive)
      return false; // Case 0x800d checks modal +0x19c only.
    PlayUiSfxBestEffort(UiSfxKind::Click);
    NavigateTo(InteractiveScreen::SomCon, true);
    return true;
  }
  if (cmd == "bar.auto") {
    // CrossDays.exe FUN_00414f40 case 0x8007 checks host+0xe8 before
    // dispatching MenuBar vtable+0x34 (the AUTO control), and also requires
    // host+0x19c==0 while [SetSELECT] owns the modal choice gate.
    if ((bridge_ && bridge_->IsReplayActive()) || choiceActive)
      return false;
    autoMode_ = !autoMode_;
    if (autoMode_) {
      autoBookAnimElapsedSec_ = 0.0;
      autoBookAnimFrame_ = 0;
    }
    // FUN_00411f20 updates the persisted AutoMode flag on every toggle.
    PersistConfigBestEffort();
    PlayUiSfxBestEffort(UiSfxKind::Click, "bar.auto", 1);
    return true;
  }
  if (cmd.rfind("bar.speed.", 0) == 0) {
    const int idx = std::clamp(std::atoi(cmd.c_str() + 10), 0, 4);
    if (!IsMenuBarButtonEnabled(4 + idx)) {
      // Exact SystemMenu.dll FUN_1000c9c0(4..8): disabled MenuBar speed
      // buttons are silent when host+0xc0 or host+0x70 vetoes them; SetSELECT
      // does not veto this mouse path.
      return false;
    }
    // MenuBar case 4 (x1) calls host+0x74(0) without arming +0x88; cases 5..8
    // call host+0x74(index) and set this+0x88=1 after the host gate succeeds.
    SetExplicitPlaybackSpeed(idx, idx != 0);
    PlayUiSfxBestEffort(UiSfxKind::Click, cmd.c_str(), 5 + playbackSpeedIndex_);
    return true;
  }
  if (cmd.rfind("bar.kbd_speed.", 0) == 0) {
    // Exact CrossDays.exe 0x412010 -> 0x8002 -> FUN_00414f40:672-677 ->
    // FUN_004136e0: keyboard Ctrl+1/2/4/6/8 checks only the modal choice gate
    // (+0x19c), not the EndRoll latch (+0x430) or host+0x70 read/Skip gate.
    // 0x4125c0 resets speed to x1 when an unread EndRoll is entered; that is a
    // separate action, and keyboard speed changes remain accepted afterwards.
    if (choiceActive) {
      return false;
    }
    SetExplicitPlaybackSpeed(std::atoi(cmd.c_str() + 14), true);
    return true;
  }
  if (cmd == "bar.pause") {
    // Exact CrossDays.exe FUN_00414f40 case 0x8001 checks only host+0x19c.
    // Unlike Back/Auto/ManualNav, Pause is NOT gated by Replay (+0xe8).
    // SetSELECT owns +0x19c until confirm/cancel; reject silently as retail does.
    if (choiceActive)
      return false;
    if (scenePlayer_) {
      if (scenePlayer_->HasPauseHold(CrossDaysScenePlayer::PauseReason::Manual)) {
        scenePlayer_->ReleasePauseHold(CrossDaysScenePlayer::PauseReason::Manual);
      } else {
        scenePlayer_->AcquirePauseHold(CrossDaysScenePlayer::PauseReason::Manual);
      }
    }
    PlayUiSfxBestEffort(UiSfxKind::Click);
    return true;
  }
  if (cmd == "bar.text_toggle") {
    if (choiceActive)
      return false; // Case 0x8005 checks modal +0x19c only.
    options_.textViewEnabled = !options_.textViewEnabled;
    ApplyOptionsToRuntime();
    PersistConfigBestEffort();
    PlayUiSfxBestEffort(UiSfxKind::Click);
    return true;
  }
  if (cmd == "bar.hide") {
    menuBarOpen_ = false;
    menuBarOpenedByHover_ = false;
    return true;
  }
  if (cmd == "bar.show") {
    menuBarOpen_ = true;
    menuBarOpenedByHover_ = false;
    if (config_.headlessSmoke)
      menuBarFadeAlpha_ = 1.0f;
    return true;
  }
  if (cmd == "bar.menubar_skip") {
    // SystemMenu.dll MenuBar item index 3 (0x1000cac0) selects its host
    // action from the persisted GetSuperSkipFlag/Config.DAT SuperSkip value.
    // Keep this mouse/MenuBar callback distinct from keyboard 0x800a (normal
    // Skip) and 0x800f (SuperSkip), which have their own dispatcher gates.
    return TriggerCommand(options_.superSkipEnabled ? "bar.superskip" : "bar.skip",
                          errorOut);
  }
  if (cmd == "bar.skip") {
    // Exact SystemMenu.dll FUN_1000c9c0(3) + CrossDays.exe FUN_00414140(2) ->
    // FUN_00417a80: menu item 3 bypasses the speed/read and EndRoll gates. The
    // active choice/modal path is still rejected by the command handler. In
    // interactive/authentic mode, runs
    // exact 1000ms fade-out -> 100ms black hold -> 1000ms live fade-in!
    // 0x800a -> ManualNav is gated by the original host Replay bit +0xe8.
    if (bridge_ && bridge_->IsReplayActive())
      return false;
    // CrossDays.exe 0x414f40 message 0x800a is rejected by the dispatcher
    // while host+0x19c (SetSELECT) is active. That gate is a silent no-op,
    // not a user-facing command failure.
    if (choiceActive)
      return false;
    if (!scenePlayer_ || !engine_)
      return fail("No active scene");
    if (!scenePlayer_->IsSkipCommandAllowedNow()) {
      return fail("Skip blocked during active choice");
    }
    PlayUiSfxBestEffort(UiSfxKind::Click, "bar.skip", 4);
    if (ShouldUseAuthenticGameplayFade()) {
      BeginManualSceneTransition(PendingGameplayEntryKind::ManualSkip);
      return true;
    }
    return ExecuteManualSkipImmediate(errorOut);
  }
  if (cmd == "bar.superskip") {
    // Exact CrossDays.exe 0x800f (Ctrl+F) -> FUN_00417a80 case 6..7:
    // In interactive/authentic mode, runs 1000ms fade-out -> stays SOLID BLACK
    // chaining read scenes -> 100ms black hold -> 1000ms live fade-in!
    // 0x800f is gated by the same original host Replay bit +0xe8.
    if (bridge_ && bridge_->IsReplayActive())
      return false;
    // Keyboard 0x800f is rejected by the same Replay/modal dispatcher gate;
    // preserve its silent behavior while a SetSELECT owns host+0x19c.
    if (choiceActive)
      return false;
    if (!scenePlayer_ || !engine_)
      return fail("No active scene");
    if (!scenePlayer_->IsSkipCommandAllowedNow()) {
      return fail("SuperSkip blocked during active choice");
    }
    PlayUiSfxBestEffort(UiSfxKind::Click, "bar.superskip", -1);
    if (ShouldUseAuthenticGameplayFade()) {
      BeginManualSceneTransition(PendingGameplayEntryKind::ManualSuperSkip);
      return true;
    }
    return ExecuteManualSuperSkipImmediate(errorOut);
  }
  if (cmd == "bar.back") {
    // Exact SystemMenu.dll 0x1000ca50 (MenuBar::vtable+0x30) + CrossDays.exe
    // FUN_00417a80: in interactive/authentic mode, runs 1000ms fade-out ->
    // 100ms solid black hold -> 1000ms live fade-in. Mid-scene 1st press
    // restarts current scene & arms 72-tick (3.0s) window; 2nd press within
    // 3.0s (or press at tick 0) steps back to previous Current Scene!
    // 0x8009 (Back) is gated by host+0xe8. Replay exits only through the
    // dedicated RMB/ESC path, never by stepping its playlist backwards.
    if ((bridge_ && bridge_->IsReplayActive()) || choiceActive)
      return false;
    if (!bridge_ || !scenePlayer_)
      return fail("No active scene");
    PlayUiSfxBestEffort(UiSfxKind::Click, "bar.back", 3);
    if (ShouldUseAuthenticGameplayFade()) {
      // Exact SystemMenu.dll 0x1000ca50 + 0x1000dc30:44-46: no 0.05s shortcut;
      // 1st Back (!backDoublePressArmed_) ALWAYS triggers mode=1 rewind & arms
      // +0x8c; 2nd Back while armed (sceneTick <= 72 = 3.0s) triggers mode=2!
      const bool shouldRewindCurrent =
          !bridge_->IsReplayActive() && !backDoublePressArmed_;
      BeginManualSceneTransition(
          shouldRewindCurrent ? PendingGameplayEntryKind::ManualBackRewind
                              : PendingGameplayEntryKind::ManualBackPrevious);
      return true;
    }
    return ExecuteManualBackPreviousImmediate(errorOut);
  }
  if (cmd == "choice.0" || cmd == "choice.1") {
    const int idx = (cmd == "choice.1") ? 1 : 0;
    if (!FinalizeChoiceSelection(idx))
      return fail("No active choice prompt");
    return true;
  }
  if (cmd == "choice.cancel") {
    if (!FinalizeChoiceSelection(-1))
      return fail("No active choice prompt");
    return true;
  }
  if (cmd == "nav.close" || cmd == "popup.no" || cmd == "nav.back" ||
      cmd == "opt.back" || cmd == "popup.cancel") {
    if (screen_ == InteractiveScreen::Playing && bridge_ &&
        bridge_->IsReplayActive() &&
        (cmd == "nav.close" || cmd == "nav.back" || cmd == "opt.back"))
      return false;
    // The Display popup is modal inside the SomCon compatibility slot. RMB,
    // Escape, and a close/back command dismiss that popup first; only a second
    // back action leaves Display Options. Confirmation dismissal reverts.
    if (screen_ == InteractiveScreen::SomCon &&
        displayPopupKind_ != DisplayOptionsPopupKind::None) {
      const bool popupButtonClick =
          (cmd == "nav.close" || cmd == "popup.no");
      PlayUiSfxBestEffort(
          popupButtonClick ? UiSfxKind::Click : UiSfxKind::Cancel,
          cmd.c_str(), hoveredCmapId_);
      CloseDisplayOptionsPopup();
      return true;
    }
    // Exact SystemMenu.dll Ghidra 12.2 contract:
    //  - LMB click on CLOSE / NO button -> host+0x40(2) = SeClick!
    //  - RMB / ESC cancel               -> host+0x40(0) = SeCancel!
    const bool isButtonClick = (cmd == "nav.close" || cmd == "popup.no");
    PlayUiSfxBestEffort(isButtonClick ? UiSfxKind::Click : UiSfxKind::Cancel,
                        cmd.c_str(), hoveredCmapId_);
    if (scenePlayer_)
      scenePlayer_->StopStandaloneVoice();
    if (screen_ == InteractiveScreen::SomCon && somConOpenedFromOptions_) {
      somConOpenedFromOptions_ = false;
      NavigateTo(InteractiveScreen::Options, false);
    } else if (screen_ == InteractiveScreen::RouteMap &&
               routeMapOpenedFromLoad_) {
      routeMapOpenedFromLoad_ = false;
      NavigateTo(InteractiveScreen::Load, false);
    } else if (screen_ == InteractiveScreen::OverwriteConfirm) {
      pendingConfirmSlot_ = -1;
      NavigateTo(InteractiveScreen::Save, false);
    } else if (screen_ == InteractiveScreen::LoadConfirm) {
      pendingConfirmSlot_ = -1;
      NavigateTo(InteractiveScreen::Load, false);
    } else {
      NavigateTo(returnScreen_, false);
    }
    return true;
  }
  if (cmd == "popup.confirm" || cmd == "popup.confirm_exit" ||
      cmd == "popup.confirm_title") {
    PlayUiSfxBestEffort(UiSfxKind::Click);
    if (screen_ == InteractiveScreen::ExitConfirm ||
        cmd == "popup.confirm_exit") {
      if (ShouldUseAuthenticGameplayFade()) {
        // Exact CrossDays.exe FUN_00414bf0:134-139 -> case 8 (1000ms from
        // Playing) vs FUN_00411740:94-95 (750ms = 0x2ee from Title/menus)!
        const double exitFadeSec =
            (returnScreen_ == InteractiveScreen::Playing) ? 1.00 : 0.75;
        BeginGameplayFadeOut(PendingGameplayEntryKind::ExitGame, -1, {},
                             exitFadeSec);
        return true;
      }
      if (persistence_) {
        PersistConfigBestEffort();
        std::string err;
        (void)persistence_->FlushGlobalFlagIfDirty(&err);
      }
      quitRequested_ = true;
      return true;
    }
    if (screen_ == InteractiveScreen::TitleConfirm ||
        cmd == "popup.confirm_title") {
      if (ShouldUseAuthenticGameplayFade()) {
        // Exact CrossDays.exe FUN_00414bf0 case 8 -> FUN_00414190(1, 1000)
        // 1000ms fade-to-black -> 1000ms Title fade-in!
        BeginGameplayFadeOut(PendingGameplayEntryKind::ReturnToTitle, -1, {},
                             1.0);
        return true;
      }
      bridge_->StopReplay();
      CompleteScreenNavigationImmediate(InteractiveScreen::Title,
                                        InteractiveScreen::Playing);
      return true;
    }
    if (screen_ == InteractiveScreen::OverwriteConfirm &&
        pendingConfirmSlot_ >= 0) {
      const int slot = pendingConfirmSlot_;
      pendingConfirmSlot_ = -1;
      const auto &cur = bridge_->ActiveScene();
      const std::string label =
          FormatCurrentTimestampLabel(cur.sceneKey, cur.episode);
      std::string err;
      if (!persistence_->SaveSlotAtomic(slot, session_, label, &err))
        return fail(err);
      (void)persistence_->FlushGlobalFlagIfDirty(&err);
      statusBanner_ = "Overwrote slot " + std::to_string(slot + 1);
      NavigateTo(InteractiveScreen::Playing, false);
      return true;
    }
    if (screen_ == InteractiveScreen::LoadConfirm && pendingConfirmSlot_ >= 0) {
      const int slot = pendingConfirmSlot_;
      pendingConfirmSlot_ = -1;
      OpenLoadSlotConfirmationOrRead(slot);
      return true;
    }
    return false;
  }

  // Save/Load pagination (10 pages x 10 slots = 100 slots)
  if (cmd.rfind("save.page.", 0) == 0) {
    saveLoadPage_ = std::clamp(std::atoi(cmd.c_str() + 10), 0,
                               CrossDaysPersistence::kSavePageCount - 1);
    PlayUiSfxBestEffort(UiSfxKind::Click);
    return true;
  }
  if (cmd.rfind("save.slot.", 0) == 0) {
    const int slot = std::atoi(cmd.c_str() + 10);
    OpenSaveSlotConfirmationOrWrite(slot);
    return true;
  }
  if (cmd.rfind("load.slot.", 0) == 0) {
    const int slot = std::atoi(cmd.c_str() + 10);
    OpenLoadSlotConfirmationOrRead(slot);
    return true;
  }

  // Options controls
  if (cmd == "opt.bgm_down") {
    options_.bgmVolume = std::max(0.0f, options_.bgmVolume - 0.1f);
    ApplyOptionsToRuntime();
    PersistConfigBestEffort();
    PlayUiSfxBestEffort(UiSfxKind::Click);
    return true;
  }
  if (cmd == "opt.bgm_up") {
    options_.bgmVolume = std::min(1.0f, options_.bgmVolume + 0.1f);
    ApplyOptionsToRuntime();
    PersistConfigBestEffort();
    PlayUiSfxBestEffort(UiSfxKind::Click);
    return true;
  }
  if (cmd == "opt.se_down") {
    options_.seVolume = std::max(0.0f, options_.seVolume - 0.1f);
    ApplyOptionsToRuntime();
    PersistConfigBestEffort();
    PlayUiSfxBestEffort(UiSfxKind::Click);
    return true;
  }
  if (cmd == "opt.se_up") {
    options_.seVolume = std::min(1.0f, options_.seVolume + 0.1f);
    ApplyOptionsToRuntime();
    PersistConfigBestEffort();
    PlayUiSfxBestEffort(UiSfxKind::Click);
    return true;
  }
  if (cmd == "opt.voice_down") {
    options_.voiceVolume = std::max(0.0f, options_.voiceVolume - 0.1f);
    ApplyOptionsToRuntime();
    PersistConfigBestEffort();
    PlayUiSfxBestEffort(UiSfxKind::Click);
    return true;
  }
  if (cmd == "opt.voice_up") {
    options_.voiceVolume = std::min(1.0f, options_.voiceVolume + 0.1f);
    ApplyOptionsToRuntime();
    PersistConfigBestEffort();
    PlayUiSfxBestEffort(UiSfxKind::Click);
    return true;
  }
  if (cmd == "opt.mute_toggle") {
    options_.masterMuted = !options_.masterMuted;
    ApplyOptionsToRuntime();
    PersistConfigBestEffort();
    return true;
  }
  if (cmd == "opt.men_voice_toggle") {
    options_.menVoiceEnabled = !options_.menVoiceEnabled;
    ApplyOptionsToRuntime();
    PersistConfigBestEffort();
    PlayUiSfxBestEffort(UiSfxKind::Click);
    return true;
  }
  if (cmd == "opt.subtitles_toggle") {
    options_.textViewEnabled = !options_.textViewEnabled;
    ApplyOptionsToRuntime();
    PersistConfigBestEffort();
    PlayUiSfxBestEffort(UiSfxKind::Click);
    return true;
  }
  if (cmd == "opt.skip_toggle" || cmd == "opt.skip_mode") {
    options_.skipReadOnly = !options_.skipReadOnly;
    ApplyOptionsToRuntime();
    if (options_.skipReadOnly && scenePlayer_ && scenePlayer_->IsLoaded() &&
        !scenePlayer_->IsSkipAllowedNow()) {
      SetExplicitPlaybackSpeed(0);
    }
    PersistConfigBestEffort();
    PlayUiSfxBestEffort(UiSfxKind::Click);
    return true;
  }
  if (cmd == "opt.res_cycle") {
    const int next = (static_cast<int>(activeRes_) + 1) % 4;
    activeRes_ = static_cast<ResolutionGrid>(next);
    LoadRetailCmaps();
    PersistConfigBestEffort();
    PlayUiSfxBestEffort(UiSfxKind::Click);
    return true;
  }
  if (cmd == "opt.lang_cycle") {
    const std::string cur = uiCatalog_.Locale();
    const std::string next =
        (cur == "en") ? "ja" : ((cur == "ja") ? "es" : ((cur == "es") ? "pt-BR" : "en"));
    uiCatalog_.SetLocale(next);
    localization_.SetUiLocale(next);
    if (auto *cdProvider =
            dynamic_cast<CrossDaysAssetProvider *>(assets_.get())) {
      cdProvider->SetEnglishPatchEnabled(next != "ja");
    }
    if (surfaceResolver_) {
      surfaceResolver_->ClearCmapCache();
      LoadRetailCmaps();
    }
    PlayUiSfxBestEffort(UiSfxKind::Click, "opt.lang_cycle", -1);
    return true;
  }
  if (cmd == "somcon.toggle") {
    options_.useSom = !options_.useSom;
    ApplyOptionsToRuntime();
    PersistConfigBestEffort();
    PlayUiSfxBestEffort(UiSfxKind::Click, "somcon.toggle", -1);
    return true;
  }
  if (cmd == "backlog.up") {
    const int maxOff =
        std::max(0, static_cast<int>(uiModels_.BackLog().size()) - 7);
    backLogScrollOffset_ = std::min(maxOff, backLogScrollOffset_ + 1);
    // Exact SystemMenu.dll FUN_10003730 @ 0x100038cc: button ID 2 -> SeClick!
    PlayUiSfxBestEffort(UiSfxKind::Click, "backlog.up", 2);
    return true;
  }
  if (cmd == "backlog.down") {
    backLogScrollOffset_ = std::max(0, backLogScrollOffset_ - 1);
    // Exact SystemMenu.dll FUN_10003730 @ 0x100038cc: button ID 3 -> SeClick!
    PlayUiSfxBestEffort(UiSfxKind::Click, "backlog.down", 3);
    return true;
  }
  if (cmd == "backlog.pgup") {
    // Exact SystemMenu.dll BackLogMenu::OnButtonAction (0x10003640):
    // btn0 (PageUp) steps by 3 lines (not 7), clamped to valid bounds.
    const int maxOff =
        std::max(0, static_cast<int>(uiModels_.BackLog().size()) - 7);
    backLogScrollOffset_ = std::min(maxOff, backLogScrollOffset_ + 3);
    PlayUiSfxBestEffort(UiSfxKind::Click, "backlog.pgup", 1);
    return true;
  }
  if (cmd == "backlog.pgdn") {
    // Exact SystemMenu.dll BackLogMenu::OnButtonAction (0x10003640):
    // btn3 (PageDown) steps by 3 lines (not 7), clamped >= 0.
    backLogScrollOffset_ = std::max(0, backLogScrollOffset_ - 3);
    PlayUiSfxBestEffort(UiSfxKind::Click, "backlog.pgdn", 4);
    return true;
  }
  if (cmd == "backlog.silent_up") {
    const int maxOff =
        std::max(0, static_cast<int>(uiModels_.BackLog().size()) - 7);
    backLogScrollOffset_ = std::min(maxOff, backLogScrollOffset_ + 1);
    return true;
  }
  if (cmd == "backlog.silent_down") {
    backLogScrollOffset_ = std::max(0, backLogScrollOffset_ - 1);
    return true;
  }
  if (cmd == "backlog.silent_pgup") {
    const int maxOff =
        std::max(0, static_cast<int>(uiModels_.BackLog().size()) - 7);
    backLogScrollOffset_ = std::min(maxOff, backLogScrollOffset_ + 3);
    return true;
  }
  if (cmd == "backlog.silent_pgdn") {
    backLogScrollOffset_ = std::max(0, backLogScrollOffset_ - 3);
    return true;
  }
  if (cmd == "replay.prev") {
    replayPage_ = std::max(0, replayPage_ - 1);
    PlayUiSfxBestEffort(UiSfxKind::Click, "replay.prev", 5);
    return true;
  }
  if (cmd == "replay.next") {
    replayPage_ = std::min(3, replayPage_ + 1);
    PlayUiSfxBestEffort(UiSfxKind::Click, "replay.next", 6);
    return true;
  }
  if (cmd.rfind("replay.page.", 0) == 0) {
    replayPage_ = std::clamp(std::atoi(cmd.c_str() + 12), 0, 3);
    PlayUiSfxBestEffort(UiSfxKind::Click, cmd.c_str(), replayPage_ + 1);
    return true;
  }
  if (cmd.rfind("replay.play.", 0) == 0 || cmd.rfind("replay.item.", 0) == 0) {
    const std::string repKey = cmd.substr(12u);
    if (!persistence_->IsReplayUnlocked(repKey)) {
      // Exact SystemMenu.dll FUN_10009b90: clicking a LOCKED Replay tile skips
      // host+0x40 completely (100% SILENT).
      return false;
    }
    const auto &playlists = CrossDaysUiModels::CanonicalReplayPlaylists();
    const auto it = playlists.find(repKey);
    if (it == playlists.end())
      return fail("Unknown Replay playlist: " + repKey);
    PlayUiSfxBestEffort(UiSfxKind::Click, cmd.c_str(), -1);
    if (ShouldUseAuthenticGameplayFade()) {
      BeginGameplayFadeOut(PendingGameplayEntryKind::ReplayItem, -1, repKey);
      return true;
    }
    gameplayTransition_.kind = PendingGameplayEntryKind::ReplayItem;
    gameplayTransition_.targetKey = repKey;
    return CommitPendingGameplayEntry(errorOut);
  }
  if (cmd.rfind("routemap.ep.", 0) == 0) {
    routeMapEpisodeTab_ = std::clamp(std::atoi(cmd.c_str() + 12), 1, 4);
    PlayUiSfxBestEffort(UiSfxKind::Click, cmd.c_str(), -1);
    return true;
  }
  if (cmd.rfind("routemap.sp.", 0) == 0) {
    const std::string spKey = cmd.substr(12u);
    if (!persistence_->IsCheckpointUnlocked(spKey)) {
      // Exact SystemMenu.dll FUN_10006220: clicking a LOCKED SP node skips
      // host+0x40 completely (100% SILENT).
      return false;
    }
    PlayUiSfxBestEffort(UiSfxKind::Click, cmd.c_str(), -1);
    if (ShouldUseAuthenticGameplayFade()) {
      BeginGameplayFadeOut(PendingGameplayEntryKind::RouteMapCheckpoint, -1,
                           spKey);
      return true;
    }
    gameplayTransition_.kind = PendingGameplayEntryKind::RouteMapCheckpoint;
    gameplayTransition_.targetKey = spKey;
    return CommitPendingGameplayEntry(errorOut);
  }
  return fail("Unknown Cross Days UI command: " + cmd);
}

bool CrossDaysGameRuntime::HandleCmapClick(int cmapId, float baseX,
                                           float baseY) {
  std::string err;
  switch (screen_) {
  case InteractiveScreen::BootLogo:
  case InteractiveScreen::BootOpening:
    return TriggerCommand("boot.skip", &err);
  case InteractiveScreen::Title:
    if (cmapId == 1) return TriggerCommand("title.new_game", &err);
    if (cmapId == 2) return TriggerCommand("title.load", &err);
    if (cmapId == 3) return TriggerCommand("title.replay", &err);
    if (cmapId == 4) return TriggerCommand("title.options", &err);
    if (cmapId == 5) return TriggerCommand("title.exit", &err);
    return false;
  case InteractiveScreen::ExitConfirm:
  case InteractiveScreen::TitleConfirm:
  case InteractiveScreen::OverwriteConfirm:
  case InteractiveScreen::LoadConfirm:
    if (cmapId == 1) return TriggerCommand("popup.confirm", &err);
    // Exact SystemMenu.dll FUN_100051a0 @ 0x10005253: LMB on NO plays SeClick!
    if (cmapId == 2) return TriggerCommand("popup.no", &err);
    return false;
  case InteractiveScreen::Save:
  case InteractiveScreen::Load: {
    const bool isSave = (screen_ == InteractiveScreen::Save);
    if (cmapId >= 1 && cmapId <= 10) {
      selectedSaveSlotInPage_ = cmapId - 1;
      const int globalSlot = saveLoadPage_ * 10 + (cmapId - 1);
      return TriggerCommand(
          (isSave ? "save.slot." : "load.slot.") + std::to_string(globalSlot),
          &err);
    }
    if (cmapId >= 11 && cmapId <= 20) {
      return TriggerCommand("save.page." + std::to_string(cmapId - 11), &err);
    }
    if (cmapId == 21) return TriggerCommand("nav.close", &err);
    if (cmapId == 22 && !isSave) return TriggerCommand("title.routemap", &err);
    return false;
  }
  case InteractiveScreen::Replay: {
    if (cmapId >= 1 && cmapId <= 4)
      return TriggerCommand("replay.page." + std::to_string(cmapId - 1), &err);
    if (cmapId == 5) return TriggerCommand("replay.prev", &err);
    if (cmapId == 6) return TriggerCommand("replay.next", &err);
    if (cmapId == 7) return TriggerCommand("nav.close", &err);
    if (cmapId >= 8 && cmapId <= 16) {
      const int idx = replayPage_ * 9 + (cmapId - 8);
      const auto &keys = CrossDaysUiModels::CanonicalReplayKeys();
      if (idx >= 0 && static_cast<std::size_t>(idx) < keys.size()) {
        return TriggerCommand("replay.play." + keys[static_cast<std::size_t>(idx)],
                              &err);
      }
    }
    return false;
  }
  case InteractiveScreen::RouteMap: {
    if (cmapId == 1) {
      routeMapEpisodeTab_ = std::max(1, routeMapEpisodeTab_ - 1);
      PlayUiSfxBestEffort(UiSfxKind::Click, "routemap.prev", 1);
      return true;
    }
    if (cmapId == 2) {
      routeMapEpisodeTab_ = std::min(4, routeMapEpisodeTab_ + 1);
      PlayUiSfxBestEffort(UiSfxKind::Click, "routemap.next", 2);
      return true;
    }
    if (cmapId == 3) return TriggerCommand("nav.close", &err);
    if (cmapId >= 4 && persistence_) {
      const auto allSp = CrossDaysUiModels::BuildRouteMapModel(*persistence_);
      std::vector<std::string> epKeys;
      for (const auto &it : allSp) {
        if (it.episode == routeMapEpisodeTab_)
          epKeys.push_back(it.spKey);
      }
      const std::size_t idx = static_cast<std::size_t>(cmapId - 4);
      if (idx < epKeys.size()) {
        return TriggerCommand("routemap.sp." + epKeys[idx], &err);
      }
    }
    return false;
  }
  case InteractiveScreen::BackLog: {
    if (cmapId == 1) return TriggerCommand("backlog.pgup", &err);
    if (cmapId == 2) return TriggerCommand("backlog.up", &err);
    if (cmapId == 3) return TriggerCommand("backlog.down", &err);
    if (cmapId == 4) return TriggerCommand("backlog.pgdn", &err);
    if (cmapId == 5) return TriggerCommand("nav.close", &err);
    // Clicking a dialogue row replays its captured voice!
    if (baseX >= 42.0f && baseX <= 758.0f && baseY >= 58.0f && baseY < 387.0f) {
      const int row = static_cast<int>((baseY - 58.0f) / 47.0f);
      const auto &entries = uiModels_.BackLog();
      const int total = static_cast<int>(entries.size());
      const int startIdx = std::max(0, total - 7 - backLogScrollOffset_);
      const int idx = startIdx + row;
      if (idx >= 0 && idx < total && scenePlayer_ && engine_) {
        const auto &e = entries[static_cast<std::size_t>(idx)];
        if (!e.voiceAssetId.empty()) {
          return scenePlayer_->PlayStandaloneVoice(e.voiceAssetId,
                                                   engine_->GetRenderer());
        }
      }
    }
    return false;
  }
  case InteractiveScreen::Options: {
    if (cmapId == 1) return TriggerCommand("opt.bgm_down", &err);
    if (cmapId == 2) return TriggerCommand("opt.bgm_up", &err);
    if (cmapId == 3) return TriggerCommand("opt.se_down", &err);
    if (cmapId == 4) return TriggerCommand("opt.se_up", &err);
    if (cmapId == 5) return TriggerCommand("opt.voice_down", &err);
    if (cmapId == 6) return TriggerCommand("opt.voice_up", &err);
    if (cmapId >= 21 && cmapId <= 30) {
      options_.bgmVolume = static_cast<float>(cmapId - 20) * 0.1f;
      ApplyOptionsToRuntime();
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click);
      return true;
    }
    if (cmapId >= 31 && cmapId <= 40) {
      options_.seVolume = static_cast<float>(cmapId - 30) * 0.1f;
      ApplyOptionsToRuntime();
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click);
      return true;
    }
    if (cmapId >= 41 && cmapId <= 50) {
      options_.voiceVolume = static_cast<float>(cmapId - 40) * 0.1f;
      ApplyOptionsToRuntime();
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click);
      return true;
    }
    // Exact OPTION.PNG / OPTION_WIDE.CMAP button mapping:
    //   ID 7/8:   Male Voice ON / OFF (y=307)
    //   ID 9/10:  Mute ON / OFF (y=380)
    //   ID 11/12: Aspect WIDE 16:9 / STANDARD 4:3
    //   ID 13/14: Screen WINDOW / FULL
    //   ID 15/16: Subtitles ON / OFF
    //   ID 17/18: Skip Unread ON (All) / OFF (Read-Only)
    //   ID 19:    SomCon Settings
    //   ID 20:    Close
    if (cmapId == 7) {
      options_.menVoiceEnabled = true;
      ApplyOptionsToRuntime();
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click);
      return true;
    }
    if (cmapId == 8) {
      options_.menVoiceEnabled = false;
      ApplyOptionsToRuntime();
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click);
      return true;
    }
    if (cmapId == 9) {
      options_.masterMuted = true;
      ApplyOptionsToRuntime();
      PersistConfigBestEffort();
      return true;
    }
    if (cmapId == 10) {
      options_.masterMuted = false;
      ApplyOptionsToRuntime();
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click);
      return true;
    }
    if (cmapId == 11) {
      activeRes_ = ResolutionGrid::Res1280x720;
      LoadRetailCmaps();
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click);
      return true;
    }
    if (cmapId == 12) {
      activeRes_ = ResolutionGrid::Res800x600;
      LoadRetailCmaps();
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click);
      return true;
    }
    if (cmapId == 13) {
      if (!ApplyNativeWindowMode(false)) return false;
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click, "opt.window", 13);
      return true;
    }
    if (cmapId == 14) {
      if (!ApplyNativeWindowMode(true)) return false;
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click, "opt.fullscreen", 14);
      return true;
    }
    if (cmapId == 15) {
      options_.textViewEnabled = true;
      ApplyOptionsToRuntime();
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click, "opt.text_on", 15);
      return true;
    }
    if (cmapId == 16) {
      options_.textViewEnabled = false;
      ApplyOptionsToRuntime();
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click, "opt.text_off", 16);
      return true;
    }
    if (cmapId == 17) {
      options_.skipReadOnly = false;
      ApplyOptionsToRuntime();
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click, "opt.skip_on", 17);
      return true;
    }
    if (cmapId == 18) {
      options_.skipReadOnly = true;
      ApplyOptionsToRuntime();
      if (scenePlayer_ && scenePlayer_->IsLoaded() &&
          !scenePlayer_->IsSkipAllowedNow()) {
        // Exact SystemMenu.dll FUN_10003e40: disabling Skip Unread while on an
        // unread scene resets playback speed back to x1!
        SetExplicitPlaybackSpeed(0);
      }
      PersistConfigBestEffort();
      PlayUiSfxBestEffort(UiSfxKind::Click, "opt.skip_off", 18);
      return true;
    }
    if (cmapId == 19) return TriggerCommand("opt.somcon", &err);
    if (cmapId == 20) return TriggerCommand("nav.close", &err);
    return false;
  }
  case InteractiveScreen::SomCon: {
    if (!engine_)
      return false;
    if (displayPopupKind_ != DisplayOptionsPopupKind::None) {
      if (cmapId >= 1 && cmapId <= 7) {
        const int itemIndex = displayPopupScrollOffset_ + cmapId - 1;
        if (SelectDisplayOptionsPopupItem(itemIndex))
          PlayUiSfxBestEffort(UiSfxKind::Click, "display.popup.item", cmapId);
        return true;
      }
      if (cmapId == 8) {
        if (ScrollDisplayOptionsPopup(-7))
          PlayUiSfxBestEffort(UiSfxKind::Click, "display.popup.previous", 8);
        return true;
      }
      if (cmapId == 9) {
        if (ScrollDisplayOptionsPopup(7))
          PlayUiSfxBestEffort(UiSfxKind::Click, "display.popup.next", 9);
        return true;
      }
      // The popup uses its own CMAP: header CLOSE dismisses the popup first,
      // and a click outside its controls also dismisses it without leaving the
      // Display Options page.
      if (cmapId == 10) {
        PlayUiSfxBestEffort(UiSfxKind::Click, "display.popup.close", cmapId);
        CloseDisplayOptionsPopup();
        return true;
      }
      if (cmapId == 0) {
        PlayUiSfxBestEffort(UiSfxKind::Cancel, "display.popup.outside", cmapId);
        CloseDisplayOptionsPopup();
        return true;
      }
      CloseDisplayOptionsPopup();
      return true;
    }

    if (cmapId == 1) {
      if (OpenDisplayOptionsPopup(DisplayOptionsPopupKind::Resolution))
        PlayUiSfxBestEffort(UiSfxKind::Click, "display.resolution", 1);
      return true;
    }
    if (cmapId == 2 || cmapId == 3) {
      auto settings = displaySettingsDraft_;
      settings.resizable = (cmapId == 2);
      displaySettingsDraft_ = settings;
      UpdateDisplayOptionsDraftDirty();
      SetDisplayOptionsStatus(
          displayOptionsDirty_ ? uiCatalog_.Text("ui.display.status.pending")
                               : uiCatalog_.Text("ui.display.status.no_changes"));
      PlayUiSfxBestEffort(UiSfxKind::Click, "display.resizable", cmapId);
      return true;
    }
    if (cmapId == 4 || cmapId == 5) {
      auto settings = displaySettingsDraft_;
      settings.vsync = (cmapId == 4);
      displaySettingsDraft_ = settings;
      UpdateDisplayOptionsDraftDirty();
      SetDisplayOptionsStatus(
          displayOptionsDirty_ ? uiCatalog_.Text("ui.display.status.pending")
                               : uiCatalog_.Text("ui.display.status.no_changes"));
      PlayUiSfxBestEffort(UiSfxKind::Click, "display.vsync", cmapId);
      return true;
    }
    if (cmapId == 6) {
      if (OpenDisplayOptionsPopup(DisplayOptionsPopupKind::Upscaler))
        PlayUiSfxBestEffort(UiSfxKind::Click, "display.upscaler", 6);
      return true;
    }
    if (cmapId == 7) {
      if (OpenDisplayOptionsPopup(DisplayOptionsPopupKind::ShaderPreset))
        PlayUiSfxBestEffort(UiSfxKind::Click, "display.shader_preset", 7);
      return true;
    }
    if (cmapId >= 8 && cmapId <= 14) {
#if defined(KOTONOHA_ENABLE_UPSCALER) && KOTONOHA_ENABLE_UPSCALER
      static constexpr std::array<float, 7> kFactors = {
          1.0f, 1.5f, 2.0f, 2.5f, 3.0f, 3.5f, 4.0f};
      auto settings = displaySettingsDraft_;
      settings.upscaling.factor = kFactors[static_cast<std::size_t>(cmapId - 8)];
      displaySettingsDraft_ = settings;
      UpdateDisplayOptionsDraftDirty();
      SetDisplayOptionsStatus(
          displayOptionsDirty_ ? uiCatalog_.Text("ui.display.status.pending")
                               : uiCatalog_.Text("ui.display.status.no_changes"));
      PlayUiSfxBestEffort(UiSfxKind::Click, "display.upscale_factor", cmapId);
#else
      SetDisplayOptionsStatus(
          uiCatalog_.Text("ui.display.status.upscaler_unavailable"));
#endif
      return true;
    }
    if (cmapId == 15) {
      auto settings = displaySettingsDraft_;
      settings.resizable = true;
      settings.vsync = true;
      settings.upscaling.backend =
          engine_->GetUpscaler().supports(Kotonoha::UpscaleBackend::Auto)
              ? Kotonoha::UpscaleBackend::Auto
              : Kotonoha::UpscaleBackend::None;
      settings.upscaling.preset = Kotonoha::UpscalePreset::Anime4K;
      settings.upscaling.factor = 1.0f;
      settings.upscaling.shaderFiles.clear();
      const SDL_DisplayID displayId = DisplayIdForIndex(settings.display);
      if (const SDL_DisplayMode *desktop =
              SDL_GetDesktopDisplayMode(displayId)) {
        settings.width = desktop->w;
        settings.height = desktop->h;
        settings.fullscreenWidth = desktop->w;
        settings.fullscreenHeight = desktop->h;
        settings.refreshRate = desktop->refresh_rate;
      }
      displaySettingsDraft_ = settings;
      UpdateDisplayOptionsDraftDirty();
      SetDisplayOptionsStatus(
          uiCatalog_.Text("ui.display.status.defaults_pending"));
      PlayUiSfxBestEffort(UiSfxKind::Click, "display.default", 15);
      return true;
    }
    if (cmapId == 16) {
      if (CommitDisplayOptionsDraft())
        PlayUiSfxBestEffort(UiSfxKind::Click, "display.apply", 16);
      return true;
    }
    if (cmapId == 17) {
      return TriggerCommand("nav.close", &err);
    }
    return false;
  }
  case InteractiveScreen::Playing: {
    // 1. Authentic TOP MenuBar (y=0..75) runs BEFORE choice input in FUN_00414b20
    //    so clicking Pause/Save/Load/Back/Auto never accidentally picks a choice!
    const bool inMenuBarStrip =
        (menuBarOpen_ || menuBarFadeAlpha_ > 0.01f) && baseX >= 0.0f &&
        baseX < 800.0f && baseY >= 0.0f && baseY < 75.0f;
    if (inMenuBarStrip && cmapId >= 1 && cmapId <= 14) {
      if (cmapId == 1) return TriggerCommand("bar.auto", &err);
      if (cmapId == 2) return TriggerCommand("bar.pause", &err);
      if (cmapId == 3) return TriggerCommand("bar.back", &err);
      if (cmapId == 4) return TriggerCommand("bar.menubar_skip", &err);
      if (cmapId == 5) return TriggerCommand("bar.speed.0", &err);
      if (cmapId == 6) return TriggerCommand("bar.speed.1", &err);
      if (cmapId == 7) return TriggerCommand("bar.speed.2", &err);
      if (cmapId == 8) return TriggerCommand("bar.speed.3", &err);
      if (cmapId == 9) return TriggerCommand("bar.speed.4", &err);
      if (cmapId == 10) return TriggerCommand("bar.save", &err);
      if (cmapId == 11) return TriggerCommand("bar.load", &err);
      if (cmapId == 12) return TriggerCommand("bar.backlog", &err);
      if (cmapId == 13) return TriggerCommand("bar.options", &err);
      if (cmapId == 14) return TriggerCommand("bar.title", &err);
    }
    // 2. Active SetSELECT choice (exact FUN_00428980: confirms ONLY if hit == hovered!)
    if (choiceOverlay_.active && !choiceOverlay_.decided) {
      const int n = static_cast<int>(choiceOverlay_.slots.size());
      const int hitIdx = (cmapId >= 1 && cmapId <= n) ? (cmapId - 1) : -1;
      if (hitIdx >= 0 && hitIdx == choiceOverlay_.hoveredIndex) {
        return FinalizeChoiceSelection(hitIdx);
      }
    }
    return false;
  }
  }
  return false;
}

void CrossDaysGameRuntime::HoverLogical(float lx, float ly) {
  lastMouseLogicalX_ = lx;
  lastMouseLogicalY_ = ly;
  if (!surfaceResolver_ || IsInputLockedByTransition())
    return;
  const auto layout = CrossDaysUiLayout::ForGrid(activeRes_);
  int gx = 0, gy = 0;
  if (!layout.Logical1280x720ToGridPixel(lx, ly, &gx, &gy)) {
    hoveredCmapId_ = -1;
    hoveredBackLogRow_ = -1;
    menuBarHoveredButton_ = -1;
    if (menuBarOpen_ && menuBarOpenedByHover_) {
      menuBarOpen_ = false;
      menuBarOpenedByHover_ = false;
    }
    return;
  }
  const float baseX = static_cast<float>(gx) / layout.scale;
  const float baseY = static_cast<float>(gy) / layout.scale - layout.yOffset;

  int newHover = -1;
  int curMenuBarBtn = -1;
  const CrossDaysCmap *cmap = nullptr;

  if (screen_ == InteractiveScreen::Playing) {
    // Authentic Cross Days behavior: MenuBar docks at TOP (y=0..75 in base
    // 800x450 canvas), revealing on top-edge hover (300ms fade-in) and
    // auto-hiding (1000ms fade-out) when leaving!
    // FUN_1000dc30 treats any point inside the retail CMAP (including
    // transparent ID 0) as inside; an out-of-bounds hit closes the bar.
    // In Standard 4:3 the upper letterbox has negative baseY.
    const bool inMenuBarStrip = baseX >= 0.0f && baseX < 800.0f &&
                                baseY >= 0.0f && baseY < 75.0f;
    if (inMenuBarStrip) {
      if (!menuBarOpen_) {
        menuBarOpen_ = true;
        menuBarOpenedByHover_ = true;
        if (config_.headlessSmoke)
          menuBarFadeAlpha_ = 1.0f;
      }
    } else if (menuBarOpen_ && menuBarOpenedByHover_) {
      menuBarOpen_ = false;
      menuBarOpenedByHover_ = false;
    }

    if (inMenuBarStrip) {
      cmap = surfaceResolver_->LoadMenuBarCmap(activeRes_);
      if (cmap != nullptr) {
        const float barLocalX = baseX / 800.0f;
        const float barLocalY = baseY / 75.0f;
        const int cx = (cmap->Width() == layout.width)
                           ? std::clamp(gx, 0, cmap->Width() - 1)
                           : std::clamp(
                                 static_cast<int>(barLocalX *
                                                  static_cast<float>(cmap->Width())),
                                 0, cmap->Width() - 1);
        // The original grid-specific CMAP has exactly the bar's pixel
        // dimensions. Avoid a float divide/multiply round trip at row edges.
        const int barHeight = static_cast<int>(75.0f * layout.scale);
        const int cy = cmap->Height() == barHeight
                           ? gy - static_cast<int>(layout.yOffset * layout.scale)
                           : std::clamp(
                                 static_cast<int>(barLocalY * cmap->Height()),
                                 0, cmap->Height() - 1);
        const int id = cmap->HitAt(cx, cy);
        if (id > 0) {
          newHover = id;
          if (id >= 1 && id <= 14)
            curMenuBarBtn = id - 1;
        }
      }
    } else if (choiceOverlay_.active && !choiceOverlay_.decided) {
      const int hitIdx = HitTestChoiceLogical(lx, ly);
      choiceOverlay_.hoveredIndex = hitIdx;
      for (std::size_t i = 0u; i < choiceOverlay_.slots.size(); ++i) {
        choiceOverlay_.slots[i].hovered = (static_cast<int>(i) == hitIdx);
      }
      if (hitIdx >= 0)
        newHover = hitIdx + 1;
    }

    // A6-R6-P0.1 (AUTHORIZED): Exact SystemMenu.dll FUN_1000dc30 + FUN_1000c9c0
    // + CrossDays.exe FUN_00412c60 (host+0x44): EXCLUSIVELY on MenuBar hover
    // transition (+0x84 != +0x80) onto an enabled button (0..13), play the next
    // note in BGM/CD_BGM/cdbgm03_01..41.ogg via the 8-slot SeVolume pool!
    // Leaving to transparent area sets menuBarHoveredButton_ = -1 so re-entering
    // the SAME button triggers the next note.
    if (curMenuBarBtn != menuBarHoveredButton_) {
      if (curMenuBarBtn >= 0 && IsMenuBarButtonEnabled(curMenuBarBtn)) {
        TriggerMenuBarHoverNote(curMenuBarBtn, curMenuBarBtn + 1);
      }
      menuBarHoveredButton_ = curMenuBarBtn;
    }
  } else {
    menuBarHoveredButton_ = -1;
    const auto plan = BuildCurrentScreenPlan();
    if (!plan.cmapAssetId.empty()) {
      cmap = surfaceResolver_->LoadCmapForGrid(plan.cmapAssetId, activeRes_);
      if (cmap != nullptr) {
        const int cx = (cmap->Width() == layout.width)
                           ? gx
                           : std::clamp(static_cast<int>(
                                            (static_cast<float>(gx) /
                                             static_cast<float>(layout.width)) *
                                            static_cast<float>(cmap->Width())),
                                        0, cmap->Width() - 1);
        const int cy = (cmap->Height() == layout.height)
                           ? gy
                           : std::clamp(static_cast<int>(
                                            (static_cast<float>(gy) /
                                             static_cast<float>(layout.height)) *
                                            static_cast<float>(cmap->Height())),
                                        0, cmap->Height() - 1);
        const int id = cmap->HitAt(cx, cy);
        if (id > 0)
          newHover = id;
      }
    }
    if (screen_ == InteractiveScreen::BackLog && baseX >= 42.0f &&
        baseX <= 758.0f && baseY >= 58.0f && baseY < 387.0f) {
      hoveredBackLogRow_ = static_cast<int>((baseY - 58.0f) / 47.0f);
    } else {
      hoveredBackLogRow_ = -1;
    }
  }

  // Full-screen menus (Title, Save, Load, Replay, Options, SomCon, RouteMap,
  // BackLog, Popups) and SetSELECT choices remain 100% SILENT on hover.
  if (newHover != hoveredCmapId_) {
    hoveredCmapId_ = newHover;
  }
  if (screen_ == InteractiveScreen::SomCon &&
      displayPopupKind_ == DisplayOptionsPopupKind::None && newHover > 0) {
    displayFocusedCmapId_ = newHover;
  }
  if (screen_ == InteractiveScreen::SomCon &&
      displayPopupKind_ != DisplayOptionsPopupKind::None && newHover >= 1 &&
      newHover <= 7) {
    displayPopupHoverIndex_ = displayPopupScrollOffset_ + newHover - 1;
  }
}

bool CrossDaysGameRuntime::ClickLogical(float lx, float ly) {
  if (IsInputLockedByTransition())
    return false;
  if (screen_ == InteractiveScreen::BootLogo ||
      screen_ == InteractiveScreen::BootOpening) {
    return TriggerCommand("boot.skip");
  }
  HoverLogical(lx, ly);
  const auto layout = CrossDaysUiLayout::ForGrid(activeRes_);
  int gx = 0, gy = 0;
  float baseX = 0.0f, baseY = 0.0f;
  if (layout.Logical1280x720ToGridPixel(lx, ly, &gx, &gy)) {
    baseX = static_cast<float>(gx) / layout.scale;
    baseY = static_cast<float>(gy) / layout.scale - layout.yOffset;
  }
  return HandleCmapClick(hoveredCmapId_, baseX, baseY);
}

void CrossDaysGameRuntime::StepSimulation(double dtSeconds) {
  if (!engine_)
    return;
  if (std::isfinite(dtSeconds) && dtSeconds > 0.0) {
    runtimeTimelineSec_ += dtSeconds;
  }
  if (displayConfirmationPending_ &&
      runtimeTimelineSec_ >= displayConfirmationDeadlineSec_) {
    RevertDisplayOptionsChanges();
  }
  if (surfaceResolver_)
    surfaceResolver_->UpdateUiSfx(engine_->GetRenderer());
  // CrossDays.exe 0x414b20 invokes MenuBar vtable +0x20 before the rest of
  // the gameplay/update state machine, including while paused or overlays
  // are animating. Service the retail +0x88 latch here, not after early-return
  // transition branches below.
  UpdateMenuBarSpeedSprite();

  if (menuBgmPlayer_ && menuBgmPlayer_->isOpen()) {
    menuBgmPlayer_->update(engine_->GetRenderer());
    if (menuBgmPlayer_->finished() && !activeMenuBgmLoopAsset_.empty() &&
        assets_) {
      try {
        menuBgmPlayer_->stop();
        menuBgmPlayer_->open(*assets_, activeMenuBgmLoopAsset_, true, "bgm");
        menuBgmPlayer_->setBufferSeconds(2.0);
        menuBgmPlayer_->setPaused(false);
        menuBgmPlayer_->update(engine_->GetRenderer());
      } catch (const std::exception &) {
        ResetCursorIdleAndShow();
  StopMenuBgm();
      }
    }
  }

  // A6-R6/A6-R7-P0.2: Complete 3-stage CrossDays.exe transition:
  //   1) FadeOutToBlack (1000ms, or 750ms ExitConfirm): alpha 0 -> 1, Menu BGM
  //      still plays, inputs locked.
  //   2) BlackHoldInit (solid black alpha = 1.0): stop Menu BGM, load initial
  //      scene & tick-0 decode; START waits for the first nonzero story tick.
  //   3) FadeInFromBlack (1000ms inside live Playing): FUN_00414b20:342-355
  //      linear fade 1 -> 0 while gameplay executes live underneath!
  if (gameplayTransition_.phase == GameplayTransitionPhase::FadeOutToBlack) {
    if (std::isfinite(dtSeconds) && dtSeconds > 0.0) {
      gameplayTransition_.elapsedSec += dtSeconds;
    }
    const double dur = std::max(1e-6, gameplayTransition_.durationSec);
    gameplayTransition_.blackAlpha =
        TransitionBlackAlpha(gameplayTransition_.elapsedSec, dur, false);
    if (gameplayTransition_.elapsedSec + 1e-9 >= dur) {
      gameplayTransition_.blackAlpha = 1.0f;
      gameplayTransition_.phase = GameplayTransitionPhase::BlackHoldInit;
      gameplayTransition_.holdElapsedSec = 0.0;
      gameplayTransition_.committed = false;
      (void)CommitPendingGameplayEntry();
    }
    return;
  }
  if (gameplayTransition_.phase == GameplayTransitionPhase::BlackHoldInit) {
    if (std::isfinite(dtSeconds) && dtSeconds > 0.0) {
      gameplayTransition_.holdElapsedSec += dtSeconds;
    }
    gameplayTransition_.blackAlpha = 1.0f;
    if (!gameplayTransition_.committed) {
      (void)CommitPendingGameplayEntry();
    }
    if (gameplayTransition_.phase != GameplayTransitionPhase::BlackHoldInit)
      return;
    const bool startEntry = gameplayTransition_.kind ==
                            PendingGameplayEntryKind::NewGameFromTitle;
    bool holdComplete = gameplayTransition_.holdElapsedSec + 1e-9 >=
                        gameplayTransition_.holdDurationSec;
    if (startEntry) {
      // 0x4163c6..e0 polls the story clock until its tick is nonzero,
      // then 0x4163e4/3fa anchors the fade clock. No decoder-ready gate.
      if (scenePlayer_ && scenePlayer_->IsLoaded() && dtSeconds > 0.0 &&
          std::isfinite(dtSeconds) &&
          scenePlayer_->NarrativeState().currentTick == 0) {
        // Observe the first tick rather than fast-forwarding a long update
        // under black. As with the other phase boundaries, the fade begins
        // at zero elapsed time on the update that opens the gate.
        const double untilFirstTick = std::max(
            0.0, CrossDaysOrsParser::TickToSeconds(1) -
                     scenePlayer_->PositionSeconds());
        scenePlayer_->Advance(engine_->GetRenderer(),
                              std::min(dtSeconds, untilFirstTick));
      }
      holdComplete = scenePlayer_ && scenePlayer_->IsLoaded() &&
                     scenePlayer_->NarrativeState().currentTick > 0;
    }
    if (holdComplete) {
      // Transition cleanly into live Gameplay 1000ms fade-in from black
      // (CrossDays.exe 0x4163f0 / FUN_00417a80 case 5 -> FUN_00414b20:342-355)!
      if (manualNavPauseHoldActive_ && scenePlayer_) {
        scenePlayer_->ReleasePauseHold(
            CrossDaysScenePlayer::PauseReason::ModalOverlay);
        manualNavPauseHoldActive_ = false;
      }
      gameplayTransition_.phase = GameplayTransitionPhase::FadeInFromBlack;
      gameplayTransition_.elapsedSec = 0.0;
      gameplayTransition_.durationSec = 1.0;
      gameplayTransition_.blackAlpha = 1.0f;
    }
    return;
  }
  if (gameplayTransition_.phase == GameplayTransitionPhase::FadeInFromBlack) {
    if (std::isfinite(dtSeconds) && dtSeconds > 0.0) {
      gameplayTransition_.elapsedSec += dtSeconds;
    }
    const double dur = std::max(1e-6, gameplayTransition_.durationSec);
    gameplayTransition_.blackAlpha =
        TransitionBlackAlpha(gameplayTransition_.elapsedSec, dur, true);
    if (gameplayTransition_.elapsedSec + 1e-9 >= dur) {
      gameplayTransition_ = {};
    }
    // IMPORTANT: Do NOT return early! Gameplay runs live underneath the
    // 1000ms black fade-in (exact CrossDays.exe FUN_00414b20:342-355).
  }

  // Exact CrossDays.exe FUN_0040fe80 case 0: 1000ms Title entrance fade-in.
  if (titleEntranceBlackFadeActive_) {
    if (std::isfinite(dtSeconds) && dtSeconds > 0.0) {
      titleEntranceBlackFadeElapsed_ += dtSeconds;
    }
    titleEntranceBlackAlpha_ =
        TransitionBlackAlpha(titleEntranceBlackFadeElapsed_, 1.0, true);
    if (titleEntranceBlackFadeElapsed_ + 1e-9 >= 1.0) {
      titleEntranceBlackFadeActive_ = false;
      titleEntranceBlackAlpha_ = 0.0f;
    }
  }

  // A6-R7-P0.3: Original CrossDays.exe BaseSheet (SYSBASE.PNG) animations
  // (FUN_004100c0 / FUN_00414bf0 / FUN_004188c0 / FUN_00418960).
  // ZERO generic 200ms screenFadeAlpha_!
  if (menuAnim_.phase == MenuAnimationPhase::OpeningUnroll) {
    if (std::isfinite(dtSeconds) && dtSeconds > 0.0) {
      menuAnim_.elapsedSec += dtSeconds;
    }
    const double dur = std::max(1e-6, menuAnim_.durationSec);
    const float p =
        static_cast<float>(std::clamp(menuAnim_.elapsedSec / dur, 0.0, 1.0));
    menuAnim_.heightFraction = p;
    menuAnim_.alpha = p;
    if (menuAnim_.elapsedSec + 1e-9 >= dur) {
      const InteractiveScreen target = menuAnim_.targetScreen;
      const InteractiveScreen prev = screen_;
      menuAnim_ = {};
      CompleteScreenNavigationImmediate(target, prev);
    }
    return;
  }
  if (menuAnim_.phase == MenuAnimationPhase::ClosingFadeOut) {
    if (std::isfinite(dtSeconds) && dtSeconds > 0.0) {
      menuAnim_.elapsedSec += dtSeconds;
    }
    const double dur = std::max(1e-6, menuAnim_.durationSec);
    const float p =
        static_cast<float>(std::clamp(menuAnim_.elapsedSec / dur, 0.0, 1.0));
    menuAnim_.heightFraction = 1.0f;
    menuAnim_.alpha = 1.0f - p;
    if (menuAnim_.elapsedSec + 1e-9 >= dur) {
      if (menuAnim_.hasChainedNext) {
        const InteractiveScreen chained = menuAnim_.chainedNextScreen;
        menuAnim_ = {};
        menuAnim_.phase = MenuAnimationPhase::OpeningUnroll;
        menuAnim_.targetScreen = chained;
        menuAnim_.hasChainedNext = false;
        menuAnim_.elapsedSec = 0.0;
        menuAnim_.durationSec =
            (returnScreen_ == InteractiveScreen::Playing) ? 0.75 : 0.50;
        menuAnim_.heightFraction = 0.0f;
        menuAnim_.alpha = 0.0f;
      } else {
        const InteractiveScreen target = menuAnim_.targetScreen;
        menuAnim_ = {};
        if (target == InteractiveScreen::Playing && scenePlayer_) {
          ResetCursorIdleAndShow();
  StopMenuBgm();
          scenePlayer_->StopStandaloneVoice();
          scenePlayer_->ReleasePauseHold(
              CrossDaysScenePlayer::PauseReason::ModalOverlay);
        }
      }
    }
    return;
  }

  if (screen_ == InteractiveScreen::BootLogo ||
      screen_ == InteractiveScreen::BootOpening) {
    AdvanceBootMedia(dtSeconds);
    return;
  }

  if (telopActive_) {
    telopElapsedSec_ += dtSeconds;
    if (telopElapsedSec_ >= bootConfig_.TelopTotalDurationSeconds()) {
      telopActive_ = false;
      telopElapsedSec_ = 0.0;
    }
  }

  // Exact SystemMenu.dll FUN_1000d160 MenuBar smooth fade (300ms in / 1000ms out)
  // + exact 0x1000d6b0 10-frame AUTO book animation (1000/(speedIdx+1) ms/frame,
  // frozen when paused!).
  if (screen_ == InteractiveScreen::Playing) {
    if (menuBarOpen_) {
      menuBarFadeAlpha_ = std::min(
          1.0f, menuBarFadeAlpha_ + static_cast<float>(dtSeconds / 0.30));
    } else {
      menuBarFadeAlpha_ = std::max(
          0.0f, menuBarFadeAlpha_ - static_cast<float>(dtSeconds / 1.00));
    }
    const bool pausedNow = scenePlayer_ && scenePlayer_->IsPaused();
    if (autoMode_ && !pausedNow) {
      autoBookAnimElapsedSec_ += dtSeconds;
      const double msPerFrame =
          1000.0 / static_cast<double>(std::clamp(playbackSpeedIndex_, 0, 4) + 1);
      const long long rawFrame = static_cast<long long>(
          std::floor((autoBookAnimElapsedSec_ * 1000.0) / msPerFrame));
      autoBookAnimFrame_ = static_cast<int>(((rawFrame % 10LL) + 10LL) % 10LL);
    }
  }

  if (screen_ == InteractiveScreen::Playing && scenePlayer_ &&
      scenePlayer_->IsLoaded()) {
    // Exact CrossDays.exe InputIdleCursorManager (0x435ef0/0x435e40/0x4360e0):
    // Hide cursor after 3000ms of mouse inactivity during active Gameplay
    // (disabled when MenuBar is open, in transition, or focus lost).
    if (IsCursorIdleTrackingEnabled()) {
      if (std::isfinite(dtSeconds) && dtSeconds > 0.0) {
        cursorIdleElapsedSec_ += dtSeconds;
      }
      if (!cursorHiddenByIdle_ &&
          cursorIdleElapsedSec_ > kCursorIdleHideTimeoutSec) {
        cursorHiddenByIdle_ = true;
        if (!config_.headlessSmoke) {
          (void)SDL_HideCursor();
        }
      }
    } else {
      ResetCursorIdleAndShow();
    }
    const bool pausedNow = scenePlayer_->IsPaused();
    // A seek/skip can have activated a choice before the first update. Apply
    // manual x1 policy before advancing its timer, not after an accelerated
    // step could have expired it.
    if (scenePlayer_->NarrativeState().activeChoice.active &&
        (!choiceOverlay_.active || choiceOverlay_.sceneLoadGeneration !=
                                      scenePlayer_->SceneLoadGeneration())) {
      if (choiceOverlay_.active)
        ResetChoiceOverlayImmediate();
      SyncChoiceOverlayOnActivate();
    }
    // Consume the entire wall-time budget, splitting at choice boundaries.
    // Recompute the rate after activation (manual x1) and decision (restore).
    double remaining = std::max(0.0, dtSeconds);
    bool choiceActivatedThisStep = false;
    const bool wasAlreadyFading = choiceOverlay_.fading;
    const auto maxSteps = scenePlayer_->Script().events.size() * 2 + 3;
    for (size_t step = 0; step < maxSteps; ++step) {
    const bool wasActive = scenePlayer_->NarrativeState().activeChoice.active;
    const double consumed = scenePlayer_->Advance(
        engine_->GetRenderer(), remaining, true, false, true,
        choiceActivatedThisStep);
    remaining = std::max(0.0, remaining - consumed);
    // Exact SystemMenu.dll FUN_1000dc30:188: auto-clear 2-stage Back arm flag
    // (MenuBar+0x8c) only when the integer story tick exceeds 72.
    if (backDoublePressArmed_ && scenePlayer_->NarrativeState().currentTick > 72) {
      backDoublePressArmed_ = false;
    }

    // Sync original Cross Days choice overlay activation (FUN_00419b20):
    // Activate whenever a new SetSELECT prompt becomes active (distinct script,
    // eventOrdinal, OR sceneLoadGeneration so re-entry via Back/Load/Seek
    // NEVER blocks a legitimate prompt!).
    const auto &ns = scenePlayer_->NarrativeState();
    const bool isNewChoicePrompt =
        ns.activeChoice.active &&
        (!choiceOverlay_.decided ||
         ns.scriptLogicalPath != choiceOverlay_.scriptLogicalPath ||
         ns.activeChoice.eventOrdinal != choiceOverlay_.eventOrdinal ||
         scenePlayer_->SceneLoadGeneration() !=
             choiceOverlay_.sceneLoadGeneration);
    if (isNewChoicePrompt && !choiceOverlay_.active) {
      SyncChoiceOverlayOnActivate();
    }

    // Handle natural SetSELECT endTick timeout (FUN_00419b20):
    //   Normal mode: -1 (SeCancel)
    //   Auto mode:   rand() % (count + 1) - 1 (SeSelect if >=0, SeCancel if -1)
    if (scenePlayer_->DidChoiceTimeOut() && choiceOverlay_.active &&
        !choiceOverlay_.decided) {
      const int n = static_cast<int>(choiceOverlay_.slots.size());
      const int decision = autoMode_ ? PickAutoModeChoiceIndex(n) : -1;
      (void)FinalizeChoiceSelection(decision);
    }
    // Retail 0x414b20 invokes 0x419b20 once per frame. If that invocation
    // activates a SetSELECT, it returns through the UI tail and cannot also
    // execute the timeout branch. Preserve the rest of this frame's wall-time
    // at the newly selected playback rate, but suppress timeout until the next
    // StepSimulation poll even if that remainder reaches endTick-1.
    if (!wasActive && scenePlayer_->NarrativeState().activeChoice.active)
      choiceActivatedThisStep = true;
    if (scenePlayer_->IsFinished() || pausedNow || remaining <= 1e-9)
      break;
    // A zero-time activation/expiration still changes state; otherwise stop
    // rather than spin if an invalid or paused timeline cannot advance.
    if (consumed <= 1e-9 &&
        wasActive == scenePlayer_->NarrativeState().activeChoice.active)
      break;
    }

    // Advance 1s white / 1s+1s orange choice fade-out animation (FUN_00428300)
    if (wasAlreadyFading && choiceOverlay_.fading && !pausedNow) {
      bool anyStillVisible = false;
      for (auto &slot : choiceOverlay_.slots) {
        slot.animElapsedSec += dtSeconds;
        const double maxDur = (slot.animState == 3) ? 2.0 : 1.0;
        if (slot.animElapsedSec < maxDur) {
          anyStillVisible = true;
        }
      }
      if (!anyStillVisible) {
        choiceOverlay_.fading = false;
        choiceOverlay_.slots.clear();
      }
    }

    if (scenePlayer_->IsFinished()) {
      // If a scene reached [Next] while a choice had just timed out on the same
      // step, ensure timeout decision is finalized before advancing KTRF!
      if (choiceOverlay_.active && !choiceOverlay_.decided) {
        const int n = static_cast<int>(choiceOverlay_.slots.size());
        const int decision = autoMode_ ? PickAutoModeChoiceIndex(n) : -1;
        (void)FinalizeChoiceSelection(decision);
      }
      HandleFinishedScene();
    }
  }
}

void CrossDaysGameRuntime::SyncEngineGameState() {
  using Kotonoha::GameState;
  if (screen_ == InteractiveScreen::BootLogo || screen_ == InteractiveScreen::BootOpening)
    SetState(GameState::Splash);
  else if (screen_ == InteractiveScreen::Playing)
    SetState(GameState::Gameplay);
  else
    SetState(GameState::Menu);
}

void CrossDaysGameRuntime::SyncEnginePause() {
  if (!engine_) return;
  const bool paused = engine_->isStoryPaused();
  if (scenePlayer_) {
    using Reason = CrossDaysScenePlayer::PauseReason;
    if (paused) {
      if (!scenePlayer_->HasPauseHold(Reason::EngineDebug))
        scenePlayer_->CancelPendingPrefetches();
      scenePlayer_->AcquirePauseHold(Reason::EngineDebug);
    } else scenePlayer_->ReleasePauseHold(Reason::EngineDebug);
  }
  if (bootVideoPlayer_ && bootVideoPlayer_->isOpen()) bootVideoPlayer_->setPaused(paused);
  if (menuBgmPlayer_ && menuBgmPlayer_->isOpen()) menuBgmPlayer_->setPaused(paused);
  if (paused) ResetCursorIdleAndShow();
}

std::filesystem::path CrossDaysGameRuntime::debugAssetOverlayDirectory() const {
  return persistence_ ? persistence_->DocumentsDir() / "overlay" : std::filesystem::path{};
}

void CrossDaysGameRuntime::update() {
  const std::uint64_t nowNs = SDL_GetTicksNS();
  double dt = 1.0 / 60.0;
  if (lastTickNs_ != 0u && nowNs > lastTickNs_) {
    // Bounded delta avoids extreme single-frame jumps during window drag while
    // A5-C self-timed audio ensures stalls NEVER cause backward audio seeks!
    dt = std::min(0.25, static_cast<double>(nowNs - lastTickNs_) / 1e9);
  }
  lastTickNs_ = nowNs;
  SyncEngineGameState();
  SyncEnginePause();
  if (engine_) {
    options_.masterMuted = engine_->GetAudio().isMasterMuted();
    const bool wasFullscreen = fullscreen_;
    fullscreen_ = (SDL_GetWindowFlags(&engine_->GetWindow()) & SDL_WINDOW_FULLSCREEN) != 0;
    options_.fullscreen = fullscreen_;
    if (wasFullscreen != fullscreen_) PersistConfigBestEffort();
  }
  if (!engine_ || !engine_->isStoryPaused()) StepSimulation(dt);
}

bool CrossDaysGameRuntime::onEvent(Kotonoha::EventRef event) {
  if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
      event.type == SDL_EVENT_QUIT) {
    // A6-R8-P0.2: Route window close (X / Alt+F4 / WM_CLOSE) through authentic
    // CrossDays.exe 0x40f540 -> FUN_004123f0(1) ExitConfirm flow!
    return OnWindowCloseRequested();
  }
  if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
    ResetCursorIdleAndShow();
    // Exact CrossDays.exe 0x4151a7 (0x8010/0x8011) + FUN_00411cb0 refcounted
    // pause: acquire FocusLoss hold independently of Manual/ModalOverlay holds!
    if (screen_ == InteractiveScreen::Playing && scenePlayer_ &&
        scenePlayer_->IsLoaded()) {
      scenePlayer_->AcquirePauseHold(
          CrossDaysScenePlayer::PauseReason::FocusLoss);
      pausedByFocusLoss_ = true;
    }
    return false;
  }
  if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
    if (pausedByFocusLoss_) {
      pausedByFocusLoss_ = false;
      if (scenePlayer_) {
        scenePlayer_->ReleasePauseHold(
            CrossDaysScenePlayer::PauseReason::FocusLoss);
        if (screen_ == InteractiveScreen::Playing && scenePlayer_->IsLoaded()) {
          lastTickNs_ = SDL_GetTicksNS();
        }
      }
    }
    return false;
  }
  if (event.type == SDL_EVENT_MOUSE_MOTION) {
    // Exact CrossDays.exe 0x4360e0 (WM_MOUSEMOVE 0x436210..0x436245): only real
    // coordinate movement (x != lastX || y != lastY) resets idle & shows cursor!
    if (event.motion.x != lastCursorRawX_ || event.motion.y != lastCursorRawY_) {
      lastCursorRawX_ = event.motion.x;
      lastCursorRawY_ = event.motion.y;
      ResetCursorIdleAndShow();
    }
    if (IsInputLockedByTransition())
      return false;
    // Kotonoha::Engine::dispatchEvent() ALREADY applies
    // SDL_ConvertEventToRenderCoordinates() into RenderSpace::Novel (1280x720
    // logical viewport with exact letterbox/pillarbox & DPI handling).
    // Consume logical coordinates directly — NEVER double-transform!
    const float lx = event.motion.x;
    const float ly = event.motion.y;
    if (lx >= 0.0f && lx < 1280.0f && ly >= 0.0f && ly < 720.0f) {
      HoverLogical(lx, ly);
    } else {
      hoveredCmapId_ = -1;
      hoveredBackLogRow_ = -1;
      menuBarHoveredButton_ = -1;
      if (menuBarOpen_ && menuBarOpenedByHover_) {
        menuBarOpen_ = false;
        menuBarOpenedByHover_ = false;
      }
    }
    return false;
  }
  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
    ResetCursorIdleAndShow();
    if (IsInputLockedByTransition())
      return true;
    if (event.button.button == SDL_BUTTON_RIGHT) {
      if (screen_ == InteractiveScreen::Playing) {
        if (bridge_ && bridge_->IsReplayActive()) {
          ExitReplayToReplayMenu();
          return true;
        }
        if ((choiceOverlay_.active && !choiceOverlay_.decided) ||
            (scenePlayer_ && scenePlayer_->NarrativeState().activeChoice.active)) {
          return TriggerCommand("choice.cancel");
        }
        return TriggerCommand(menuBarOpen_ ? "bar.hide" : "bar.show");
      }
      if (screen_ != InteractiveScreen::Title &&
          screen_ != InteractiveScreen::BootLogo &&
          screen_ != InteractiveScreen::BootOpening) {
        return TriggerCommand("nav.back");
      }
      return false;
    }
    if (event.button.button == SDL_BUTTON_LEFT) {
      const float lx = event.button.x;
      const float ly = event.button.y;
      if (lx >= 0.0f && lx < 1280.0f && ly >= 0.0f && ly < 720.0f) {
        return ClickLogical(lx, ly);
      }
    }
    return false;
  }
  if (event.type == SDL_EVENT_MOUSE_WHEEL) {
    ResetCursorIdleAndShow();
    if (IsInputLockedByTransition())
      return false;
    if (screen_ == InteractiveScreen::SomCon &&
        displayPopupKind_ != DisplayOptionsPopupKind::None) {
      if (event.wheel.y > 0.0f)
        ScrollDisplayOptionsPopup(-1);
      else if (event.wheel.y < 0.0f)
        ScrollDisplayOptionsPopup(1);
      return true;
    }
    if (screen_ == InteractiveScreen::BackLog) {
      // Exact SystemMenu.dll FUN_10003730: mouse wheel scrolls SILENTLY!
      if (event.wheel.y > 0.0f)
        return TriggerCommand("backlog.silent_up");
      if (event.wheel.y < 0.0f)
        return TriggerCommand("backlog.silent_down");
    }
    if (screen_ == InteractiveScreen::Playing && scenePlayer_ &&
        scenePlayer_->IsLoaded()) {
      // Exact CrossDays.exe FUN_00417930:30-39 + FUN_00411e10/e80:
      // MouseWheel adjusts playback speed when host+0xc0 is false and
      // host+0x70 is true, and additionally requires host+0x19c==0. This
      // differs from the MenuBar mouse speed buttons, which do not check +0x19c.
      const bool choiceActive =
          choiceOverlay_.active ||
          scenePlayer_->NarrativeState().activeChoice.active;
      if (!choiceActive && scenePlayer_->IsSkipAllowedNow()) {
        int nextIdx = playbackSpeedIndex_;
        if (event.wheel.y > 0.0f)
          nextIdx = std::min(4, playbackSpeedIndex_ + 1);
        else if (event.wheel.y < 0.0f)
          nextIdx = std::max(0, playbackSpeedIndex_ - 1);
        if (nextIdx != playbackSpeedIndex_) {
          SetExplicitPlaybackSpeed(nextIdx, true);
          return true;
        }
      }
    }
    return false;
  }
  if (event.type == SDL_EVENT_FINGER_DOWN) {
    ResetCursorIdleAndShow();
    return ClickLogical(event.tfinger.x * 1280.0f, event.tfinger.y * 720.0f);
  }
  if (event.type == SDL_EVENT_KEY_DOWN) {
    const SDL_Keycode key = event.key.key;
    const bool isRepeat = event.key.repeat;
    const bool altHeld = (event.key.mod & SDL_KMOD_ALT) != 0;
    const bool ctrlHeldGlobal = (event.key.mod & SDL_KMOD_CTRL) != 0;
    // Exact CrossDays.exe 0x40f540 / 0x40f580: Alt+F4 & Ctrl+Q invoke
    // OnWindowCloseRequested() globally across Title, Playing, and Menus!
    if (!isRepeat &&
        ((altHeld && key == SDLK_F4) || (ctrlHeldGlobal && key == SDLK_Q))) {
      return OnWindowCloseRequested();
    }
    // Exact CrossDays.exe 0x40f5af (0x8000000d): Alt+Enter toggles fullscreen!
    if (!isRepeat && altHeld &&
        (key == SDLK_RETURN || key == SDLK_KP_ENTER)) {
      // Alt+Enter would bypass the pending Display Options draft/APPLY flow.
      if (screen_ == InteractiveScreen::SomCon)
        return false;
      if (!ToggleExclusiveWindowMode()) return false;
      PersistConfigBestEffort();
      return true;
    }
    if (IsInputLockedByTransition())
      return false;
    if (screen_ == InteractiveScreen::SomCon &&
        displayPopupKind_ != DisplayOptionsPopupKind::None) {
      if (key == SDLK_ESCAPE) {
        if (!isRepeat) {
          CloseDisplayOptionsPopup();
          PlayUiSfxBestEffort(UiSfxKind::Cancel,
                              "display.popup.close.keyboard");
        }
        return true;
      }
      if (key == SDLK_UP || key == SDLK_DOWN) {
        const int direction = (key == SDLK_UP) ? -1 : 1;
        const int maxIndex =
            std::max(0, static_cast<int>(displayPopupItems_.size()) - 1);
        displayPopupHoverIndex_ = std::clamp(
            displayPopupHoverIndex_ < 0 ? displayPopupScrollOffset_
                                        : displayPopupHoverIndex_ + direction,
            0, maxIndex);
        constexpr int kVisibleRows = 7;
        if (displayPopupHoverIndex_ < displayPopupScrollOffset_)
          displayPopupScrollOffset_ = displayPopupHoverIndex_;
        else if (displayPopupHoverIndex_ >=
                 displayPopupScrollOffset_ + kVisibleRows)
          displayPopupScrollOffset_ =
              displayPopupHoverIndex_ - kVisibleRows + 1;
        hoveredCmapId_ = displayPopupHoverIndex_ -
                             displayPopupScrollOffset_ +
                         1;
        return true;
      }
      if (key == SDLK_PAGEUP || key == SDLK_PAGEDOWN) {
        ScrollDisplayOptionsPopup(key == SDLK_PAGEUP ? -7 : 7);
        return true;
      }
      if (key == SDLK_HOME || key == SDLK_END) {
        displayPopupHoverIndex_ =
            key == SDLK_HOME
                ? 0
                : std::max(0, static_cast<int>(displayPopupItems_.size()) - 1);
        displayPopupScrollOffset_ = std::clamp(
            displayPopupHoverIndex_ - 3, 0,
            std::max(0, static_cast<int>(displayPopupItems_.size()) - 7));
        hoveredCmapId_ = displayPopupHoverIndex_ -
                             displayPopupScrollOffset_ +
                         1;
        return true;
      }
      if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE) {
        if (!isRepeat &&
            SelectDisplayOptionsPopupItem(displayPopupHoverIndex_)) {
          PlayUiSfxBestEffort(UiSfxKind::Click,
                              "display.popup.select.keyboard");
        }
        return true;
      }
    }
    if (screen_ == InteractiveScreen::SomCon &&
        displayPopupKind_ == DisplayOptionsPopupKind::None) {
      if (key == SDLK_ESCAPE) {
        if (!isRepeat)
          return TriggerCommand("nav.back");
        return true;
      }
      if (key == SDLK_TAB) {
        if (!isRepeat)
          MoveDisplayOptionsFocusTab((event.key.mod & SDL_KMOD_SHIFT) != 0
                                         ? -1
                                         : 1);
        return true;
      }
      if (key == SDLK_LEFT || key == SDLK_RIGHT || key == SDLK_UP ||
          key == SDLK_DOWN) {
        if (key == SDLK_LEFT)
          MoveDisplayOptionsFocus(-1, 0);
        else if (key == SDLK_RIGHT)
          MoveDisplayOptionsFocus(1, 0);
        else if (key == SDLK_UP)
          MoveDisplayOptionsFocus(0, -1);
        else
          MoveDisplayOptionsFocus(0, 1);
        return true;
      }
      if (key == SDLK_HOME || key == SDLK_END) {
        if (!isRepeat) {
          displayFocusedCmapId_ = key == SDLK_HOME ? 1 : 17;
          hoveredCmapId_ = -1;
        }
        return true;
      }
      if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE) {
        if (!isRepeat && displayFocusedCmapId_ > 0)
          return HandleCmapClick(displayFocusedCmapId_, 0.0f, 0.0f);
        return true;
      }
    }
    // Exact SystemMenu.dll FUN_100051a0 (0x100051d1..0x10005298): Left/Right +
    // Enter keyboard navigation on ExitConfirm / TitleConfirm / Save/Load popup
    if ((screen_ == InteractiveScreen::ExitConfirm ||
         screen_ == InteractiveScreen::TitleConfirm ||
         screen_ == InteractiveScreen::OverwriteConfirm ||
         screen_ == InteractiveScreen::LoadConfirm) &&
        !isRepeat) {
      if (key == SDLK_LEFT || key == SDLK_UP) {
        hoveredCmapId_ = 1; // YES
        return true;
      }
      if (key == SDLK_RIGHT || key == SDLK_DOWN) {
        hoveredCmapId_ = 2; // NO
        return true;
      }
      if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
        if (hoveredCmapId_ == 1)
          return TriggerCommand("popup.confirm");
        if (hoveredCmapId_ == 2)
          return TriggerCommand("popup.no");
        return false;
      }
    }
    if (screen_ == InteractiveScreen::BootLogo ||
        screen_ == InteractiveScreen::BootOpening) {
      if (!isRepeat &&
          (key == SDLK_ESCAPE || key == SDLK_RETURN || key == SDLK_SPACE))
        return TriggerCommand("boot.skip");
      return false;
    }
    if (key == SDLK_ESCAPE) {
      if (isRepeat)
        return false;
      if (screen_ == InteractiveScreen::Title)
        return TriggerCommand("title.exit");
      if (screen_ == InteractiveScreen::Playing) {
        if (bridge_ && bridge_->IsReplayActive()) {
          ExitReplayToReplayMenu();
          return true;
        }
        if ((choiceOverlay_.active && !choiceOverlay_.decided) ||
            (scenePlayer_ && scenePlayer_->NarrativeState().activeChoice.active)) {
          return TriggerCommand("choice.cancel");
        }
        return TriggerCommand(menuBarOpen_ ? "bar.hide" : "bar.show");
      }
      if (screen_ == InteractiveScreen::ExitConfirm ||
          screen_ == InteractiveScreen::TitleConfirm ||
          screen_ == InteractiveScreen::OverwriteConfirm ||
          screen_ == InteractiveScreen::LoadConfirm) {
        return TriggerCommand("popup.cancel");
      }
      return TriggerCommand("nav.back");
    }
    if (screen_ == InteractiveScreen::Playing) {
      // Exact CrossDays.exe FUN_00428980 keyboard navigation during active choice:
      //   Left/Up:     decrement hovered option with wrap-around
      //   Right/Down:  increment hovered option with wrap-around
      //   Enter/Space: confirm hovered option (if hovered != -1, non-repeat)
      if (choiceOverlay_.active && !choiceOverlay_.decided &&
          !choiceOverlay_.slots.empty()) {
        const int n = static_cast<int>(choiceOverlay_.slots.size());
        if (key == SDLK_LEFT || key == SDLK_UP) {
          int nextIdx = choiceOverlay_.hoveredIndex - 1;
          if (nextIdx < 0)
            nextIdx = n - 1;
          choiceOverlay_.hoveredIndex = nextIdx;
          for (int i = 0; i < n; ++i)
            choiceOverlay_.slots[static_cast<std::size_t>(i)].hovered =
                (i == nextIdx);
          hoveredCmapId_ = nextIdx + 1;
          return true;
        }
        if (key == SDLK_RIGHT || key == SDLK_DOWN) {
          int nextIdx = choiceOverlay_.hoveredIndex + 1;
          if (nextIdx >= n)
            nextIdx = 0;
          choiceOverlay_.hoveredIndex = nextIdx;
          for (int i = 0; i < n; ++i)
            choiceOverlay_.slots[static_cast<std::size_t>(i)].hovered =
                (i == nextIdx);
          hoveredCmapId_ = nextIdx + 1;
          return true;
        }
        if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE) {
          if (!isRepeat && choiceOverlay_.hoveredIndex >= 0 &&
              choiceOverlay_.hoveredIndex < n) {
            return FinalizeChoiceSelection(choiceOverlay_.hoveredIndex);
          }
          return false;
        }
      }
      if (isRepeat)
        return false;
      // Exact CrossDays.exe Host Vtable Slot 65 (0x412010) + FilmEngine
      // dispatcher (0x414f70 / jump table 0x41523c) 19 original shortcuts:
      //   SPACE / Ctrl+P -> 0x8001 Pause/Resume toggle
      //   Ctrl+1/2/4/6/8 -> 0x8002 Speed {1.0, 2.0, 4.0, 12.0, 24.0}
      //   Ctrl+S -> 0x8003 Save          Ctrl+L -> 0x8004 Load
      //   Ctrl+C -> 0x8005 Subtitles     Ctrl+B -> 0x8006 BackLog
      //   Ctrl+A -> 0x8007 AUTO          Ctrl+O -> 0x8008 Options
      //   Ctrl+R -> 0x8009 Back/Rewind   Ctrl+K -> 0x800a Skip
      //   Ctrl+T -> 0x800b Title confirm Ctrl+M -> 0x800c RouteMap
      //   Ctrl+E -> 0x800d Exit confirm  Ctrl+F -> 0x800f Fast-Forward/Skip
      // Non-original bare keys (S, L, B, 1, 2, SPACE->Skip) are removed!
      const bool ctrlHeld = (event.key.mod & SDL_KMOD_CTRL) != 0;
      if (!ctrlHeld && key == SDLK_SPACE)
        return TriggerCommand("bar.pause");
      if (ctrlHeld) {
        if (key == SDLK_P) return TriggerCommand("bar.pause");
        if (key == SDLK_1) return TriggerCommand("bar.kbd_speed.0");
        if (key == SDLK_2) return TriggerCommand("bar.kbd_speed.1");
        if (key == SDLK_4) return TriggerCommand("bar.kbd_speed.2");
        if (key == SDLK_6) return TriggerCommand("bar.kbd_speed.3");
        if (key == SDLK_8) return TriggerCommand("bar.kbd_speed.4");
        if (key == SDLK_S) return TriggerCommand("bar.save");
        if (key == SDLK_L) return TriggerCommand("bar.load");
        if (key == SDLK_C) return TriggerCommand("bar.text_toggle");
        if (key == SDLK_B) return TriggerCommand("bar.backlog");
        if (key == SDLK_A) return TriggerCommand("bar.auto");
        if (key == SDLK_O) return TriggerCommand("bar.options");
        if (key == SDLK_R) return TriggerCommand("bar.back");
        if (key == SDLK_K) return TriggerCommand("bar.skip");
        if (key == SDLK_T) return TriggerCommand("bar.title");
        if (key == SDLK_M) return TriggerCommand("bar.routemap");
        // Exact CrossDays.exe FUN_00414f40:94-98 (0x800d -> OpenMenu(7)) +
        // SystemMenu.dll setSystemInit(7) -> DAT_10025138 = SomCon!
        // (ExitConfirm is Ctrl+Q / WM_CLOSE per 0x40f540 / 0x40f580 -> menu 9!)
        if (key == SDLK_E) return TriggerCommand("bar.somcon");
        if (key == SDLK_F) return TriggerCommand("bar.superskip");
      }
    }
    if (screen_ == InteractiveScreen::BackLog) {
      // Exact SystemMenu.dll FUN_10003730: keyboard arrows scroll SILENTLY!
      if (key == SDLK_UP) return TriggerCommand("backlog.silent_up");
      if (key == SDLK_DOWN) return TriggerCommand("backlog.silent_down");
      if (key == SDLK_PAGEUP) return TriggerCommand("backlog.silent_pgup");
      if (key == SDLK_PAGEDOWN) return TriggerCommand("backlog.silent_pgdn");
    }
  }
  return false;
}

UiRenderPlan CrossDaysGameRuntime::BuildCurrentScreenPlan() const {
  const bool englishLabels = (uiCatalog_.Locale() != "ja");
  switch (screen_) {
  case InteractiveScreen::Title: {
    CrossDaysTitleViewState st;
    st.backgroundAsset = titleBgAssetId_;
    st.hoveredButton = (hoveredCmapId_ >= 1 && hoveredCmapId_ <= 5)
                           ? (hoveredCmapId_ - 1)
                           : -1;
    st.replayUnlocked =
        persistence_ && !persistence_->UnlockedReplays().empty();
    st.englishLabels = englishLabels;
    return CrossDaysUiRenderPlans::BuildTitlePlan(st, uiCatalog_);
  }
  case InteractiveScreen::ExitConfirm:
  case InteractiveScreen::TitleConfirm:
  case InteractiveScreen::OverwriteConfirm:
  case InteractiveScreen::LoadConfirm: {
    CrossDaysPopupViewState st;
    if (screen_ == InteractiveScreen::ExitConfirm)
      st.kind = CrossDaysPopupViewState::Kind::ExitGame;
    else if (screen_ == InteractiveScreen::TitleConfirm)
      st.kind = CrossDaysPopupViewState::Kind::ReturnToTitle;
    else if (screen_ == InteractiveScreen::OverwriteConfirm)
      st.kind = CrossDaysPopupViewState::Kind::SaveConfirm;
    else
      st.kind = CrossDaysPopupViewState::Kind::LoadConfirm;
    st.hoveredButton =
        (hoveredCmapId_ == 1 || hoveredCmapId_ == 2) ? (hoveredCmapId_ - 1) : -1;
    st.targetSlotIndex = pendingConfirmSlot_;
    st.englishLabels = englishLabels;
    return CrossDaysUiRenderPlans::BuildPopupPlan(st, uiCatalog_);
  }
  case InteractiveScreen::Save:
  case InteractiveScreen::Load: {
    CrossDaysSaveLoadViewState st;
    st.isSaveMode = (screen_ == InteractiveScreen::Save);
    st.currentPage = saveLoadPage_;
    st.hoveredCmapId = hoveredCmapId_;
    st.selectedSlotInPage = selectedSaveSlotInPage_;
    if (persistence_) {
      st.slots = persistence_->ListSaveSlots(
          CrossDaysPersistence::kRetailMaxSaveSlots);
    }
    st.englishLabels = englishLabels;
    return CrossDaysUiRenderPlans::BuildSaveLoadPlan(st, uiCatalog_);
  }
  case InteractiveScreen::Replay: {
    CrossDaysReplayViewState st;
    st.currentPage = replayPage_;
    st.hoveredCmapId = hoveredCmapId_;
    if (persistence_)
      st.items = CrossDaysUiModels::BuildReplayModel(*persistence_);
    st.englishLabels = englishLabels;
    return CrossDaysUiRenderPlans::BuildReplayPlan(st, uiCatalog_);
  }
  case InteractiveScreen::RouteMap: {
    CrossDaysRouteMapViewState st;
    st.episode = routeMapEpisodeTab_;
    st.hoveredCmapId = hoveredCmapId_;
    if (persistence_) {
      st.items = CrossDaysUiModels::BuildRouteMapModel(*persistence_);
      st.completionPercent =
          persistence_->ComputeAudit(&session_).progressPercent;
    }
    if (surfaceResolver_) {
      char buf[48];
      std::snprintf(buf, sizeof(buf), "ROUTEMAP/ROUTEMAP%02d",
                    routeMapEpisodeTab_);
      st.episodeWideCmap = surfaceResolver_->LoadCmapForGrid(
          buf, ResolutionGrid::Res800x450);
    }
    st.englishLabels = englishLabels;
    return CrossDaysUiRenderPlans::BuildRouteMapPlan(st, uiCatalog_);
  }
  case InteractiveScreen::BackLog: {
    CrossDaysBackLogViewState st;
    st.scrollOffset = backLogScrollOffset_;
    st.hoveredCmapId = hoveredCmapId_;
    st.hoveredRow = hoveredBackLogRow_;
    st.entries = uiModels_.BackLog();
    st.englishLabels = englishLabels;
    return CrossDaysUiRenderPlans::BuildBackLogPlan(st, uiCatalog_);
  }
  case InteractiveScreen::Options: {
    CrossDaysOptionViewState st;
    st.options = options_;
    st.activeResolution = activeRes_;
    st.fullscreen = fullscreen_;
    st.hoveredCmapId = hoveredCmapId_;
    st.englishLabels = englishLabels;
    return CrossDaysUiRenderPlans::BuildOptionPlan(st, uiCatalog_);
  }
  case InteractiveScreen::SomCon: {
    auto st = BuildDisplayOptionsViewState();
    st.englishLabels = englishLabels;
    return CrossDaysUiRenderPlans::BuildDisplayOptionsPlan(st, uiCatalog_);
  }
  default:
    return {};
  }
}

void CrossDaysGameRuntime::RenderBoot(Kotonoha::RendererRef renderer) {
  const SDL_FRect full{0.0f, 0.0f, 1280.0f, 720.0f};
  const float fadeAlpha = ComputeBootLogoFadeAlpha();
  if (bootVideoPlayer_ && bootVideoPlayer_->isOpen() &&
      bootVideoPlayer_->hasVideoFrame()) {
    ScenePresentationScope scope(renderer, activeRes_);
    bootVideoPlayer_->render(renderer, full, nullptr, false, false);
    if (screen_ == InteractiveScreen::BootLogo && fadeAlpha < 0.999f) {
      SDL_SetRenderDrawBlendMode(&renderer, SDL_BLENDMODE_BLEND);
      const std::uint8_t blackA = static_cast<std::uint8_t>(
          std::clamp(std::lround((1.0f - fadeAlpha) * 255.0f), 0L, 255L));
      SDL_SetRenderDrawColor(&renderer, 0, 0, 0, blackA);
      SDL_RenderFillRect(&renderer, &full);
    }
    return;
  }
  if (screen_ == InteractiveScreen::BootLogo && surfaceResolver_) {
    UiRenderPlan p;
    p.screenId = "boot_logo";
    UiDrawOp op;
    op.kind = UiDrawKind::FullTexture;
    op.textureAssetId = "System/SYSTEM/LOGO.PNG";
    op.dstBase = {0.0f, 0.0f, 800.0f, 450.0f};
    p.ops.push_back(std::move(op));
    surfaceResolver_->ExecutePlan(renderer, p, activeRes_, false, uiFont_.get(),
                                  smallFont_.get(), fadeAlpha);
  }
}

UiRenderPlan CrossDaysGameRuntime::BuildActiveChoicePlan() const {
  if (!choiceOverlay_.active && !choiceOverlay_.fading)
    return {};
  CrossDaysChoiceViewState st;
  st.activeResolution = activeRes_;
  st.autoMode = autoMode_;
  st.hoveredChoiceIndex = choiceOverlay_.hoveredIndex;
  st.slots = choiceOverlay_.slots;
  if (scenePlayer_) {
    st.prompt = scenePlayer_->NarrativeState().activeChoice;
  }
  return CrossDaysUiRenderPlans::BuildChoicePlan(st);
}

UiRenderPlan CrossDaysGameRuntime::BuildActiveMenuBarPlan() const {
  // FUN_00413550 caller suppresses the whole HUD during menu/black
  // transitions; the DLL's own selected-speed draw is independent of
  // normal bar enablement and visibility.
  if (screen_ != InteractiveScreen::Playing ||
      menuAnim_.phase != MenuAnimationPhase::None ||
      gameplayTransition_.phase == GameplayTransitionPhase::FadeOutToBlack ||
      gameplayTransition_.phase == GameplayTransitionPhase::BlackHoldInit) {
    return {};
  }
  const bool englishLabels = (uiCatalog_.Locale() != "ja");
  CrossDaysMenuBarViewState bar;
  bar.visible = (menuBarOpen_ || menuBarFadeAlpha_ > 0.001f);
  bar.fadeAlpha = menuBarOpen_ ? std::max(menuBarFadeAlpha_,
                                          config_.headlessSmoke ? 1.0f : 0.0f)
                               : menuBarFadeAlpha_;
  bar.paused = scenePlayer_ && scenePlayer_->IsPaused();
  bar.autoMode = autoMode_;
  bar.autoBookAnimFrame = autoBookAnimFrame_;
  bar.autoDrawAlwaysVisible = options_.autoDrawAlwaysVisible;
  bar.playbackSpeedIndex =
      scenePlayer_ && scenePlayer_->PlaybackRate() >= 2.0
          ? playbackSpeedIndex_
          : 0;
  bar.speedSpriteIndex = menuBarSpeedSpriteIndex_;
  bar.subtitlesVisible = options_.textViewEnabled;
  bar.skipAllowed = scenePlayer_ && scenePlayer_->IsSkipAllowedNow();
  bar.inChoice = choiceOverlay_.active ||
                 (scenePlayer_ && scenePlayer_->NarrativeState().activeChoice.active);
  bar.isReplay = bridge_ && bridge_->IsReplayActive();
  bar.hoveredControlId =
      menuBarHoveredButton_ >= 0 ? menuBarHoveredButton_ + 1 : -1;
  bar.englishLabels = englishLabels;
  return CrossDaysUiRenderPlans::BuildMenuBarPlan(bar, uiCatalog_);
}

void CrossDaysGameRuntime::RenderPlaying(Kotonoha::RendererRef renderer) {
  if (scenePlayer_ && scenePlayer_->IsLoaded()) {
    // Pure ASS-layer vertical lift ONLY while an original SetSELECT choice is
    // visible (124/155 retail choices overlap PrintText): keeps styles.ass and
    // original y=680 choice coordinates 100% untouched while preventing overlap.
    const bool choiceVisible = choiceOverlay_.active || choiceOverlay_.fading;
    scenePlayer_->Subtitles().SetChoiceAvoidanceMarginV(choiceVisible ? 108 : 0);
    ScenePresentationScope scope(renderer, activeRes_);
    scenePlayer_->Render(renderer, 1.0f);
  }
  if (!surfaceResolver_)
    return;
  const bool englishLabels = (uiCatalog_.Locale() != "ja");

  // 1. Episode Telop (strictly FUN_004132a0 + FILMENGINE.INI 24..120 ticks!)
  if (telopActive_) {
    const float alpha = bootConfig_.ComputeTelopAlpha(telopElapsedSec_);
    if (alpha > 0.001f) {
      const auto telopPlan = CrossDaysUiRenderPlans::BuildTelopPlan(
          telopEpisode_, alpha, englishLabels);
      surfaceResolver_->ExecutePlan(renderer, telopPlan, activeRes_,
                                    englishLabels, uiFont_.get(),
                                    smallFont_.get(), 1.0f, titleFont_.get());
    }
  }

  // 2. Original Cross Days SetSELECT choice overlay (CrossDays.exe FUN_00428300
  //    + FUN_00428f10: floating centered text at bottom of frame, #F0F0F0 idle
  //    vs #FE4A1F hover, 1s/2s fade-out, ZERO dark cards, ZERO modern timer bar!)
  //    Exact FUN_00413550: hidden while BaseSheet menu animation is active!
  const bool hideHudForMenuAnim =
      (menuAnim_.phase != MenuAnimationPhase::None) ||
      (gameplayTransition_.phase == GameplayTransitionPhase::FadeOutToBlack) ||
      (gameplayTransition_.phase == GameplayTransitionPhase::BlackHoldInit);
  if (!hideHudForMenuAnim && (choiceOverlay_.active || choiceOverlay_.fading)) {
    const auto choicePlan = BuildActiveChoicePlan();
    if (!choicePlan.ops.empty()) {
      surfaceResolver_->ExecutePlan(renderer, choicePlan, activeRes_, true,
                                    uiFont_.get(), smallFont_.get(), 1.0f,
                                    headingFont_.get());
    }
  }

  // 3. Authentic TOP 800x75 MenuBar with smooth 300ms/1000ms alpha fade
  //    (FUN_1000d160), 10-frame AUTO animated book (0x10022750), and persistent
  //    selected fast-forward button (>x2..>x32, this+0x7c @ 0x1000d89d..d8bd)!
  //    Exact FUN_00413550: hidden during BaseSheet menu animations!
  const auto barPlan = BuildActiveMenuBarPlan();
  if (!barPlan.ops.empty()) {
    surfaceResolver_->ExecutePlan(renderer, barPlan, activeRes_,
                                  englishLabels, uiFont_.get(),
                                  smallFont_.get());
  }
}

void CrossDaysGameRuntime::renderScene(Kotonoha::Scene &scene, Kotonoha::RendererRef renderer, float scale) const {
  ScenePresentationScope scope(renderer, activeRes_);
  Kotonoha::Runtime::renderScene(scene, renderer, scale);
}

void CrossDaysGameRuntime::RenderDiagnosticOverlay(
    Kotonoha::RendererRef renderer) {
  if (!config_.diagnosticUiMode)
    return;
  SDL_SetRenderDrawBlendMode(&renderer, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(&renderer, 10, 14, 22, 190);
  const SDL_FRect strip{12.0f, 12.0f, 520.0f, 64.0f};
  SDL_RenderFillRect(&renderer, &strip);
  std::ostringstream oss;
  oss << "[DIAG] node=" << debugNode();
  if (scenePlayer_ && scenePlayer_->IsLoaded()) {
    const auto t = scenePlayer_->SnapshotTelemetry();
    oss << " t=" << static_cast<int>(t.positionSeconds) << "s"
        << " v=" << t.activeVoiceCount << " se=" << t.activeSeChannels
        << " corr=" << t.totalAudioCorrections;
  }
  DrawText(renderer, smallFont_.get(), oss.str(), 20.0f, 22.0f,
           SDL_Color{255, 224, 120, 255}, false, 504.0f);
  DrawText(renderer, smallFont_.get(), statusBanner_, 20.0f, 44.0f,
           SDL_Color{200, 220, 245, 255}, false, 504.0f);
}

void CrossDaysGameRuntime::DrawText(Kotonoha::RendererRef renderer,
                                    TTF_Font *font, const std::string &text,
                                    float x, float y, SDL_Color color,
                                    bool centered, float maxW) {
  if (!font || text.empty())
    return;
  Kotonoha::SurfacePtr surf(TTF_RenderText_Blended(font, text.c_str(), 0, color));
  if (!surf)
    return;
  Kotonoha::TexturePtr tex(SDL_CreateTextureFromSurface(&renderer, surf.get()));
  if (!tex)
    return;
  float w = static_cast<float>(surf->w);
  float h = static_cast<float>(surf->h);
  if (maxW > 0.0f && w > maxW) {
    const float s = maxW / w;
    w = maxW;
    h *= s;
  }
  const SDL_FRect dst{centered ? (x - w * 0.5f) : x, y, w, h};
  SDL_RenderTexture(&renderer, tex.get(), nullptr, &dst);
}

void CrossDaysGameRuntime::render(Kotonoha::RendererRef renderer, float) {
  SDL_SetRenderDrawBlendMode(&renderer, SDL_BLENDMODE_NONE);
  SDL_SetRenderDrawColor(&renderer, 0, 0, 0, 255);
  SDL_RenderClear(&renderer);

  if (screen_ == InteractiveScreen::BootLogo ||
      screen_ == InteractiveScreen::BootOpening) {
    RenderBoot(renderer);
  } else if (screen_ == InteractiveScreen::Playing) {
    RenderPlaying(renderer);
  } else if (surfaceResolver_) {
    const bool englishLabels = (uiCatalog_.Locale() != "ja");
    // Exact SystemMenu.dll MenuBase::Render (FUN_10005f10) translucent
    // SRCALPHA/INVSRCALPHA composition over the previous scene:
    //   - Overlays/Popups opened from Playing keep the paused scene behind them
    //   - Overlays/Popups opened from Title keep the Title screen behind them
    //   - Save/Load popups keep Save/Load behind them
    if (screen_ != InteractiveScreen::Title) {
      if (returnScreen_ == InteractiveScreen::Playing && scenePlayer_ &&
          scenePlayer_->IsLoaded()) {
        RenderPlaying(renderer);
      } else if (returnScreen_ == InteractiveScreen::Title) {
        CrossDaysTitleViewState tst;
        tst.backgroundAsset = titleBgAssetId_;
        tst.hoveredButton = -1;
        tst.englishLabels = englishLabels;
        const auto bgTitlePlan =
            CrossDaysUiRenderPlans::BuildTitlePlan(tst, uiCatalog_);
        surfaceResolver_->ExecutePlan(renderer, bgTitlePlan, activeRes_,
                                      englishLabels, uiFont_.get(),
                                      smallFont_.get(), 1.0f, headingFont_.get());
      }
      if (screen_ == InteractiveScreen::OverwriteConfirm ||
          screen_ == InteractiveScreen::LoadConfirm) {
        CrossDaysSaveLoadViewState slst;
        slst.isSaveMode = (screen_ == InteractiveScreen::OverwriteConfirm);
        slst.currentPage = saveLoadPage_;
        slst.hoveredCmapId = -1;
        slst.selectedSlotInPage = selectedSaveSlotInPage_;
        if (persistence_) {
          slst.slots = persistence_->ListSaveSlots(
              CrossDaysPersistence::kRetailMaxSaveSlots);
        }
        slst.englishLabels = englishLabels;
        const auto bgSl =
            CrossDaysUiRenderPlans::BuildSaveLoadPlan(slst, uiCatalog_);
        surfaceResolver_->ExecutePlan(renderer, bgSl, activeRes_, englishLabels,
                                      uiFont_.get(), smallFont_.get(), 1.0f,
                                      headingFont_.get());
      }
    }
    const auto plan = BuildCurrentScreenPlan();
    // Exact SystemMenu.dll MenuBase::Render (FUN_10005f10): once mounted after
    // BaseSheet SYSBASE.PNG unroll (or instant 0ms for in-menu Save/Load popups),
    // menus & popups render at full opacity (1.0f) — ZERO generic 200ms fade!
    surfaceResolver_->ExecutePlan(renderer, plan, activeRes_, englishLabels,
                                  uiFont_.get(), smallFont_.get(), 1.0f,
                                  headingFont_.get());
  }

  // A6-R7-P0.3: Original CrossDays.exe BaseSheet (System/SYSTEM/SYSBASE.PNG)
  // 500ms/750ms vertical top-down unroll & 500ms full-size fade-out overlay!
  RenderMenuBaseSheetOverlay(renderer);

  // A6-R6/A6-R7-P0.2: Exact CrossDays.exe FUN_00411540 / FUN_00414b20:342-355
  // full-window black overlay quad across all 3 stages:
  //   FadeOutToBlack (0->1), BlackHoldInit (1.0), FadeInFromBlack (1->0),
  //   and Title entrance fade-in from black (1->0).
  const float fullBlackAlpha = GameplayBlackOverlayAlpha();
  if (fullBlackAlpha > 0.001f) {
    const std::uint8_t a = static_cast<std::uint8_t>(
        std::clamp(std::lround(fullBlackAlpha * 255.0f), 0L, 255L));
    SDL_SetRenderDrawBlendMode(&renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(&renderer, 0, 0, 0, a);
    const SDL_FRect full{0.0f, 0.0f, 1280.0f, 720.0f};
    SDL_RenderFillRect(&renderer, &full);
  }

  // Strictly opt-in diagnostic overlay (--diagnostic-ui); ZERO output by default!
  RenderDiagnosticOverlay(renderer);
}

bool CrossDaysGameRuntime::SaveScreenshotBmp(
    const std::filesystem::path &outPath) {
  if (!engine_)
    return false;
  auto &renderer = engine_->GetRenderer();
  render(renderer, 1.0f);
  SDL_RenderPresent(&renderer);
  Kotonoha::SurfacePtr px(SDL_RenderReadPixels(&renderer, nullptr));
  if (!px)
    return false;
  std::error_code ec;
  if (outPath.has_parent_path())
    std::filesystem::create_directories(outPath.parent_path(), ec);
  return SDL_SaveBMP(px.get(), outPath.string().c_str());
}

bool CrossDaysGameRuntime::handleNewGameAction() {
  return TriggerCommand("title.new_game");
}
bool CrossDaysGameRuntime::handleAdvanceAction() {
#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  if (engine_ && (engine_->GetDebug().isVisible() || engine_->isAgentPaused()))
    return AdvanceDebugEvent();
#endif
  return TriggerCommand("bar.skip");
}
bool CrossDaysGameRuntime::handleBackAction() {
  // Generic Escape navigation must retain the authored Cross Days action.
  if (screen_ != InteractiveScreen::Playing || IsInputLockedByTransition()) return false;
  if (bridge_ && bridge_->IsReplayActive()) { ExitReplayToReplayMenu(); return true; }
  if ((choiceOverlay_.active && !choiceOverlay_.decided) ||
      (scenePlayer_ && scenePlayer_->NarrativeState().activeChoice.active))
    return TriggerCommand("choice.cancel");
  return TriggerCommand(menuBarOpen_ ? "bar.hide" : "bar.show");
}
bool CrossDaysGameRuntime::handleBacklogAction() {
  return TriggerCommand("bar.backlog");
}

std::string CrossDaysGameRuntime::debugNode() const {
  if (screen_ == InteractiveScreen::Playing && scenePlayer_ && scenePlayer_->IsLoaded() && bridge_)
    return bridge_->ActiveScene().sceneKey;
  return {};
}

std::string CrossDaysGameRuntime::debugNodeSelectionId() const {
  if (debugNode().empty() || !bridge_ ||
      bridge_->ActiveScene().nodeIndex == KOTONOHA_KTRF_NULL_INDEX)
    return {};
  return std::to_string(bridge_->ActiveScene().nodeIndex);
}

void CrossDaysGameRuntime::OnPointerOrFocusLeft() {
  hoveredCmapId_ = -1;
  hoveredBackLogRow_ = -1;
  menuBarHoveredButton_ = -1;
  if (menuBarOpen_ && menuBarOpenedByHover_) {
    menuBarOpen_ = false;
    menuBarOpenedByHover_ = false;
  }
}

SDL_AppResult DispatchCrossDaysPlatformEvent(CrossDaysGameRuntime &runtime,
                                             Kotonoha::Engine &engine,
                                             SDL_Event *event) {
  // A6-R8-P0.2: Intercept window close (X / Alt+F4 / WM_CLOSE ->
  // SDL_EVENT_WINDOW_CLOSE_REQUESTED / SDL_EVENT_QUIT) and Ctrl+Q strictly
  // BEFORE Kotonoha::Engine::Event() (which returns SDL_APP_SUCCESS on
  // SDL_EVENT_QUIT in lib/src/core/Engine.cpp:787) — ZERO edits to lib/!
  if (event != nullptr) {
    if (event->type == SDL_EVENT_WINDOW_MOUSE_LEAVE ||
        event->type == SDL_EVENT_WINDOW_FOCUS_LOST) {
      runtime.OnPointerOrFocusLeft();
    }
    if (event->type == SDL_EVENT_WINDOW_CLOSE_REQUESTED ||
        event->type == SDL_EVENT_QUIT) {
      (void)runtime.OnWindowCloseRequested();
      return runtime.RequestQuit() ? SDL_APP_SUCCESS : SDL_APP_CONTINUE;
    }
    if (event->type == SDL_EVENT_KEY_DOWN && !event->key.repeat) {
      const SDL_Keycode key = event->key.key;
      const bool altHeld = (event->key.mod & SDL_KMOD_ALT) != 0;
      const bool ctrlHeld = (event->key.mod & SDL_KMOD_CTRL) != 0;
      if ((altHeld && key == SDLK_F4) || (ctrlHeld && key == SDLK_Q)) {
        (void)runtime.OnWindowCloseRequested();
        return runtime.RequestQuit() ? SDL_APP_SUCCESS : SDL_APP_CONTINUE;
      }
    }
  }
  const auto res = engine.Event(event);
  if (runtime.RequestQuit())
    return SDL_APP_SUCCESS;
  return res;
}

} // namespace CrossDays
