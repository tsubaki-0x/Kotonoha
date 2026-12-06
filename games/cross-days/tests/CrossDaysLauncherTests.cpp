#include <CrossDays/CrossDaysDisplayOptionsPolicy.hpp>
#include <CrossDays/CrossDaysEnglishPatchLayer.hpp>
#include <CrossDays/CrossDaysGpkCatalog.hpp>
#include <CrossDays/CrossDaysLauncher.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

void WriteDummyFile(const fs::path &p, const std::string &content = "stub") {
  fs::create_directories(p.parent_path());
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out << content;
}

void TestFirstRunDefaults() {
  const auto def = CrossDays::CrossDaysLauncher::DefaultFirstRunSettings();
#if defined(_WIN32) && !defined(__ANDROID__)
  Require(def.renderer == "opengl",
          "Windows first-run default must select OpenGL so MPV presets work");
  Require(def.mode == Kotonoha::WindowMode::Borderless,
          "Windows first-run default must use Borderless fullscreen");
  Require(def.vsync && def.resizable,
          "Windows first-run default must enable VSync and Resizable");
  Require(def.upscaling.backend == Kotonoha::UpscaleBackend::Auto &&
              def.upscaling.preset == Kotonoha::UpscalePreset::ArtCNN &&
              std::abs(def.upscaling.factor - 1.5f) < 0.001f,
          "Windows first-run default upscaling mismatch");
#endif
}

void TestPortableLayoutAndEx01Discovery(const fs::path &root) {
  const fs::path exeDir = root / "portable-app";
  WriteDummyFile(exeDir / "overlay" / "System" / "OPTION" / "DISPLAY.PNG");
  WriteDummyFile(exeDir / "overlay" / "Ex01.gpk");
  WriteDummyFile(exeDir / "game-assets" / "cross-days.ktnroute");
  WriteDummyFile(exeDir / "game-assets" / "styles.ass");

  // Populate all 21 retail GPK filenames inside Packs/.
  const fs::path packsDir = exeDir / "Packs";
  for (const auto &desc : CrossDays::CrossDaysGpkCatalog::RetailPacks()) {
    WriteDummyFile(packsDir / desc.filename);
  }

  const auto layout =
      CrossDays::CrossDaysLauncher::DiscoverPortableLayout(exeDir);
  Require(layout.isPortableBuild, "Portable layout must be detected");
  Require(layout.overlayDir == exeDir / "overlay",
          "Canonical overlay/ directory must take precedence");
  Require(layout.englishPatchPath == exeDir / "overlay",
          "overlay/Ex01.gpk must be auto-discovered beside CrossDays.exe");
  Require(layout.ktrfPath == exeDir / "game-assets" / "cross-days.ktnroute",
          "game-assets/cross-days.ktnroute must be auto-discovered");
  Require(layout.stylesAssPath == exeDir / "game-assets" / "styles.ass",
          "game-assets/styles.ass must be auto-discovered");
  Require(layout.packsDir == packsDir,
          "Portable Packs/ folder with 21 GPKs must be auto-discovered");
  Require(layout.documentsDir == exeDir && layout.configDir == exeDir / "Config",
          "Portable documentsDir and Config/ paths mismatch");

  // DiscoverPatchPath must find overlay/Ex01.gpk even for an external Packs dir.
  const fs::path externalPacks = root / "external-retail" / "Packs";
  fs::create_directories(externalPacks);
  const auto discoveredPatch =
      CrossDays::CrossDaysEnglishPatchLayer::DiscoverPatchPath(externalPacks,
                                                               exeDir);
  Require(discoveredPatch == exeDir / "overlay",
          "Integrated overlay/Ex01.gpk must resolve even with external Packs");

  // Incomplete packs folder must fail closed and report missing count.
  const fs::path partialPacks = root / "partial-packs";
  for (std::size_t i = 0; i < 20u; ++i) {
    WriteDummyFile(partialPacks /
                   CrossDays::CrossDaysGpkCatalog::RetailPacks()[i].filename);
  }
  std::string info;
  Require(CrossDays::CrossDaysLauncher::ResolveRetailPacksDir(partialPacks,
                                                              &info)
              .empty(),
          "20/21 GPK folder must be rejected");
  Require(info.find("20/21") != std::string::npos,
          "Incomplete Packs error must report exact found/total count");

  // Accepting parent folder containing Packs/ subdirectory.
  const auto viaParent =
      CrossDays::CrossDaysLauncher::ResolveRetailPacksDir(exeDir, &info);
  Require(viaParent == packsDir,
          "ResolveRetailPacksDir must accept parent folder containing Packs/");
}

void TestLauncherPersistenceAndDisplaySync(const fs::path &root) {
  const fs::path exeDir = root / "sync-app";
  WriteDummyFile(exeDir / "overlay" / "System" / "OPTION" / "DISPLAY.PNG");
  WriteDummyFile(exeDir / "overlay" / "Ex01.gpk");
  WriteDummyFile(exeDir / "game-assets" / "cross-days.ktnroute");
  WriteDummyFile(exeDir / "game-assets" / "styles.ass");

  const fs::path retailPacks = root / "retail-sync" / "Packs";
  for (const auto &desc : CrossDays::CrossDaysGpkCatalog::RetailPacks()) {
    WriteDummyFile(retailPacks / desc.filename);
  }

  const auto layout =
      CrossDays::CrossDaysLauncher::DiscoverPortableLayout(exeDir);
  const fs::path docsDir = root / "sync-docs";
  const fs::path cfgDir = root / "sync-cfg";
  const fs::path settingsPath = cfgDir / "kotonoha-display-settings.json";
  fs::create_directories(docsDir);
  fs::create_directories(cfgDir);

  // Seed an unknown key in Config.DAT to prove Launcher preserves it.
  {
    CrossDays::CrossDaysPersistence p(docsDir, cfgDir);
    CrossDays::CrossDaysConfigData seed;
    seed.values["FutureRetailKey"] = "keep-me";
    seed.values["BgmVolume"] = "5";
    std::string err;
    Require(p.SaveConfigDatAtomic(seed, &err), "Seed Config.DAT: " + err);
  }

  const auto targetPreset = Kotonoha::UpscalePresets().front();
  {
    CrossDays::CrossDaysLauncher launcher(
        layout, docsDir, cfgDir, settingsPath, retailPacks, {},
        layout.ktrfPath, "en",
        CrossDays::CrossDaysLauncher::DefaultFirstRunSettings());
    Require(launcher.PacksValid(), "Launcher must validate 21-GPK Packs dir");
    launcher.SettingsDraft().mode = Kotonoha::WindowMode::Windowed;
    launcher.SettingsDraft().width = 1600;
    launcher.SettingsDraft().height = 900;
    launcher.SettingsDraft().vsync = false;
    launcher.SettingsDraft().upscaling.preset = targetPreset;
    launcher.SettingsDraft().upscaling.factor = 2.0f;
    launcher.SettingsDraft().upscaling.shaderFiles = "stale-custom.glsl";
    launcher.RetailOptionsDraft().bgmVolume = 0.7f;
    launcher.RetailOptionsDraft().autoDrawAlwaysVisible = false;

    std::string err;
    Require(launcher.ApplyAndPersist(&err), "Launcher ApplyAndPersist: " + err);
  }

  // Verify kotonoha-display-settings.json matches in-game Display Options format.
  const auto loaded = Kotonoha::EngineSettings::load(settingsPath.string());
  Require(loaded.mode == Kotonoha::WindowMode::Windowed &&
              loaded.width == 1600 && loaded.height == 900 && !loaded.vsync,
          "Persisted display geometry/vsync mismatch");
  Require(loaded.upscaling.preset == targetPreset &&
              std::abs(loaded.upscaling.factor - 2.0f) < 0.001f &&
              loaded.upscaling.shaderFiles.empty(),
          "Persisted upscaling preset/factor or shaderFiles sanitization failed");
  Require(loaded.assetOverlayName == "cross-days-display-options",
          "Named Display Options overlay entry must be preserved");

  // Verify Config.DAT round-trip + unknown key preservation.
  {
    CrossDays::CrossDaysPersistence p(docsDir, cfgDir);
    CrossDays::CrossDaysConfigData reloaded;
    bool existed = false;
    std::string err;
    Require(p.LoadConfigDat(&reloaded, &existed, &err) && existed,
            "Reload Config.DAT failed: " + err);
    Require(reloaded.values["FutureRetailKey"] == "keep-me",
            "Launcher save must preserve unknown Config.DAT keys");
    Require(reloaded.values["AutoDraw"] == "0",
            "Launcher AutoDraw=false must persist to Config.DAT");
  }

  // Verify remembered dir.txt and ui-lang.txt round-trip.
  Require(CrossDays::CrossDaysLauncher::ReadRememberedPacksDir(cfgDir) ==
              retailPacks,
          "Remembered dir.txt mismatch");
  Require(CrossDays::CrossDaysLauncher::ReadRememberedUiLanguage(cfgDir) == "en",
          "Remembered ui-lang.txt mismatch");
}

} // namespace

int main() {
  try {
    const fs::path tmpRoot =
        fs::temp_directory_path() / "cross-days-launcher-tests";
    std::error_code ec;
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(tmpRoot);

    TestFirstRunDefaults();
    TestPortableLayoutAndEx01Discovery(tmpRoot);
    TestLauncherPersistenceAndDisplaySync(tmpRoot);

    fs::remove_all(tmpRoot, ec);
    std::cout << "[PASS] CrossDaysLauncherTests (all portable layout, Ex01 "
                 "discovery, Display Options sync & Config.DAT checks passed)\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDaysLauncherTests: " << ex.what() << "\n";
    return 1;
  }
}
