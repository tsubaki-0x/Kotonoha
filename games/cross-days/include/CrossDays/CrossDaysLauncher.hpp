#pragma once

#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysUiModels.hpp>
#include <Kotonoha/core/SDL.hpp>
#include <Kotonoha/core/Settings.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct ImGuiContext;

namespace Kotonoha {
class MediaPlayer;
}

namespace CrossDays {

// Portable directory layout resolved beside CrossDays.exe (mirroring the
// School Days HQ compiled Windows folder convention, adapted for Cross Days).
struct CrossDaysPortableLayout {
  bool isPortableBuild = false;
  std::filesystem::path exeDir;
  std::filesystem::path overlayDir;       // <exe>/overlay or <exe>/game-assets/display-options
  std::filesystem::path englishPatchPath; // <exe>/overlay/Ex01.gpk (or sibling/patch dir)
  std::filesystem::path ktrfPath;         // <exe>/game-assets/cross-days.ktnroute
  std::filesystem::path stylesAssPath;    // <exe>/game-assets/styles.ass
  std::filesystem::path packsDir;         // <exe>/Packs (when 21 retail GPKs exist)
  std::filesystem::path documentsDir;     // <exe> (Save/ sits directly under documentsDir)
  std::filesystem::path configDir;        // <exe>/Config
};

// Self-contained pre-game Launcher for Cross Days (SDL3 + own ImGuiContext,
// destroyed completely before Kotonoha::Engine starts so there is zero
// cross-DLL ImGui state sharing and zero edits to lib/).
class CrossDaysLauncher final {
public:
  enum class State { Running, Launch, Quit };

  struct Result {
    std::filesystem::path packsDir;
    std::filesystem::path englishPatchPath;
    std::filesystem::path ktrfPath;
    std::string uiLanguage = "en";
    Kotonoha::EngineSettings engineSettings;
    ResolutionGrid initialResolution = ResolutionGrid::Res1280x720;
  };

  // Windows first-run defaults matching School Days HQ (OpenGL unlocks MPV +
  // built-in Anime4K/ArtCNN shader presets out of the box).
  static Kotonoha::EngineSettings DefaultFirstRunSettings();

  // Inspect executableDir for portable School Days-style layout:
  //   overlay/ (Display Options + optional integrated Ex01.gpk)
  //   game-assets/ (cross-days.ktnroute, styles.ass)
  //   Packs/ (user-supplied 21 retail GPKs)
  //   Config/ and Save/
  static CrossDaysPortableLayout
  DiscoverPortableLayout(const std::filesystem::path &executableDir);

  // Validates a user-selected directory (accepts either the Packs folder
  // directly or a parent folder containing a Packs/ subdirectory) against the
  // canonical 21 retail Cross Days GPK filenames. Returns the resolved Packs
  // path if valid, or empty path otherwise.
  static std::filesystem::path
  ResolveRetailPacksDir(const std::filesystem::path &candidate,
                        std::string *infoOut = nullptr);

  static std::filesystem::path
  ReadRememberedPacksDir(const std::filesystem::path &configDir);
  static bool WriteRememberedPacksDir(const std::filesystem::path &configDir,
                                      const std::filesystem::path &packsDir);

  static std::string
  ReadRememberedUiLanguage(const std::filesystem::path &configDir);
  static bool WriteRememberedUiLanguage(const std::filesystem::path &configDir,
                                        const std::string &uiLanguage);

  static bool ReadLauncherMusicEnabled(const std::filesystem::path &configDir);
  static bool WriteLauncherMusicEnabled(const std::filesystem::path &configDir,
                                        bool enabled);

  CrossDaysLauncher(CrossDaysPortableLayout layout,
                    std::filesystem::path documentsDir,
                    std::filesystem::path configDir,
                    std::filesystem::path settingsPath,
                    std::filesystem::path initialPacksDir,
                    std::filesystem::path initialEnglishPatchPath,
                    std::filesystem::path initialKtrfPath,
                    std::string initialUiLanguage,
                    Kotonoha::EngineSettings initialSettings);
  ~CrossDaysLauncher();

  CrossDaysLauncher(const CrossDaysLauncher &) = delete;
  CrossDaysLauncher &operator=(const CrossDaysLauncher &) = delete;

  void Open();
  void Close();
  bool IsOpen() const noexcept { return window_ != nullptr; }

  SDL_AppResult Event(const SDL_Event &ev);
  SDL_AppResult Iterate();

  State GetState() const noexcept { return state_; }
  Result BuildLaunchResult() const;

  // Programmatic helpers (also used by unit tests).
  void SetPacksDir(const std::filesystem::path &dir);
  bool PacksValid() const noexcept { return packsValid_; }
  const std::string &PacksInfo() const noexcept { return packsInfo_; }
  Kotonoha::EngineSettings &SettingsDraft() noexcept { return settings_; }
  const Kotonoha::EngineSettings &SettingsDraft() const noexcept {
    return settings_;
  }
  CrossDaysUiOptionsState &RetailOptionsDraft() noexcept {
    return retailOptions_;
  }
  bool ApplyAndPersist(std::string *errorOut = nullptr);

private:
  enum class Screen { Main, Options };
  struct DialogState {
    std::mutex mutex;
    bool finished = false;
    bool isFolder = true;
    std::string chosenPath;
    std::function<void(const std::string &)> callback;
  };
  struct OptionsSnapshot {
    Kotonoha::EngineSettings settings;
    CrossDaysUiOptionsState retailOptions;
    bool autoMode = false;
    std::string uiLanguage;
    std::filesystem::path packsDir;
    std::filesystem::path ktrfPath;
  };

  static void SDLCALL OnDialogFinished(void *userdata,
                                       const char *const *filelist,
                                       int filter);

  void RefreshPacksValidation();
  void RefreshEnglishPatchDiscovery();
  void LoadRetailConfig();
  bool SaveRetailConfig(std::string *errorOut);
  void SeedFirstRunDisplayIfNeeded();
  void LoadLauncherArtwork();
  void UpdateTitleMusic();
  void ToggleMusic();
  void OpenOptions(bool focusGameFilesTab = false);
  void CancelOptions();
  void ResetOptionsDraft();
  void RequestLaunch();
  void SetStatus(std::string message, bool isError);
  void OpenFolderDialog(const std::string &initial,
                        std::function<void(const std::string &)> onChosen);
  void OpenFileDialog(const std::string &initial,
                      std::function<void(const std::string &)> onChosen);

  void ApplyCrossDaysTheme();
  void DrawMainScreen();
  void DrawOptionsScreen();
  void DrawDisplayTab();
  void DrawGraphicsTab();
  void DrawAudioGeneralTab();
  void DrawGameFilesTab();

  CrossDaysPortableLayout layout_;
  std::filesystem::path documentsDir_;
  std::filesystem::path configDir_;
  std::filesystem::path settingsPath_;

  std::filesystem::path packsDir_;
  std::string packsInput_;
  bool packsValid_ = false;
  std::string packsInfo_;

  std::filesystem::path explicitEnglishPatch_;
  std::filesystem::path resolvedEnglishPatch_;
  bool englishPatchValid_ = false;

  std::filesystem::path ktrfPath_;
  std::string ktrfInput_;
  bool ktrfValid_ = false;

  std::string uiLanguage_ = "en";
  Kotonoha::EngineSettings settings_;
  Kotonoha::EngineSettings defaults_;
  bool initialDisplayPending_ = false;

  CrossDaysUiOptionsState retailOptions_;
  bool retailAutoMode_ = false;
  bool retailConfigLoaded_ = false;

  Screen screen_ = Screen::Main;
  bool selectGameFilesTab_ = false;
  std::optional<OptionsSnapshot> optionsSnapshot_;

  State state_ = State::Running;
  std::string status_;
  bool statusError_ = false;
  std::uint64_t statusShownAtMs_ = 0u;

  Kotonoha::WindowPtr window_;
  Kotonoha::RendererPtr renderer_;
  ImGuiContext *imguiContext_ = nullptr;
  bool videoInit_ = false;
  bool audioInit_ = false;

  Kotonoha::TexturePtr heroTexture_;
  std::filesystem::path heroLoadedFrom_;
  bool heroAttempted_ = false;

  bool musicEnabled_ = true;
  bool musicAttempted_ = false;
  std::filesystem::path musicLoadedFrom_;
  std::vector<std::uint8_t> musicBytes_;
  std::unique_ptr<Kotonoha::MediaPlayer> musicPlayer_;

  std::shared_ptr<DialogState> activeDialog_;
};

} // namespace CrossDays
