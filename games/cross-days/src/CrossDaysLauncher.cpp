#include <CrossDays/CrossDaysLauncher.hpp>

#include <CrossDays/CrossDaysAssetProvider.hpp>
#include <CrossDays/CrossDaysDisplayOptionsPolicy.hpp>
#include <CrossDays/CrossDaysEnglishPatchLayer.hpp>
#include <CrossDays/CrossDaysGpkCatalog.hpp>
#include <Kotonoha/components/DisplayModeCatalog.hpp>
#include <Kotonoha/media/MediaDecoder.hpp>
#include <Kotonoha/media/MediaPlayer.hpp>

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <sstream>

namespace CrossDays {
namespace {
namespace fs = std::filesystem;

constexpr const char *kLauncherMusicId = "cross-days-launcher-bgm";
constexpr std::uint64_t kStatusNoticeMs = 5000u;

class InMemoryMusicProvider final : public Kotonoha::AssetProvider {
public:
  explicit InMemoryMusicProvider(const std::vector<std::uint8_t> &bytes)
      : bytes_(bytes) {}

  std::string name() const override { return "Cross Days Launcher BGM"; }
  bool containsAsset(const std::string &id) const override {
    return id == kLauncherMusicId;
  }
  std::vector<std::uint8_t> readAsset(const std::string &id) const override {
    if (!containsAsset(id))
      throw std::runtime_error("Unknown launcher music resource");
    return bytes_;
  }

private:
  const std::vector<std::uint8_t> &bytes_;
};

std::string ToLowerAscii(std::string_view s) {
  std::string out(s);
  for (char &c : out) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

std::string TrimAscii(std::string s) {
  while (!s.empty() &&
         (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' ||
          s.back() == '\t')) {
    s.pop_back();
  }
  std::size_t first = 0;
  while (first < s.size() &&
         (s[first] == ' ' || s[first] == '\t' || s[first] == '\r' ||
          s[first] == '\n')) {
    ++first;
  }
  if (first > 0)
    s.erase(0, first);
  return s;
}

bool HasRetailPacksInDir(const fs::path &dir, std::size_t *foundOut,
                         std::string *firstMissingOut) {
  std::error_code ec;
  if (dir.empty() || !fs::is_directory(dir, ec) || ec) {
    if (foundOut)
      *foundOut = 0u;
    if (firstMissingOut)
      *firstMissingOut = "directory does not exist";
    return false;
  }

  std::vector<std::string> lowerFiles;
  for (const auto &entry : fs::directory_iterator(dir, ec)) {
    if (ec)
      break;
    if (!entry.is_regular_file(ec) || ec)
      continue;
    lowerFiles.push_back(ToLowerAscii(entry.path().filename().string()));
  }

  std::size_t found = 0u;
  std::string firstMissing;
  const auto &required = CrossDaysGpkCatalog::RetailPacks();
  for (const auto &pack : required) {
    const std::string target = ToLowerAscii(pack.filename);
    const bool present =
        std::find(lowerFiles.begin(), lowerFiles.end(), target) !=
        lowerFiles.end();
    if (present) {
      ++found;
    } else if (firstMissing.empty()) {
      firstMissing = pack.filename;
    }
  }
  if (foundOut)
    *foundOut = found;
  if (firstMissingOut)
    *firstMissingOut = firstMissing;
  return found == required.size();
}

bool WriteTextAtomic(const fs::path &path, const std::string &text) {
  if (path.empty())
    return false;
  std::vector<std::uint8_t> bytes(text.begin(), text.end());
  std::string err;
  return CrossDaysPersistence::WriteFileBytesAtomic(path, bytes, &err);
}

std::string ReadSmallTextLine(const fs::path &path) {
  std::error_code ec;
  if (path.empty() || !fs::is_regular_file(path, ec) || ec)
    return {};
  if (fs::file_size(path, ec) > 8192u || ec)
    return {};
  std::size_t size = 0;
  Kotonoha::SDLMemoryPtr<char> data(
      static_cast<char *>(SDL_LoadFile(path.string().c_str(), &size)));
  if (!data || size == 0)
    return {};
  std::string content(data.get(), size);
  const auto newline = content.find_first_of("\r\n");
  if (newline != std::string::npos)
    content.resize(newline);
  return TrimAscii(content);
}

std::string ResolveLauncherFontPath(const fs::path &exeDir) {
  std::error_code ec;
  auto usableFont = [&](const fs::path &p) -> bool {
    if (p.empty() || !fs::is_regular_file(p, ec) || ec)
      return false;
    // Reject the tiny 1.2 KB stub NotoSansJP-Regular.ttf shipped in engine tree.
    return fs::file_size(p, ec) >= 65536u && !ec;
  };
  if (!exeDir.empty()) {
    for (const auto &cand : {exeDir / "assets" / "fonts" / "NotoSansJP-Regular.ttf",
                             exeDir / "assets" / "fonts" / "NotoSansCJK-Regular.ttc"}) {
      if (usableFont(cand))
        return cand.string();
    }
  }
#if defined(_WIN32)
  for (const char *winFont : {
           "C:\\Windows\\Fonts\\YuGothM.ttc",
           "C:\\Windows\\Fonts\\meiryo.ttc",
           "C:\\Windows\\Fonts\\msgothic.ttc",
           "C:\\Windows\\Fonts\\segoeui.ttf",
       }) {
    if (usableFont(winFont))
      return winFont;
  }
#endif
  return {};
}

const char *UiLanguageDisplayName(const std::string &code) {
  if (code == "ja")
    return "Japanese (Original Layer 1)";
  if (code == "pt-BR")
    return "Portugues (Brasil) + EN Patch";
  if (code == "es")
    return "Espanol + EN Patch";
  return "English (Integrated Ex01.gpk)";
}

} // namespace

// ---------------------------------------------------------------------------
// Static portable layout & persistence helpers
// ---------------------------------------------------------------------------

Kotonoha::EngineSettings CrossDaysLauncher::DefaultFirstRunSettings() {
  Kotonoha::EngineSettings defaults;
#if defined(_WIN32) && !defined(__ANDROID__)
  // Mirror School Days HQ Windows default: OpenGL unlocks MPV + built-in
  // Anime4K / ArtCNN shader presets out of the box.
  defaults.renderer = "opengl";
  defaults.mode = Kotonoha::WindowMode::Borderless;
  defaults.vsync = true;
  defaults.resizable = true;
  defaults.upscaling.backend = Kotonoha::UpscaleBackend::Auto;
  defaults.upscaling.preset = Kotonoha::UpscalePreset::ArtCNN;
  defaults.upscaling.factor = 1.5f;
#endif
  return defaults;
}

CrossDaysPortableLayout
CrossDaysLauncher::DiscoverPortableLayout(const fs::path &executableDir) {
  CrossDaysPortableLayout out;
  out.exeDir = executableDir;
  if (executableDir.empty())
    return out;

  std::error_code ec;
  const fs::path overlayDir = executableDir / "overlay";
  const fs::path legacyDisplayOverlay =
      executableDir / "game-assets" / "display-options";
  const fs::path ktrfInGameAssets =
      executableDir / "game-assets" / "cross-days.ktnroute";
  const fs::path ktrfRoot = executableDir / "cross-days.ktnroute";
  const fs::path stylesInGameAssets =
      executableDir / "game-assets" / "styles.ass";
  const fs::path stylesRoot = executableDir / "styles.ass";

  if (fs::is_directory(overlayDir / "System" / "OPTION", ec) && !ec) {
    out.overlayDir = overlayDir;
  } else if (fs::is_directory(legacyDisplayOverlay, ec) && !ec) {
    out.overlayDir = legacyDisplayOverlay;
  }

  if (fs::is_regular_file(ktrfInGameAssets, ec) && !ec)
    out.ktrfPath = ktrfInGameAssets;
  else if (fs::is_regular_file(ktrfRoot, ec) && !ec)
    out.ktrfPath = ktrfRoot;

  if (fs::is_regular_file(stylesInGameAssets, ec) && !ec)
    out.stylesAssPath = stylesInGameAssets;
  else if (fs::is_regular_file(stylesRoot, ec) && !ec)
    out.stylesAssPath = stylesRoot;

  // Integrated English UI patch (Ex01.gpk) beside executable (overlay/ first).
  out.englishPatchPath =
      CrossDaysEnglishPatchLayer::DiscoverPatchPath({}, executableDir);

  // Portable Packs/ beside CrossDays.exe (if user placed the 21 GPKs there).
  out.packsDir = ResolveRetailPacksDir(executableDir);

  // Treat as portable distribution folder when canonical School Days-style
  // overlay/ or game-assets/cross-days.ktnroute sits beside CrossDays.exe.
  out.isPortableBuild =
      !out.ktrfPath.empty() ||
      (fs::is_directory(overlayDir, ec) && !ec);
  if (out.isPortableBuild) {
    out.documentsDir = executableDir;
    out.configDir = executableDir / "Config";
  }
  return out;
}

fs::path CrossDaysLauncher::ResolveRetailPacksDir(const fs::path &candidate,
                                                  std::string *infoOut) {
  if (candidate.empty()) {
    if (infoOut)
      *infoOut = "No retail Packs folder selected yet.";
    return {};
  }

  std::size_t foundDirect = 0u;
  std::string missingDirect;
  if (HasRetailPacksInDir(candidate, &foundDirect, &missingDirect)) {
    if (infoOut)
      *infoOut = "Valid Cross Days retail Packs folder (21/21 GPKs verified).";
    return candidate;
  }

  const fs::path childPacks = candidate / "Packs";
  std::size_t foundChild = 0u;
  std::string missingChild;
  if (HasRetailPacksInDir(childPacks, &foundChild, &missingChild)) {
    if (infoOut)
      *infoOut = "Valid Cross Days retail folder (Packs\\ — 21/21 GPKs verified).";
    return childPacks;
  }

  if (infoOut) {
    const std::size_t bestFound = std::max(foundDirect, foundChild);
    const std::string &bestMissing =
        (foundChild > foundDirect) ? missingChild : missingDirect;
    if (bestFound == 0u) {
      *infoOut = "Retail 21 GPKs not found in selected folder (expected BGM.GPK, "
                 "System.GPK, Script.GPK, etc.).";
    } else {
      *infoOut = "Incomplete retail Packs folder: " +
                 std::to_string(bestFound) + "/21 GPKs found (missing " +
                 bestMissing + ").";
    }
  }
  return {};
}

fs::path CrossDaysLauncher::ReadRememberedPacksDir(const fs::path &configDir) {
  const std::string line = ReadSmallTextLine(configDir / "dir.txt");
  if (line.empty())
    return {};
  fs::path p(line);
  if (p.is_relative() && !configDir.empty())
    p = (configDir / p).lexically_normal();
  return p;
}

bool CrossDaysLauncher::WriteRememberedPacksDir(const fs::path &configDir,
                                                const fs::path &packsDir) {
  if (configDir.empty() || packsDir.empty())
    return false;
  return WriteTextAtomic(configDir / "dir.txt", packsDir.string() + "\n");
}

std::string
CrossDaysLauncher::ReadRememberedUiLanguage(const fs::path &configDir) {
  const std::string line = ReadSmallTextLine(configDir / "ui-lang.txt");
  if (line == "en" || line == "ja" || line == "pt-BR" || line == "es")
    return line;
  return {};
}

bool CrossDaysLauncher::WriteRememberedUiLanguage(
    const fs::path &configDir, const std::string &uiLanguage) {
  if (configDir.empty() || uiLanguage.empty())
    return false;
  return WriteTextAtomic(configDir / "ui-lang.txt", uiLanguage + "\n");
}

bool CrossDaysLauncher::ReadLauncherMusicEnabled(const fs::path &configDir) {
  const std::string line = ReadSmallTextLine(configDir / "launcher-music.txt");
  return line != "off";
}

bool CrossDaysLauncher::WriteLauncherMusicEnabled(const fs::path &configDir,
                                                  bool enabled) {
  if (configDir.empty())
    return false;
  return WriteTextAtomic(configDir / "launcher-music.txt",
                         enabled ? "on\n" : "off\n");
}

// ---------------------------------------------------------------------------
// CrossDaysLauncher instance
// ---------------------------------------------------------------------------

CrossDaysLauncher::CrossDaysLauncher(
    CrossDaysPortableLayout layout, fs::path documentsDir, fs::path configDir,
    fs::path settingsPath, fs::path initialPacksDir,
    fs::path initialEnglishPatchPath, fs::path initialKtrfPath,
    std::string initialUiLanguage, Kotonoha::EngineSettings initialSettings)
    : layout_(std::move(layout)), documentsDir_(std::move(documentsDir)),
      configDir_(std::move(configDir)), settingsPath_(std::move(settingsPath)),
      explicitEnglishPatch_(std::move(initialEnglishPatchPath)),
      ktrfPath_(std::move(initialKtrfPath)),
      uiLanguage_(initialUiLanguage.empty() ? "en"
                                            : std::move(initialUiLanguage)),
      settings_(std::move(initialSettings)),
      defaults_(DefaultFirstRunSettings()) {
  if (!layout_.overlayDir.empty()) {
    defaults_.assetOverlayPath = layout_.overlayDir.string();
    defaults_.assetOverlayName = "cross-days-display-options";
    defaults_.assetOverlays[defaults_.assetOverlayName] =
        defaults_.assetOverlayPath;
  }

  std::error_code ec;
  const bool hasSavedProfile =
      !settingsPath_.empty() && fs::is_regular_file(settingsPath_, ec) && !ec;
  if (hasSavedProfile) {
    try {
      settings_ =
          Kotonoha::EngineSettings::load(settingsPath_.string(), settings_);
      settings_.upscaling.shaderFiles.clear();
    } catch (const std::exception &ex) {
      SetStatus(std::string("Invalid display profile, using defaults: ") +
                    ex.what(),
                true);
    }
  } else {
    initialDisplayPending_ = true;
  }

  musicEnabled_ = ReadLauncherMusicEnabled(configDir_);
  if (initialPacksDir.empty()) {
    initialPacksDir = ReadRememberedPacksDir(configDir_);
  }
  if (initialPacksDir.empty() && !layout_.packsDir.empty()) {
    initialPacksDir = layout_.packsDir;
  }
  SetPacksDir(initialPacksDir);

  if (ktrfPath_.empty() && !layout_.ktrfPath.empty())
    ktrfPath_ = layout_.ktrfPath;
  ktrfInput_ = ktrfPath_.string();
  ktrfValid_ = !ktrfPath_.empty() && fs::is_regular_file(ktrfPath_, ec) && !ec;

  LoadRetailConfig();
}

CrossDaysLauncher::~CrossDaysLauncher() { Close(); }

void CrossDaysLauncher::SetPacksDir(const fs::path &dir) {
  packsInput_ = dir.string();
  std::string info;
  const fs::path resolved = ResolveRetailPacksDir(dir, &info);
  packsValid_ = !resolved.empty();
  packsDir_ = packsValid_ ? resolved : dir;
  packsInfo_ = std::move(info);
  RefreshEnglishPatchDiscovery();
  if (packsValid_ && heroLoadedFrom_ != packsDir_) {
    heroAttempted_ = false;
  }
  if (packsValid_ && musicLoadedFrom_ != packsDir_) {
    musicAttempted_ = false;
  }
}

void CrossDaysLauncher::RefreshPacksValidation() {
  SetPacksDir(fs::path(packsInput_));
}

void CrossDaysLauncher::RefreshEnglishPatchDiscovery() {
  if (!explicitEnglishPatch_.empty()) {
    resolvedEnglishPatch_ = explicitEnglishPatch_;
  } else {
    resolvedEnglishPatch_ = CrossDaysEnglishPatchLayer::DiscoverPatchPath(
        packsValid_ ? packsDir_ : fs::path{}, layout_.exeDir);
  }
  std::error_code ec;
  englishPatchValid_ =
      !resolvedEnglishPatch_.empty() && fs::exists(resolvedEnglishPatch_, ec) &&
      !ec;
}

void CrossDaysLauncher::LoadRetailConfig() {
  retailOptions_ = CrossDaysUiOptionsState{};
  retailAutoMode_ = false;
  retailConfigLoaded_ = false;
  if (configDir_.empty())
    return;
  CrossDaysPersistence persistence(documentsDir_, configDir_);
  CrossDaysConfigData cfg;
  bool existed = false;
  std::string err;
  if (persistence.LoadConfigDat(&cfg, &existed, &err) && existed) {
    retailOptions_ = CrossDaysUiModels::ConfigDatToOptions(cfg, &retailAutoMode_);
    retailConfigLoaded_ = true;
  }
}

bool CrossDaysLauncher::SaveRetailConfig(std::string *errorOut) {
  if (configDir_.empty())
    return true;
  std::error_code ec;
  fs::create_directories(configDir_, ec);
  CrossDaysPersistence persistence(documentsDir_, configDir_);
  const bool fullscreenFlag = settings_.mode != Kotonoha::WindowMode::Windowed;
  retailOptions_.fullscreen = fullscreenFlag;
  const auto cfg =
      CrossDaysUiModels::OptionsToConfigDat(retailOptions_, retailAutoMode_);
  return persistence.SaveConfigDatAtomic(cfg, errorOut);
}

void CrossDaysLauncher::SeedFirstRunDisplayIfNeeded() {
  if (!initialDisplayPending_ || !SDL_WasInit(SDL_INIT_VIDEO))
    return;
  int count = 0;
  SDL_DisplayID *displays = SDL_GetDisplays(&count);
  if (!displays || count <= 0) {
    SDL_free(displays);
    return;
  }
  const int idx = std::clamp(settings_.display, 0, count - 1);
  if (const SDL_DisplayMode *desktop = SDL_GetDesktopDisplayMode(displays[idx])) {
    settings_.fullscreenWidth = desktop->w;
    settings_.fullscreenHeight = desktop->h;
    settings_.refreshRate = desktop->refresh_rate;
    if (settings_.width <= 0 || settings_.height <= 0) {
      settings_.width = 1280;
      settings_.height = 720;
    }
    initialDisplayPending_ = false;
  }
  SDL_free(displays);
}

void CrossDaysLauncher::Open() {
  if (window_)
    return;
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO))
    throw std::runtime_error(std::string("SDL video init failed: ") +
                             SDL_GetError());
  videoInit_ = true;

  const Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
  window_.reset(SDL_CreateWindow("Cross Days — Launcher", 950, 600, flags));
  if (!window_)
    throw std::runtime_error(std::string("Launcher window creation failed: ") +
                             SDL_GetError());

  renderer_.reset(SDL_CreateRenderer(window_.get(), nullptr));
  if (!renderer_)
    throw std::runtime_error(
        std::string("Launcher renderer creation failed: ") + SDL_GetError());
  SDL_SetRenderVSync(renderer_.get(), 1);

  IMGUI_CHECKVERSION();
  imguiContext_ = ImGui::CreateContext();
  ImGui::SetCurrentContext(imguiContext_);
  ImGuiIO &io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

  const std::string fontPath = ResolveLauncherFontPath(layout_.exeDir);
  if (!fontPath.empty()) {
    io.Fonts->AddFontFromFileTTF(fontPath.c_str(), 18.0f, nullptr,
                                 io.Fonts->GetGlyphRangesJapanese());
  } else {
    io.Fonts->AddFontDefault();
  }

  ApplyCrossDaysTheme();
  ImGui_ImplSDL3_InitForSDLRenderer(window_.get(), renderer_.get());
  ImGui_ImplSDLRenderer3_Init(renderer_.get());

  SeedFirstRunDisplayIfNeeded();
  if (!packsValid_) {
    OpenOptions(true);
  }
}

void CrossDaysLauncher::Close() {
  musicPlayer_.reset();
  musicBytes_.clear();
  musicLoadedFrom_.clear();
  musicAttempted_ = false;
  if (audioInit_) {
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    audioInit_ = false;
  }

  heroTexture_.reset();
  heroLoadedFrom_.clear();
  heroAttempted_ = false;

  if (imguiContext_) {
    ImGui::SetCurrentContext(imguiContext_);
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext(imguiContext_);
    imguiContext_ = nullptr;
  }
  renderer_.reset();
  window_.reset();
  if (videoInit_) {
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    videoInit_ = false;
  }
}

void CrossDaysLauncher::ApplyCrossDaysTheme() {
  ImGui::StyleColorsDark();
  ImGuiStyle &st = ImGui::GetStyle();
  st.WindowRounding = 0.0f;
  st.ChildRounding = 4.0f;
  st.FrameRounding = 4.0f;
  st.PopupRounding = 4.0f;
  st.TabRounding = 4.0f;
  st.ScrollbarRounding = 4.0f;
  st.FrameBorderSize = 1.0f;
  st.ItemSpacing = ImVec2(10.0f, 8.0f);
  st.FramePadding = ImVec2(10.0f, 6.0f);

  // Authentic Cross Days slate-sage charcoal + crimson-rose accent palette.
  auto &c = st.Colors;
  c[ImGuiCol_WindowBg] = ImVec4(0.18f, 0.21f, 0.20f, 1.00f);
  c[ImGuiCol_ChildBg] = ImVec4(0.21f, 0.25f, 0.23f, 0.96f);
  c[ImGuiCol_PopupBg] = ImVec4(0.19f, 0.23f, 0.21f, 0.98f);
  c[ImGuiCol_Border] = ImVec4(0.61f, 0.70f, 0.66f, 0.55f);
  c[ImGuiCol_Text] = ImVec4(0.94f, 0.96f, 0.95f, 1.00f);
  c[ImGuiCol_TextDisabled] = ImVec4(0.67f, 0.75f, 0.71f, 1.00f);
  c[ImGuiCol_FrameBg] = ImVec4(0.14f, 0.17f, 0.16f, 1.00f);
  c[ImGuiCol_FrameBgHovered] = ImVec4(0.27f, 0.33f, 0.31f, 1.00f);
  c[ImGuiCol_FrameBgActive] = ImVec4(0.32f, 0.40f, 0.37f, 1.00f);
  c[ImGuiCol_Button] = ImVec4(0.25f, 0.30f, 0.28f, 1.00f);
  c[ImGuiCol_ButtonHovered] = ImVec4(0.56f, 0.66f, 0.62f, 0.92f);
  c[ImGuiCol_ButtonActive] = ImVec4(0.78f, 0.32f, 0.35f, 1.00f);
  c[ImGuiCol_Header] = ImVec4(0.76f, 0.31f, 0.34f, 0.85f);
  c[ImGuiCol_HeaderHovered] = ImVec4(0.84f, 0.39f, 0.42f, 0.92f);
  c[ImGuiCol_HeaderActive] = ImVec4(0.72f, 0.27f, 0.30f, 1.00f);
  c[ImGuiCol_Tab] = ImVec4(0.22f, 0.27f, 0.25f, 1.00f);
  c[ImGuiCol_TabHovered] = ImVec4(0.56f, 0.66f, 0.62f, 0.88f);
  c[ImGuiCol_TabSelected] = ImVec4(0.76f, 0.31f, 0.34f, 1.00f);
  c[ImGuiCol_CheckMark] = ImVec4(0.95f, 0.56f, 0.58f, 1.00f);
  c[ImGuiCol_SliderGrab] = ImVec4(0.82f, 0.36f, 0.39f, 1.00f);
  c[ImGuiCol_SliderGrabActive] = ImVec4(0.92f, 0.45f, 0.48f, 1.00f);
  c[ImGuiCol_Separator] = ImVec4(0.61f, 0.70f, 0.66f, 0.45f);
}

void CrossDaysLauncher::LoadLauncherArtwork() {
  if (heroAttempted_ || !renderer_)
    return;
  heroAttempted_ = true;

  // 1. Optional external hero artwork beside executable (never committed to Git).
  std::error_code ec;
  if (!layout_.exeDir.empty()) {
    for (const auto &cand : {layout_.exeDir / "assets" / "CrossDays-Launcher.png",
                             layout_.exeDir / "overlay" / "CrossDays-Launcher.png"}) {
      if (!fs::is_regular_file(cand, ec) || ec)
        continue;
      std::vector<std::uint8_t> bytes;
      if (CrossDaysPersistence::ReadFileBytes(cand, &bytes)) {
        try {
          if (auto surf = Kotonoha::MediaDecoder::decodePicture(bytes)) {
            heroTexture_.reset(
                SDL_CreateTextureFromSurface(renderer_.get(), surf.get()));
            if (heroTexture_) {
              SDL_SetTextureScaleMode(heroTexture_.get(), SDL_SCALEMODE_LINEAR);
              heroLoadedFrom_ = cand;
              return;
            }
          }
        } catch (const std::exception &) {
        }
      }
    }
  }

  // 2. Decode live retail System/TITLE/TITLEBASE.PNG directly from the user's
  //    validated retail System.GPK (read-only, zero copied commercial files!).
  if (!packsValid_)
    return;
  try {
    StkPidxError err{};
    auto provider =
        CrossDaysAssetProvider::CreateFromRetailDirectory(packsDir_, &err);
    if (!provider)
      return;
    for (const char *id :
         {"System/TITLE/TITLEBASE.PNG", "System/Title/TitleBase.png"}) {
      if (!provider->contains(id))
        continue;
      const auto bytes = provider->read(id);
      if (auto surf = Kotonoha::MediaDecoder::decodePicture(bytes)) {
        heroTexture_.reset(
            SDL_CreateTextureFromSurface(renderer_.get(), surf.get()));
        if (heroTexture_) {
          SDL_SetTextureScaleMode(heroTexture_.get(), SDL_SCALEMODE_LINEAR);
          heroLoadedFrom_ = packsDir_;
          return;
        }
      }
    }
  } catch (const std::exception &) {
  }
}

void CrossDaysLauncher::UpdateTitleMusic() {
  if (!IsOpen() || !musicEnabled_ || !packsValid_) {
    if (musicPlayer_) {
      try {
        musicPlayer_->setPaused(true);
      } catch (const std::exception &) {
        musicPlayer_.reset();
      }
    }
    return;
  }

  if (!musicAttempted_ || musicLoadedFrom_ != packsDir_) {
    musicPlayer_.reset();
    musicBytes_.clear();
    musicLoadedFrom_ = packsDir_;
    musicAttempted_ = true;
    try {
      if (!audioInit_) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
          throw std::runtime_error(SDL_GetError());
        audioInit_ = true;
      }
      StkPidxError err{};
      auto provider =
          CrossDaysAssetProvider::CreateFromRetailDirectory(packsDir_, &err);
      if (provider) {
        for (const char *cand :
             {"BGM/CD_BGM/cdbgm01_loop.ogg", "Bgm/CD_BGM/cdbgm01_loop.ogg",
              "BGM/CD_BGM/cdbgm01.ogg", "Bgm/CD_BGM/cdbgm01.ogg"}) {
          if (provider->contains(cand)) {
            musicBytes_ = provider->read(cand);
            break;
          }
        }
      }
      if (!musicBytes_.empty()) {
        InMemoryMusicProvider mem(musicBytes_);
        auto player = std::make_unique<Kotonoha::MediaPlayer>();
        player->setBufferSeconds(1.0);
        player->prepare(mem, kLauncherMusicId, true, "BGM");
        musicPlayer_ = std::move(player);
      }
    } catch (const std::exception &) {
      musicPlayer_.reset();
      musicBytes_.clear();
    }
  }

  if (!musicPlayer_ || !renderer_)
    return;
  try {
    if (auto ch = musicPlayer_->getChannel())
      ch->setVolume(0.35f);
    musicPlayer_->setPaused(false);
    musicPlayer_->update(*renderer_);
    if (musicPlayer_->finished() && !musicBytes_.empty()) {
      InMemoryMusicProvider mem(musicBytes_);
      musicPlayer_->prepare(mem, kLauncherMusicId, true, "BGM");
    }
  } catch (const std::exception &) {
    musicPlayer_.reset();
  }
}

void CrossDaysLauncher::ToggleMusic() {
  musicEnabled_ = !musicEnabled_;
  (void)WriteLauncherMusicEnabled(configDir_, musicEnabled_);
  if (musicEnabled_ && !musicPlayer_)
    musicAttempted_ = false;
}

void CrossDaysLauncher::OpenOptions(bool focusGameFilesTab) {
  if (screen_ == Screen::Options) {
    if (focusGameFilesTab)
      selectGameFilesTab_ = true;
    return;
  }
  optionsSnapshot_ = OptionsSnapshot{
      settings_, retailOptions_, retailAutoMode_, uiLanguage_, packsDir_,
      ktrfPath_};
  selectGameFilesTab_ = focusGameFilesTab;
  screen_ = Screen::Options;
  if (window_)
    SDL_SetWindowSize(window_.get(), 950, 700);
}

void CrossDaysLauncher::CancelOptions() {
  if (optionsSnapshot_) {
    settings_ = optionsSnapshot_->settings;
    retailOptions_ = optionsSnapshot_->retailOptions;
    retailAutoMode_ = optionsSnapshot_->autoMode;
    uiLanguage_ = optionsSnapshot_->uiLanguage;
    SetPacksDir(optionsSnapshot_->packsDir);
    ktrfPath_ = optionsSnapshot_->ktrfPath;
    ktrfInput_ = ktrfPath_.string();
  }
  optionsSnapshot_.reset();
  screen_ = Screen::Main;
  if (window_)
    SDL_SetWindowSize(window_.get(), 950, 600);
}

void CrossDaysLauncher::ResetOptionsDraft() {
  settings_ = defaults_;
  initialDisplayPending_ = true;
  SeedFirstRunDisplayIfNeeded();
  retailOptions_ = CrossDaysUiOptionsState{};
  retailAutoMode_ = false;
  uiLanguage_ = "en";
  SetStatus("Defaults restored in draft (click OK to save).", false);
}

void CrossDaysLauncher::SetStatus(std::string message, bool isError) {
  status_ = std::move(message);
  statusError_ = isError;
  statusShownAtMs_ = SDL_GetTicks();
}

void SDLCALL CrossDaysLauncher::OnDialogFinished(void *userdata,
                                                 const char *const *filelist,
                                                 int) {
  auto *dlg = static_cast<DialogState *>(userdata);
  if (!dlg)
    return;
  std::lock_guard<std::mutex> lock(dlg->mutex);
  if (filelist && filelist[0] && filelist[0][0] != '\0')
    dlg->chosenPath = filelist[0];
  dlg->finished = true;
}

void CrossDaysLauncher::OpenFolderDialog(
    const std::string &initial,
    std::function<void(const std::string &)> onChosen) {
  activeDialog_ = std::make_shared<DialogState>();
  activeDialog_->isFolder = true;
  activeDialog_->callback = std::move(onChosen);
  SDL_ShowOpenFolderDialog(OnDialogFinished, activeDialog_.get(), window_.get(),
                           initial.empty() ? nullptr : initial.c_str(), false);
}

void CrossDaysLauncher::OpenFileDialog(
    const std::string &initial,
    std::function<void(const std::string &)> onChosen) {
  static constexpr SDL_DialogFileFilter kFilters[] = {
      {"KTRF Route", "ktnroute;ktrf"},
      {"All Files", "*"},
  };
  activeDialog_ = std::make_shared<DialogState>();
  activeDialog_->isFolder = false;
  activeDialog_->callback = std::move(onChosen);
  SDL_ShowOpenFileDialog(OnDialogFinished, activeDialog_.get(), window_.get(),
                         kFilters, 2,
                         initial.empty() ? nullptr : initial.c_str(), false);
}

bool CrossDaysLauncher::ApplyAndPersist(std::string *errorOut) {
  if (configDir_.empty()) {
    if (errorOut)
      *errorOut = "Config directory is empty";
    return false;
  }

  std::error_code ec;
  fs::create_directories(configDir_, ec);

  // Enforce built-in preset policy + keep bundled Display Options overlay entry.
  settings_.upscaling.shaderFiles.clear();
  if (!layout_.overlayDir.empty()) {
    settings_.assetOverlayPath = layout_.overlayDir.string();
    settings_.assetOverlayName = "cross-days-display-options";
    settings_.assetOverlays[settings_.assetOverlayName] =
        settings_.assetOverlayPath;
  }

  if (!settingsPath_.empty()) {
    try {
      settings_.save(settingsPath_.string());
    } catch (const std::exception &ex) {
      if (errorOut)
        *errorOut = std::string("Failed to save display settings: ") + ex.what();
      return false;
    }
  }

  std::string cfgErr;
  if (!SaveRetailConfig(&cfgErr)) {
    if (errorOut)
      *errorOut = "Failed to save Config.DAT: " + cfgErr;
    return false;
  }

  if (packsValid_)
    (void)WriteRememberedPacksDir(configDir_, packsDir_);
  (void)WriteRememberedUiLanguage(configDir_, uiLanguage_);
  (void)WriteLauncherMusicEnabled(configDir_, musicEnabled_);
  return true;
}

void CrossDaysLauncher::RequestLaunch() {
  RefreshPacksValidation();
  if (!packsValid_) {
    SetStatus(packsInfo_, true);
    OpenOptions(true);
    return;
  }
  std::string err;
  if (!ApplyAndPersist(&err)) {
    SetStatus(err, true);
    return;
  }
  state_ = State::Launch;
}

CrossDaysLauncher::Result CrossDaysLauncher::BuildLaunchResult() const {
  Result r;
  r.packsDir = packsDir_;
  r.englishPatchPath = resolvedEnglishPatch_;
  r.ktrfPath = ktrfPath_;
  r.uiLanguage = uiLanguage_;
  r.engineSettings = settings_;
  r.initialResolution = retailOptions_.widescreen16x9
                            ? ResolutionGrid::Res1280x720
                            : ResolutionGrid::Res800x600;
  return r;
}

SDL_AppResult CrossDaysLauncher::Event(const SDL_Event &ev) {
  if (!imguiContext_)
    return SDL_APP_CONTINUE;
  ImGui::SetCurrentContext(imguiContext_);
  ImGui_ImplSDL3_ProcessEvent(&ev);
  if (ev.type == SDL_EVENT_QUIT || ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
    state_ = State::Quit;
    return SDL_APP_SUCCESS;
  }
  return SDL_APP_CONTINUE;
}

SDL_AppResult CrossDaysLauncher::Iterate() {
  if (!IsOpen())
    Open();

  // Pump completed native folder/file dialogs on the main thread.
  if (activeDialog_) {
    std::string chosen;
    std::function<void(const std::string &)> cb;
    bool done = false;
    {
      std::lock_guard<std::mutex> lock(activeDialog_->mutex);
      if (activeDialog_->finished) {
        done = true;
        chosen = std::move(activeDialog_->chosenPath);
        cb = std::move(activeDialog_->callback);
      }
    }
    if (done) {
      activeDialog_.reset();
      if (!chosen.empty() && cb)
        cb(chosen);
    }
  }

  SeedFirstRunDisplayIfNeeded();
  LoadLauncherArtwork();
  UpdateTitleMusic();

  if (!status_.empty() && SDL_GetTicks() - statusShownAtMs_ >= kStatusNoticeMs) {
    status_.clear();
  }

  int w = 0, h = 0;
  SDL_GetWindowSizeInPixels(window_.get(), &w, &h);
  if (w <= 0 || h <= 0)
    return SDL_APP_CONTINUE;

  ImGui::SetCurrentContext(imguiContext_);
  ImGui_ImplSDLRenderer3_NewFrame();
  ImGui_ImplSDL3_NewFrame();
  ImGui::NewFrame();

  const ImGuiIO &io = ImGui::GetIO();
  ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
  ImGui::SetNextWindowSize(io.DisplaySize);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
  ImGui::Begin("##cross-days-launcher", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                   ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus);
  ImGui::PopStyleVar();

  if (screen_ == Screen::Main)
    DrawMainScreen();
  else
    DrawOptionsScreen();

  ImGui::End();
  ImGui::Render();

  SDL_SetRenderScale(renderer_.get(), io.DisplayFramebufferScale.x,
                     io.DisplayFramebufferScale.y);
  SDL_SetRenderDrawColor(renderer_.get(), 38, 45, 42, 255);
  SDL_RenderClear(renderer_.get());
  ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer_.get());
  SDL_RenderPresent(renderer_.get());

  return SDL_APP_CONTINUE;
}

// ---------------------------------------------------------------------------
// Screens
// ---------------------------------------------------------------------------

void CrossDaysLauncher::DrawMainScreen() {
  const ImVec2 origin = ImGui::GetWindowPos();
  const ImVec2 size = ImGui::GetWindowSize();
  ImDrawList *draw = ImGui::GetWindowDrawList();

  // Background hero image (live retail TITLEBASE.PNG or slate gradient).
  draw->AddRectFilledMultiColor(
      origin, ImVec2(origin.x + size.x, origin.y + size.y),
      IM_COL32(42, 50, 47, 255), IM_COL32(54, 62, 59, 255),
      IM_COL32(34, 41, 38, 255), IM_COL32(46, 54, 51, 255));
  if (heroTexture_) {
    draw->AddImage(ImTextureRef(heroTexture_.get()), origin,
                   ImVec2(origin.x + size.x, origin.y + size.y));
    // Subtle Cross Days right-side dark slate vignette for button legibility.
    draw->AddRectFilledMultiColor(
        ImVec2(origin.x + size.x * 0.54f, origin.y),
        ImVec2(origin.x + size.x, origin.y + size.y),
        IM_COL32(30, 36, 34, 0), IM_COL32(30, 36, 34, 215),
        IM_COL32(30, 36, 34, 225), IM_COL32(30, 36, 34, 0));
  }

  // Top authentic Cross Days slate-sage header rule.
  draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + 52.0f),
                      IM_COL32(34, 41, 38, 225));
  draw->AddLine(ImVec2(origin.x, origin.y + 52.0f),
                ImVec2(origin.x + size.x, origin.y + 52.0f),
                IM_COL32(156, 179, 169, 220), 2.0f);

  ImGui::SetCursorScreenPos(ImVec2(origin.x + 22.0f, origin.y + 13.0f));
  ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.35f);
  ImGui::TextUnformatted("CROSS DAYS");
  ImGui::PopFont();
  ImGui::SameLine(0.0f, 14.0f);
  ImGui::SetCursorPosY(origin.y + 18.0f);
  ImGui::TextDisabled("Kotonoha v3 DEV Launcher");

  // Top-right quick controls: Music ON/OFF + UI Language.
  const float topCtrlY = origin.y + 10.0f;
  ImGui::SetCursorScreenPos(ImVec2(origin.x + size.x - 426.0f, topCtrlY));
  if (ImGui::Button(musicEnabled_ ? "Music: ON##main-music"
                                  : "Music: OFF##main-music",
                    ImVec2(130.0f, 32.0f))) {
    ToggleMusic();
  }
  ImGui::SameLine(0.0f, 10.0f);
  ImGui::SetNextItemWidth(264.0f);
  if (ImGui::BeginCombo("##main-ui-lang", UiLanguageDisplayName(uiLanguage_))) {
    for (const char *code : {"en", "ja", "pt-BR", "es"}) {
      const bool sel = (uiLanguage_ == code);
      if (ImGui::Selectable(UiLanguageDisplayName(code), sel)) {
        uiLanguage_ = code;
        (void)WriteRememberedUiLanguage(configDir_, uiLanguage_);
      }
      if (sel)
        ImGui::SetItemDefaultFocus();
    }
    ImGui::EndCombo();
  }

  // Right-side Play / Options / Quit action column.
  const float btnW = 240.0f;
  const float btnH = 44.0f;
  const float btnX = origin.x + size.x - btnW - 36.0f;
  const float btnY = origin.y + size.y * 0.44f;

  ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.5f);

  // Primary Play button in iconic Cross Days crimson-rose.
  ImGui::SetCursorScreenPos(ImVec2(btnX, btnY));
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.76f, 0.30f, 0.34f, 0.96f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                        ImVec4(0.86f, 0.39f, 0.42f, 1.00f));
  ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                        ImVec4(0.66f, 0.24f, 0.28f, 1.00f));
  ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.25f);
  if (ImGui::Button("PLAY##cd-main", ImVec2(btnW, btnH))) {
    RequestLaunch();
  }
  ImGui::PopFont();
  ImGui::PopStyleColor(3);

  // Options & Quit buttons in Cross Days slate-sage.
  ImGui::SetCursorScreenPos(ImVec2(btnX, btnY + btnH + 12.0f));
  ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.15f);
  if (ImGui::Button("OPTIONS##cd-main", ImVec2(btnW, btnH))) {
    OpenOptions(false);
  }
  ImGui::SetCursorScreenPos(ImVec2(btnX, btnY + (btnH + 12.0f) * 2.0f));
  if (ImGui::Button("QUIT##cd-main", ImVec2(btnW, btnH))) {
    state_ = State::Quit;
  }
  ImGui::PopFont();
  ImGui::PopStyleVar(2);

  // Bottom status strip showing retail Packs, English Patch & Display summary.
  const float barH = 48.0f;
  draw->AddRectFilled(ImVec2(origin.x, origin.y + size.y - barH),
                      ImVec2(origin.x + size.x, origin.y + size.y),
                      IM_COL32(30, 36, 34, 232));
  draw->AddLine(ImVec2(origin.x, origin.y + size.y - barH),
                ImVec2(origin.x + size.x, origin.y + size.y - barH),
                IM_COL32(156, 179, 169, 170), 1.0f);

  ImGui::SetCursorScreenPos(
      ImVec2(origin.x + 20.0f, origin.y + size.y - barH + 14.0f));
  ImGui::TextColored(
      packsValid_ ? ImVec4(0.62f, 0.88f, 0.72f, 1.0f)
                  : ImVec4(0.95f, 0.65f, 0.35f, 1.0f),
      packsValid_ ? "Packs: 21/21 OK" : "Packs: Not Configured (Open Options)");
  ImGui::SameLine(0.0f, 18.0f);
  ImGui::TextColored(
      englishPatchValid_ ? ImVec4(0.75f, 0.88f, 0.82f, 1.0f)
                         : ImVec4(0.72f, 0.72f, 0.72f, 1.0f),
      englishPatchValid_ ? "Ex01.gpk: Integrated" : "Ex01.gpk: Not found");
  ImGui::SameLine(0.0f, 18.0f);
  const char *modeName =
      settings_.mode == Kotonoha::WindowMode::Windowed
          ? "Windowed"
          : (settings_.mode == Kotonoha::WindowMode::Borderless ? "Borderless"
                                                                : "Exclusive");
  const std::string renName =
      settings_.renderer.empty() ? "Auto" : settings_.renderer;
  ImGui::TextDisabled("Display: %s | %s | %s (%.1fx)", renName.c_str(),
                      modeName,
                      Kotonoha::UpscalePresetName(settings_.upscaling.preset),
                      settings_.upscaling.factor);

  if (!status_.empty()) {
    const ImVec2 a(origin.x + 22.0f, origin.y + 68.0f);
    const ImVec2 b(origin.x + size.x - 22.0f, origin.y + 114.0f);
    draw->AddRectFilled(a, b, IM_COL32(28, 34, 32, 238), 5.0f);
    draw->AddRect(a, b,
                  statusError_ ? IM_COL32(220, 88, 94, 230)
                               : IM_COL32(156, 179, 169, 210),
                  5.0f);
    ImGui::SetCursorScreenPos(ImVec2(a.x + 14.0f, a.y + 12.0f));
    ImGui::TextColored(
        statusError_ ? ImVec4(0.98f, 0.56f, 0.58f, 1.0f)
                     : ImVec4(0.84f, 0.94f, 0.88f, 1.0f),
        "%s", status_.c_str());
  }
}

void CrossDaysLauncher::DrawOptionsScreen() {
  const ImVec2 origin = ImGui::GetWindowPos();
  const ImVec2 size = ImGui::GetWindowSize();
  ImDrawList *draw = ImGui::GetWindowDrawList();

  // Header banner
  const float bannerH = 74.0f;
  draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + bannerH),
                      IM_COL32(34, 41, 38, 255));
  draw->AddLine(ImVec2(origin.x, origin.y + bannerH),
                ImVec2(origin.x + size.x, origin.y + bannerH),
                IM_COL32(156, 179, 169, 230), 2.0f);

  ImGui::SetCursorScreenPos(ImVec2(origin.x + 24.0f, origin.y + 14.0f));
  ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.40f);
  ImGui::TextUnformatted("CROSS DAYS — OPTIONS");
  ImGui::PopFont();
  ImGui::SetCursorScreenPos(ImVec2(origin.x + 24.0f, origin.y + 44.0f));
  ImGui::TextDisabled(
      "Synchronized with in-game Display Options (kotonoha-display-settings.json) and Config.DAT");

  // Main tabbed body
  const float footerH = 72.0f;
  ImGui::SetCursorScreenPos(ImVec2(origin.x + 20.0f, origin.y + bannerH + 14.0f));
  ImGui::BeginChild(
      "##cd-options-body",
      ImVec2(std::max(200.0f, size.x - 40.0f),
             std::max(180.0f, size.y - bannerH - footerH - 28.0f)),
      ImGuiChildFlags_Borders);

  if (ImGui::BeginTabBar("##cd-options-tabs")) {
    if (ImGui::BeginTabItem("Display##tab-display")) {
      DrawDisplayTab();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Graphics##tab-graphics")) {
      DrawGraphicsTab();
      ImGui::EndTabItem();
    }
    if (ImGui::BeginTabItem("Audio & General##tab-audio")) {
      DrawAudioGeneralTab();
      ImGui::EndTabItem();
    }
    const ImGuiTabItemFlags filesFlags =
        selectGameFilesTab_ ? ImGuiTabItemFlags_SetSelected
                            : ImGuiTabItemFlags_None;
    if (ImGui::BeginTabItem("Game Files##tab-files", nullptr, filesFlags)) {
      DrawGameFilesTab();
      ImGui::EndTabItem();
    }
    selectGameFilesTab_ = false;
    ImGui::EndTabBar();
  }
  ImGui::EndChild();

  // Footer controls: Reset | Music toggle | OK | Cancel
  const float footerY = origin.y + size.y - footerH + 14.0f;
  ImGui::SetCursorScreenPos(ImVec2(origin.x + 20.0f, footerY));
  if (ImGui::Button("Reset Defaults##opt", ImVec2(140.0f, 34.0f)))
    ResetOptionsDraft();
  ImGui::SameLine(0.0f, 12.0f);
  if (ImGui::Button(musicEnabled_ ? "Music: ON##opt-music"
                                  : "Music: OFF##opt-music",
                    ImVec2(130.0f, 34.0f))) {
    ToggleMusic();
  }

  ImGui::SetCursorScreenPos(ImVec2(origin.x + size.x - 272.0f, footerY));
  ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.76f, 0.30f, 0.34f, 0.96f));
  ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                        ImVec4(0.86f, 0.39f, 0.42f, 1.00f));
  if (ImGui::Button("OK##opt", ImVec2(120.0f, 34.0f))) {
    std::string err;
    if (ApplyAndPersist(&err)) {
      optionsSnapshot_.reset();
      screen_ = Screen::Main;
      if (window_)
        SDL_SetWindowSize(window_.get(), 950, 600);
      SetStatus("Settings saved.", false);
    } else {
      SetStatus(err, true);
    }
  }
  ImGui::PopStyleColor(2);
  ImGui::SameLine(0.0f, 12.0f);
  if (ImGui::Button("Cancel##opt", ImVec2(120.0f, 34.0f)))
    CancelOptions();

  if (ImGui::IsKeyPressed(ImGuiKey_Escape))
    CancelOptions();

  if (!status_.empty()) {
    ImGui::SetCursorScreenPos(ImVec2(origin.x + 20.0f, footerY + 38.0f));
    ImGui::TextColored(
        statusError_ ? ImVec4(0.98f, 0.56f, 0.58f, 1.0f)
                     : ImVec4(0.74f, 0.90f, 0.80f, 1.0f),
        "%s", status_.c_str());
  }
}

void CrossDaysLauncher::DrawDisplayTab() {
  ImGui::Spacing();
  ImGui::SeparatorText("Physical Display & Window");

  int modeIdx = static_cast<int>(settings_.mode);
  const char *modes[] = {"Windowed", "Borderless Fullscreen",
                         "Exclusive Fullscreen"};
  if (ImGui::Combo("Window Mode##cd", &modeIdx, modes, 3)) {
    settings_.mode = static_cast<Kotonoha::WindowMode>(modeIdx);
  }

  int dispCount = 0;
  SDL_DisplayID *displays = SDL_GetDisplays(&dispCount);
  if (displays && dispCount > 0) {
    settings_.display = std::clamp(settings_.display, 0, dispCount - 1);
    const SDL_DisplayID selDisp = displays[settings_.display];
    const char *dispName = SDL_GetDisplayName(selDisp);
    const std::string curMon =
        "Display " + std::to_string(settings_.display + 1) + ": " +
        (dispName ? dispName : "Monitor");
    if (ImGui::BeginCombo("Monitor##cd", curMon.c_str())) {
      for (int i = 0; i < dispCount; ++i) {
        const char *n = SDL_GetDisplayName(displays[i]);
        const std::string label =
            std::to_string(i + 1) + ": " + (n ? n : "Monitor");
        if (ImGui::Selectable(label.c_str(), i == settings_.display)) {
          settings_.display = i;
          if (const auto *desk = SDL_GetDesktopDisplayMode(displays[i])) {
            settings_.fullscreenWidth = desk->w;
            settings_.fullscreenHeight = desk->h;
            settings_.refreshRate = desk->refresh_rate;
          }
        }
      }
      ImGui::EndCombo();
    }

    const SDL_DisplayID activeDisp = displays[settings_.display];
    const SDL_DisplayMode *desktop = SDL_GetDesktopDisplayMode(activeDisp);
    const auto catalog = Kotonoha::DisplayModeCatalog::Enumerate(activeDisp);

    int curW = settings_.width;
    int curH = settings_.height;
    float curHz = settings_.refreshRate;
    if (settings_.mode == Kotonoha::WindowMode::Borderless && desktop) {
      curW = desktop->w;
      curH = desktop->h;
      curHz = desktop->refresh_rate;
    } else if (settings_.mode == Kotonoha::WindowMode::Exclusive) {
      if (settings_.fullscreenWidth > 0)
        curW = settings_.fullscreenWidth;
      if (settings_.fullscreenHeight > 0)
        curH = settings_.fullscreenHeight;
    } else if (desktop) {
      curHz = desktop->refresh_rate;
    }

    const std::string curResLabel =
        Kotonoha::DisplayModeCatalog::Label({curW, curH, curHz});
    if (ImGui::BeginCombo("Resolution / Refresh Rate##cd",
                          curResLabel.c_str())) {
      for (const auto &choice : catalog) {
        const bool sel = choice.width == curW && choice.height == curH &&
                         std::abs(choice.refreshRate - curHz) < 0.05f;
        const std::string lbl = Kotonoha::DisplayModeCatalog::Label(choice);
        if (ImGui::Selectable(lbl.c_str(), sel)) {
          const int dw = desktop ? desktop->w : 0;
          const int dh = desktop ? desktop->h : 0;
          const float dhz = desktop ? desktop->refresh_rate : 0.0f;
          (void)DisplayOptionsPolicy::SelectResolution(settings_, choice, dw, dh,
                                                       dhz);
        }
      }
      ImGui::EndCombo();
    }
    if (catalog.empty())
      ImGui::TextDisabled("No physical display modes enumerated.");
  }
  SDL_free(displays);

  if (settings_.mode == Kotonoha::WindowMode::Windowed) {
    int custom[2]{settings_.width, settings_.height};
    if (ImGui::InputInt2("Window Size (px)##cd", custom)) {
      settings_.width = std::clamp(custom[0], 320, 16384);
      settings_.height = std::clamp(custom[1], 240, 16384);
    }
  }

  ImGui::Checkbox("VSync##cd", &settings_.vsync);
  ImGui::SameLine(0.0f, 24.0f);
  ImGui::Checkbox("Resizable Window##cd", &settings_.resizable);
  ImGui::TextDisabled(
      "Note: Changes here are shared live with the in-game Display Options screen.");
}

void CrossDaysLauncher::DrawGraphicsTab() {
  ImGui::Spacing();
  ImGui::SeparatorText("Renderer & Built-in Upscaling");

  const std::string curRen =
      settings_.renderer.empty() ? "Automatic" : settings_.renderer;
  if (ImGui::BeginCombo("Renderer##cd", curRen.c_str())) {
    if (ImGui::Selectable("Automatic", settings_.renderer.empty()))
      settings_.renderer.clear();
    for (int i = 0; i < SDL_GetNumRenderDrivers(); ++i) {
      const char *drv = SDL_GetRenderDriver(i);
      if (drv && ImGui::Selectable(drv, settings_.renderer == drv))
        settings_.renderer = drv;
    }
    ImGui::EndCombo();
  }
  if (settings_.renderer != "opengl") {
    ImGui::TextColored(
        ImVec4(0.95f, 0.72f, 0.40f, 1.0f),
        "Tip: Select 'opengl' to enable MPV / Anime4K / ArtCNN shader presets on Windows.");
  }

  const auto backendText = [](Kotonoha::UpscaleBackend b) -> const char * {
    switch (b) {
    case Kotonoha::UpscaleBackend::Auto:
      return "Auto";
    case Kotonoha::UpscaleBackend::None:
      return "None";
    case Kotonoha::UpscaleBackend::Linear:
      return "Linear (SDL)";
    case Kotonoha::UpscaleBackend::MPV:
      return "MPV (OpenGL Shaders)";
    default:
      return Kotonoha::UpscaleBackendName(b);
    }
  };
  if (ImGui::BeginCombo("Upscaler##cd",
                        backendText(settings_.upscaling.backend))) {
    for (const auto b : {Kotonoha::UpscaleBackend::Auto,
                         Kotonoha::UpscaleBackend::None,
                         Kotonoha::UpscaleBackend::Linear,
                         Kotonoha::UpscaleBackend::MPV}) {
      if (ImGui::Selectable(backendText(b), settings_.upscaling.backend == b)) {
        settings_.upscaling.backend = b;
        if (b == Kotonoha::UpscaleBackend::MPV)
          settings_.renderer = "opengl";
      }
    }
    ImGui::EndCombo();
  }

  if (ImGui::BeginCombo("Shader Preset (Built-in)##cd",
                        Kotonoha::UpscalePresetName(settings_.upscaling.preset))) {
    for (const auto preset : Kotonoha::UpscalePresets()) {
      const bool sel = (settings_.upscaling.preset == preset);
      if (ImGui::Selectable(Kotonoha::UpscalePresetName(preset), sel)) {
        settings_.upscaling.preset = preset;
        settings_.upscaling.shaderFiles.clear();
      }
      if (sel)
        ImGui::SetItemDefaultFocus();
    }
    ImGui::EndCombo();
  }

  static constexpr std::array<float, 7> kFactors = {
      1.0f, 1.5f, 2.0f, 2.5f, 3.0f, 3.5f, 4.0f};
  static constexpr std::array<const char *, 7> kFactorNames = {
      "1x (Off)", "1.5x", "2x", "2.5x", "3x", "3.5x", "4x"};
  int curFactorIdx = 0;
  float bestDiff = 999.0f;
  for (std::size_t i = 0; i < kFactors.size(); ++i) {
    const float d = std::abs(settings_.upscaling.factor - kFactors[i]);
    if (d < bestDiff) {
      bestDiff = d;
      curFactorIdx = static_cast<int>(i);
    }
  }
  if (ImGui::Combo("Upscale Factor##cd", &curFactorIdx, kFactorNames.data(),
                   static_cast<int>(kFactorNames.size()))) {
    settings_.upscaling.factor = kFactors[static_cast<std::size_t>(curFactorIdx)];
  }
  ImGui::TextDisabled(
      "Uses the 15 built-in Anime4K / ArtCNN presets staged under assets/.");
}

void CrossDaysLauncher::DrawAudioGeneralTab() {
  ImGui::Spacing();
  ImGui::SeparatorText("Audio (Retail Config.DAT)");

  auto volSlider = [](const char *label, float &vol) {
    int level = std::clamp(static_cast<int>(std::lround(vol * 10.0f)), 0, 10);
    if (ImGui::SliderInt(label, &level, 0, 10))
      vol = static_cast<float>(level) / 10.0f;
  };
  volSlider("BGM Volume##cd", retailOptions_.bgmVolume);
  volSlider("SE Volume##cd", retailOptions_.seVolume);
  volSlider("Voice Volume##cd", retailOptions_.voiceVolume);
  ImGui::Checkbox("Male Voices (MenVoice)##cd", &retailOptions_.menVoiceEnabled);
  ImGui::SameLine(0.0f, 24.0f);
  ImGui::Checkbox("Mute All##cd", &retailOptions_.masterMuted);

  ImGui::Spacing();
  ImGui::SeparatorText("General & Interface (Retail Config.DAT)");
  int styleIdx = retailOptions_.widescreen16x9 ? 0 : 1;
  const char *styles[] = {"WIDE (16:9)", "STANDARD (4:3)"};
  if (ImGui::Combo("Window Style##cd", &styleIdx, styles, 2)) {
    retailOptions_.widescreen16x9 = (styleIdx == 0);
    retailOptions_.windowWidth = retailOptions_.widescreen16x9 ? 1280 : 800;
    retailOptions_.windowHeight = retailOptions_.widescreen16x9 ? 720 : 600;
  }

  ImGui::Checkbox("Show Subtitles (TextView)##cd",
                  &retailOptions_.textViewEnabled);
  ImGui::SameLine(0.0f, 24.0f);
  bool skipUnread = !retailOptions_.skipReadOnly;
  if (ImGui::Checkbox("Skip Unread Text##cd", &skipUnread))
    retailOptions_.skipReadOnly = !skipUnread;

  ImGui::Checkbox("SuperSkip##cd", &retailOptions_.superSkipEnabled);
  ImGui::SameLine(0.0f, 24.0f);
  ImGui::Checkbox("Keep AUTO Indicator Visible (AutoDraw)##cd",
                  &retailOptions_.autoDrawAlwaysVisible);
  ImGui::Checkbox("AutoMode##cd", &retailAutoMode_);

  ImGui::Spacing();
  ImGui::SeparatorText("Interface Language");
  if (ImGui::BeginCombo("UI Language##cd-opt",
                        UiLanguageDisplayName(uiLanguage_))) {
    for (const char *code : {"en", "ja", "pt-BR", "es"}) {
      const bool sel = (uiLanguage_ == code);
      if (ImGui::Selectable(UiLanguageDisplayName(code), sel))
        uiLanguage_ = code;
      if (sel)
        ImGui::SetItemDefaultFocus();
    }
    ImGui::EndCombo();
  }
  ImGui::TextDisabled(
      "Narrative translation packs (GPK/JSON) are scheduled for a future milestone.");
}

void CrossDaysLauncher::DrawGameFilesTab() {
  ImGui::Spacing();
  ImGui::SeparatorText("Cross Days Retail Packs (21 Original GPKs)");
  ImGui::TextWrapped(
      "Place your 21 original Cross Days retail GPKs inside the portable Packs\\ "
      "folder next to CrossDays.exe, or select your retail Packs folder below.");

  ImGui::SetNextItemWidth(-150.0f);
  if (ImGui::InputText("##cd-packs-path", &packsInput_,
                       ImGuiInputTextFlags_EnterReturnsTrue)) {
    RefreshPacksValidation();
  }
  ImGui::SameLine();
  if (ImGui::Button("Browse Folder...##cd-packs", ImVec2(138.0f, 0.0f))) {
    OpenFolderDialog(packsInput_, [this](const std::string &chosen) {
      SetPacksDir(fs::path(chosen));
    });
  }
  ImGui::TextColored(
      packsValid_ ? ImVec4(0.62f, 0.88f, 0.72f, 1.0f)
                  : ImVec4(0.95f, 0.65f, 0.35f, 1.0f),
      "%s", packsInfo_.c_str());

  ImGui::Spacing();
  ImGui::SeparatorText("Bundled / Auto-Discovered Assets");
  ImGui::Text("English UI Patch (Ex01.gpk): %s",
              englishPatchValid_ ? resolvedEnglishPatch_.string().c_str()
                                 : "Not found (will use Layer 1 Japanese UI)");
  ImGui::Text("Display Options Overlay: %s",
              layout_.overlayDir.empty() ? "Not found"
                                         : layout_.overlayDir.string().c_str());
  ImGui::Text("Subtitle Styles (styles.ass): %s",
              layout_.stylesAssPath.empty()
                  ? "Using fallback"
                  : layout_.stylesAssPath.string().c_str());

  ImGui::Spacing();
  ImGui::TextUnformatted("KTRF Route (.ktnroute):");
  ImGui::SetNextItemWidth(-150.0f);
  if (ImGui::InputText("##cd-ktrf-path", &ktrfInput_,
                       ImGuiInputTextFlags_EnterReturnsTrue)) {
    ktrfPath_ = fs::path(ktrfInput_);
    std::error_code ec;
    ktrfValid_ = !ktrfPath_.empty() && fs::is_regular_file(ktrfPath_, ec) && !ec;
  }
  ImGui::SameLine();
  if (ImGui::Button("Browse File...##cd-ktrf", ImVec2(138.0f, 0.0f))) {
    const std::string initDir =
        ktrfPath_.has_parent_path() ? ktrfPath_.parent_path().string() : "";
    OpenFileDialog(initDir, [this](const std::string &chosen) {
      ktrfPath_ = fs::path(chosen);
      ktrfInput_ = chosen;
      std::error_code ec;
      ktrfValid_ = fs::is_regular_file(ktrfPath_, ec) && !ec;
    });
  }

  ImGui::Spacing();
  ImGui::SeparatorText("Active Storage Directories");
  ImGui::TextDisabled("Config / Display Profile: %s", configDir_.string().c_str());
  ImGui::TextDisabled("Saves (Save\\): %s",
                      (documentsDir_ / "Save").string().c_str());
}

} // namespace CrossDays
