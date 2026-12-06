#include <Kotonoha/core/SDLCallbackApp.hpp>

#include <CrossDays/CrossDaysDisplayOptionsPolicy.hpp>
#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysLauncher.hpp>
#include <Kotonoha/Filesystem/StoragePaths.hpp>
#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/media/PcmDiagnosticTap.hpp>

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <memory>
#include <string>

namespace {

void PrintUsage() {
  std::fputs(
      "Cross Days (Kotonoha v3 Port - DEV)\n"
      "Usage: CrossDays [options]\n"
      "  --launcher            Open the pre-game Cross Days Launcher (default on Windows)\n"
      "  --no-launcher         Skip the Launcher and start directly with saved/CLI settings\n"
      "  --packs <dir>         Directory containing the 21 untouched retail GPKs\n"
      "  --english-patch <dir> Optional read-only English patch dir/Ex01.gpk (Layer 2)\n"
      "  --documents <dir>     Isolated writable documents/Save directory\n"
      "  --config <dir>        Isolated Config.DAT + display-settings directory\n"
      "  --ktrf <file>         Path to cross-days.ktnroute\n"
      "  --styles <file>       Path to Cross Days styles.ass (REQ-004)\n"
      "  --translation <json>  Optional narrative JSON translation\n"
      "  --ui-lang <code|en>   UI locale (en, ja, es, pt-BR; default: en)\n"
      "  --resolution <WxH>    800x600 | 800x450 | 1024x576 | 1280x720\n"
      "  --skip-intro          Skip Boot Logo/OP straight to Title\n"
      "  --diagnostic-ui       Opt-in internal diagnostic overlay (OFF by default)\n"
#if defined(KOTONOHA_ENABLE_PCM_DIAGNOSTICS) && !defined(KOTONOHA_DISTRIBUTION_BUILD)
      "  --pcm-diag            Opt-in DEV-only pre-mix PCM diagnostic ring-tap (OFF by default)\n"
      "  --pcm-diag-out <json> Optional JSON summary output path when --pcm-diag is enabled\n"
#endif
      "  --renderer <name>     Select SDL renderer (e.g. opengl, direct3d11)\n"
      "  --forced-subtitles <dir>  Load external forced subtitle tracks\n"
      "  --asset-overlay <dir>  External asset overlay (Display Options art)\n"
      "  --software            Force SDL software renderer (implies --no-launcher)\n"
      "  --frames <N>          Exit cleanly after N rendered frames (implies --no-launcher)\n"
      "  --help                Show this help text\n",
      stdout);
}

CrossDays::ResolutionGrid ParseResolution(const std::string &s) {
  if (s == "800x600")
    return CrossDays::ResolutionGrid::Res800x600;
  if (s == "800x450")
    return CrossDays::ResolutionGrid::Res800x450;
  if (s == "1024x576")
    return CrossDays::ResolutionGrid::Res1024x576;
  return CrossDays::ResolutionGrid::Res1280x720;
}

struct Application {
  std::unique_ptr<CrossDays::CrossDaysLauncher> launcher;
  std::unique_ptr<CrossDays::CrossDaysGameRuntime> runtime;
  std::unique_ptr<Kotonoha::Engine> engine;

  CrossDays::CrossDaysLaunchConfig launchCfg;
  Kotonoha::EngineOptions engineOpts;
  long maxFrames = -1;
  bool headlessMode = false;
  bool pcmDiagActive = false;
  std::filesystem::path pcmDiagOutPath;

  void StartEngine() {
    if (launchCfg.packsDir.empty()) {
      throw std::runtime_error(
          "Cross Days retail 21 GPKs folder is not configured. Place your 21 "
          "retail GPKs in Packs\\ next to CrossDays.exe or select the folder "
          "in the Launcher.");
    }

    // Sanitize the isolated display profile before Engine construction so a
    // moved portable build updates its overlay path and never loads custom GLSL.
    (void)CrossDays::DisplayOptionsPolicy::SanitizeStartupSettingsFile(
        engineOpts.settingsPath, engineOpts.settings);

    if (launchCfg.pcmDiagnosticsEnabled) {
      if (Kotonoha::PcmDiagnosticTap::IsCompiledIn()) {
        Kotonoha::PcmDiagnosticTap::Enable();
        pcmDiagActive = true;
        pcmDiagOutPath = launchCfg.pcmDiagnosticsOutPath;
      } else {
        std::fprintf(stderr,
                     "[pcm-diag] requested via --pcm-diag, but PCM diagnostics "
                     "are compiled out in this build.\n");
      }
    }

    runtime = std::make_unique<CrossDays::CrossDaysGameRuntime>(launchCfg);
    engine = std::make_unique<Kotonoha::Engine>(*runtime, engineOpts);
  }

  ~Application() noexcept {
    launcher.reset();
    // Release runtime-owned SDL/FFmpeg/TTF handles BEFORE ~Engine() calls
    // SDL_DestroyRenderer / SDL_Quit!
    if (runtime) {
      try {
        runtime->Shutdown();
      } catch (const std::exception &error) {
        std::fprintf(stderr, "[CrossDays] runtime shutdown failed: %s\n",
                     error.what());
      } catch (...) {
        std::fprintf(stderr, "[CrossDays] runtime shutdown failed\n");
      }
    }
    engine.reset();
    runtime.reset();
    if (pcmDiagActive && Kotonoha::PcmDiagnosticTap::IsCompiledIn()) {
      Kotonoha::PcmDiagnosticTap::Disable();
      try {
        const auto snap =
            Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
        if (!pcmDiagOutPath.empty() &&
            !Kotonoha::PcmDiagnosticTap::WriteSummaryJson(pcmDiagOutPath,
                                                          snap)) {
          std::fprintf(stderr, "[pcm-diag] summary write failed\n");
        }
        std::fprintf(
            stdout,
            "[pcm-diag] attempts=%llu succeeded=%llu failed=%llu "
            "samples=%llu captured=%llu dropped=%llu "
            "contention=%llu contention_samples=%llu invalid=%llu\n",
            static_cast<unsigned long long>(snap.stats.totalAttempts),
            static_cast<unsigned long long>(snap.stats.totalSucceeded),
            static_cast<unsigned long long>(snap.stats.totalFailed),
            static_cast<unsigned long long>(snap.stats.totalSamplesSubmitted),
            static_cast<unsigned long long>(snap.stats.totalSamplesCaptured),
            static_cast<unsigned long long>(snap.stats.totalSamplesDropped),
            static_cast<unsigned long long>(
                snap.stats.contentionDroppedAttempts),
            static_cast<unsigned long long>(
                snap.stats.contentionDroppedSamples),
            static_cast<unsigned long long>(snap.stats.invalidInputAttempts));
        std::fflush(stdout);
      } catch (const std::exception &error) {
        std::fprintf(stderr, "[pcm-diag] summary capture failed: %s\n",
                     error.what());
      } catch (...) {
        std::fprintf(stderr, "[pcm-diag] summary capture failed\n");
      }
    }
  }
};

void ShowWindowsStartupError(const char *title, const char *message,
                             bool headless) {
#if defined(_WIN32) && !defined(__ANDROID__)
  if (!headless) {
    (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, message,
                                   nullptr);
  }
#else
  (void)title;
  (void)message;
  (void)headless;
#endif
}

} // namespace

struct CrossDaysPortCallbacks final {
  static SDL_AppResult init(void **state, int argc, char **argv);
  static SDL_AppResult event(void *state, SDL_Event *event);
  static SDL_AppResult iterate(void *state);
  static void quit(void *state, SDL_AppResult result);
};

SDL_AppResult CrossDaysPortCallbacks::init(void **appstate, int argc,
                                           char **argv) {
  *appstate = nullptr;
  KOTONOHA_SET_APP_METADATA("Cross Days (Kotonoha DEV)",
                            "org.kotonoha.crossdays");
  bool headless = false;
  try {
    CrossDays::CrossDaysLaunchConfig cfg;
    Kotonoha::EngineOptions engOpts;
    engOpts.persistSettings = false;
    engOpts.settings = CrossDays::CrossDaysLauncher::DefaultFirstRunSettings();
    long maxFrames = -1;
    bool cliUiLangSpecified = false;
    bool cliResolutionSpecified = false;
    bool cliLauncherExplicit = false;
#if defined(_WIN32) && !defined(__ANDROID__)
    bool useLauncher = true;
#else
    bool useLauncher = false;
#endif

    for (int i = 1; i < argc; ++i) {
      const std::string arg = argv[i];
      auto needNext = [&](const char *flag) -> std::string {
        if (i + 1 >= argc)
          throw std::runtime_error(std::string("Missing value for ") + flag);
        return argv[++i];
      };
      if (arg == "--help" || arg == "-h") {
        PrintUsage();
        return SDL_APP_SUCCESS;
      } else if (arg == "--launcher") {
        useLauncher = true;
        cliLauncherExplicit = true;
      } else if (arg == "--no-launcher") {
        useLauncher = false;
        cliLauncherExplicit = true;
      } else if (arg == "--packs") {
        cfg.packsDir = needNext("--packs");
      } else if (arg == "--english-patch") {
        cfg.englishPatchPath = needNext("--english-patch");
      } else if (arg == "--documents") {
        cfg.documentsDir = needNext("--documents");
      } else if (arg == "--config") {
        cfg.configDir = needNext("--config");
      } else if (arg == "--ktrf") {
        cfg.ktrfPath = needNext("--ktrf");
      } else if (arg == "--styles") {
        cfg.stylesAssPath = needNext("--styles");
      } else if (arg == "--translation") {
        cfg.translationJsonPath = needNext("--translation");
      } else if (arg == "--ui-lang") {
        cfg.uiLanguage = needNext("--ui-lang");
        cliUiLangSpecified = true;
      } else if (arg == "--resolution") {
        cfg.initialResolution = ParseResolution(needNext("--resolution"));
        cliResolutionSpecified = true;
      } else if (arg == "--skip-intro") {
        cfg.skipIntro = true;
      } else if (arg == "--diagnostic-ui") {
        cfg.diagnosticUiMode = true;
      } else if (arg == "--pcm-diag") {
        cfg.pcmDiagnosticsEnabled = true;
      } else if (arg == "--pcm-diag-out") {
        const auto outputPath = needNext("--pcm-diag-out");
        if (outputPath.empty())
          throw std::runtime_error("--pcm-diag-out requires a non-empty path");
        cfg.pcmDiagnosticsOutPath = outputPath;
      } else if (arg == "--renderer") {
        engOpts.rendererOverride = needNext("--renderer");
      } else if (arg == "--forced-subtitles") {
        engOpts.forcedSubtitlesPath = needNext("--forced-subtitles");
      } else if (arg == "--asset-overlay") {
        engOpts.assetOverlayPath = needNext("--asset-overlay");
        engOpts.assetOverlaySpecified = true;
      } else if (arg == "--software") {
        engOpts.rendererOverride = "software";
        cfg.headlessSmoke = true;
        headless = true;
      } else if (arg == "--frames") {
        maxFrames = std::atol(needNext("--frames").c_str());
      }
    }

    // Bounded headless/automated runs skip the pre-game launcher automatically.
    if (!cliLauncherExplicit &&
        (maxFrames > 0 || cfg.headlessSmoke || cfg.pcmDiagnosticsEnabled)) {
      useLauncher = false;
    }
    if (maxFrames > 0)
      headless = true;
    if (const char *vid = std::getenv("SDL_VIDEODRIVER");
        vid && std::string(vid) == "dummy") {
      headless = true;
      if (!cliLauncherExplicit)
        useLauncher = false;
    }

    // Discover portable School Days-style folder layout beside CrossDays.exe.
    std::filesystem::path exeDir;
    if (const char *base = SDL_GetBasePath())
      exeDir = std::filesystem::path(base);
    const auto portable =
        CrossDays::CrossDaysLauncher::DiscoverPortableLayout(exeDir);

    if (cfg.stylesAssPath.empty() && !portable.stylesAssPath.empty())
      cfg.stylesAssPath = portable.stylesAssPath;
    if (cfg.stylesAssPath.empty()) {
      cfg.stylesAssPath = std::filesystem::path(CROSS_DAYS_SOURCE_DIR) /
                          "game-assets" / "styles.ass";
    }
    engOpts.subtitleStylePath = cfg.stylesAssPath.string();

    if (cfg.ktrfPath.empty() && !portable.ktrfPath.empty())
      cfg.ktrfPath = portable.ktrfPath;

    if (!engOpts.assetOverlaySpecified && !portable.overlayDir.empty()) {
      engOpts.assetOverlayPath = portable.overlayDir.string();
      engOpts.assetOverlaySpecified = true;
    }

    if (cfg.englishPatchPath.empty() && !portable.englishPatchPath.empty())
      cfg.englishPatchPath = portable.englishPatchPath;

    // Portable storage beside executable (Config/ and Save/) when running as a
    // standalone portable folder and --config / --documents were not passed.
    if (cfg.documentsDir.empty() && portable.isPortableBuild)
      cfg.documentsDir = portable.documentsDir;
    if (cfg.configDir.empty() && portable.isPortableBuild)
      cfg.configDir = portable.configDir;

    const auto displaySettingsDir =
        cfg.configDir.empty()
            ? (Kotonoha::documentsDirectory("org.kotonoha.crossdays") /
               "config")
            : cfg.configDir;
    std::filesystem::create_directories(displaySettingsDir);
    engOpts.settingsPath =
        (displaySettingsDir / "kotonoha-display-settings.json").string();
    engOpts.persistSettings = false;

    if (engOpts.assetOverlaySpecified) {
      engOpts.settings.assetOverlayPath = engOpts.assetOverlayPath;
      engOpts.settings.assetOverlayName = "cross-days-display-options";
      engOpts.settings.assetOverlays[engOpts.settings.assetOverlayName] =
          engOpts.assetOverlayPath;
    }

    // Remembered packs folder (dir.txt) and UI language (ui-lang.txt).
    if (cfg.packsDir.empty()) {
      const auto remembered =
          CrossDays::CrossDaysLauncher::ReadRememberedPacksDir(
              displaySettingsDir);
      if (!remembered.empty()) {
        const auto resolved =
            CrossDays::CrossDaysLauncher::ResolveRetailPacksDir(remembered);
        if (!resolved.empty())
          cfg.packsDir = resolved;
      }
    } else {
      const auto resolved =
          CrossDays::CrossDaysLauncher::ResolveRetailPacksDir(cfg.packsDir);
      if (!resolved.empty())
        cfg.packsDir = resolved;
    }
    if (cfg.packsDir.empty() && !portable.packsDir.empty())
      cfg.packsDir = portable.packsDir;

    if (!cliUiLangSpecified) {
      const std::string savedLang =
          CrossDays::CrossDaysLauncher::ReadRememberedUiLanguage(
              displaySettingsDir);
      if (!savedLang.empty())
        cfg.uiLanguage = savedLang;
    }

    if ((!cfg.pcmDiagnosticsOutPath.empty() || cfg.pcmDiagnosticsEnabled) &&
        !Kotonoha::PcmDiagnosticTap::IsCompiledIn())
      throw std::runtime_error("PCM diagnostics are not compiled into this build");
    if (!cfg.pcmDiagnosticsOutPath.empty() && !cfg.pcmDiagnosticsEnabled)
      throw std::runtime_error("--pcm-diag-out requires --pcm-diag");

    auto app = std::make_unique<Application>();
    app->launchCfg = std::move(cfg);
    app->engineOpts = std::move(engOpts);
    app->maxFrames = maxFrames;
    app->headlessMode = headless;

    if (useLauncher) {
      const auto docsRoot =
          app->launchCfg.documentsDir.empty()
              ? (Kotonoha::documentsDirectory("org.kotonoha.crossdays") /
                 "documents")
              : app->launchCfg.documentsDir;
      app->launcher = std::make_unique<CrossDays::CrossDaysLauncher>(
          portable, docsRoot, displaySettingsDir, app->engineOpts.settingsPath,
          app->launchCfg.packsDir, app->launchCfg.englishPatchPath,
          app->launchCfg.ktrfPath, app->launchCfg.uiLanguage,
          app->engineOpts.settings);
      app->launcher->Open();
    } else {
      // If no CLI resolution was forced, honor saved Config.DAT style if any.
      (void)cliResolutionSpecified;
      app->StartEngine();
    }

    *appstate = app.release();
    return SDL_APP_CONTINUE;
  } catch (const std::exception &ex) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Cross Days initialization failed: %s", ex.what());
    std::fprintf(stderr, "Cross Days initialization failed: %s\n", ex.what());
    ShowWindowsStartupError("Cross Days initialization failed", ex.what(),
                            headless);
    return SDL_APP_FAILURE;
  } catch (...) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Cross Days initialization failed with an unknown exception");
    std::fprintf(stderr,
                 "Cross Days initialization failed with an unknown exception\n");
    ShowWindowsStartupError("Cross Days initialization failed",
                            "Unknown initialization error.", headless);
    return SDL_APP_FAILURE;
  }
}

SDL_AppResult CrossDaysPortCallbacks::event(void *appstate, SDL_Event *event) {
  try {
    auto *app = static_cast<Application *>(appstate);
    if (!app)
      return SDL_APP_FAILURE;
    if (app->launcher)
      return app->launcher->Event(*event);
    return CrossDays::DispatchCrossDaysPlatformEvent(*app->runtime,
                                                     *app->engine, event);
  } catch (const std::exception &ex) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Cross Days event error: %s",
                 ex.what());
    return SDL_APP_FAILURE;
  } catch (...) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Cross Days event failed with an unknown exception");
    return SDL_APP_FAILURE;
  }
}

SDL_AppResult CrossDaysPortCallbacks::iterate(void *appstate) {
  auto *app = static_cast<Application *>(appstate);
  if (!app)
    return SDL_APP_FAILURE;
  try {
    if (app->launcher) {
      app->launcher->Iterate();
      if (app->launcher->GetState() == CrossDays::CrossDaysLauncher::State::Quit)
        return SDL_APP_SUCCESS;
      if (app->launcher->GetState() ==
          CrossDays::CrossDaysLauncher::State::Launch) {
        const auto chosen = app->launcher->BuildLaunchResult();
        app->launchCfg.packsDir = chosen.packsDir;
        if (!chosen.englishPatchPath.empty())
          app->launchCfg.englishPatchPath = chosen.englishPatchPath;
        if (!chosen.ktrfPath.empty())
          app->launchCfg.ktrfPath = chosen.ktrfPath;
        app->launchCfg.uiLanguage = chosen.uiLanguage;
        app->launchCfg.initialResolution = chosen.initialResolution;
        app->engineOpts.settings = chosen.engineSettings;
        // Close Launcher completely (window + renderer + ImGui context + audio)
        // BEFORE Kotonoha::Engine creates the live game window!
        app->launcher.reset();
        app->StartEngine();
      }
      return SDL_APP_CONTINUE;
    }

    if (app->runtime->RequestQuit())
      return SDL_APP_SUCCESS;
    const auto res = app->engine->Iterate();
    if (app->runtime->RequestQuit())
      return SDL_APP_SUCCESS;
    if (app->maxFrames > 0 && --app->maxFrames == 0)
      return SDL_APP_SUCCESS;
    return res;
  } catch (const std::exception &ex) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Cross Days frame error: %s",
                 ex.what());
    std::fprintf(stderr, "Cross Days frame error: %s\n", ex.what());
    ShowWindowsStartupError("Cross Days could not start", ex.what(),
                            app->headlessMode);
    return SDL_APP_FAILURE;
  } catch (...) {
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                 "Cross Days frame failed with an unknown exception");
    return SDL_APP_FAILURE;
  }
}

void CrossDaysPortCallbacks::quit(void *appstate, SDL_AppResult) {
  delete static_cast<Application *>(appstate);
}

KOTONOHA_SDL_CALLBACK_APP(CrossDaysPortCallbacks)
