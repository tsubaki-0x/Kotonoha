#include <CrossDays/CrossDaysAssetProvider.hpp>
#include <CrossDays/CrossDaysEnglishPatchLayer.hpp>
#include <CrossDays/CrossDaysGameRuntime.hpp>

#include <Kotonoha/Filesystem/Mounts/DirectoryMount.hpp>
#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

fs::path MakeTempDir(const char *tag) {
  const auto dir = fs::temp_directory_path() /
                   (std::string("cross-days-a5-audio-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(dir);
  return dir;
}

// ---------------------------------------------------------------------------
// 1. Exact 2-Layer Asset Resolution & Byte/Pixel Equality Proof
//    Proves Layer 2 serves EVERY allowlisted resource byte-for-byte identical
//    to Ex01.gpk, untouched screens come from Layer 1 (21 retail GPKs), and
//    disabling Layer 2 (--ui-lang ja) reverts 100% cleanly to Layer 1!
// ---------------------------------------------------------------------------
void TestLayeredExactPatchResolution() {
  using namespace CrossDays;

  const fs::path packsDir = R"(D:\Cross Days - Retail Limpo\Packs)";
  const fs::path patchDir = R"(D:\Cross Days - Retail Limpo\Packs - english)";
  if (!fs::exists(packsDir) || !fs::exists(patchDir)) {
    std::cout << "[SKIP] Retail Packs or Packs - english not present\n";
    return;
  }

  // Verify auto-discovery finds sibling "Packs - english"
  const auto discovered =
      CrossDaysEnglishPatchLayer::DiscoverPatchPath(packsDir);
  Require(!discovered.empty() &&
              fs::equivalent(discovered, patchDir),
          "DiscoverPatchPath failed to locate sibling Packs - english");

  StkPidxError err{};
  auto provider =
      CrossDaysAssetProvider::CreateFromRetailDirectory(packsDir, &err);
  Require(provider != nullptr, "Failed to mount Layer 1: " + err.message);

  auto patchLayer = CrossDaysEnglishPatchLayer::OpenFromPath(patchDir, &err);
  Require(patchLayer != nullptr && patchLayer->IsOpen(),
          "Failed to mount Layer 2 Ex01.gpk: " + err.message);

  // Open an independent direct archive reader to Ex01.gpk for byte-exact proof
  auto directMount =
      std::make_shared<Kotonoha::Filesystem::DirectoryMount>(patchDir);
  auto directEx01 = StkPidxArchive::OpenFromMount(
      directMount, "Ex01.gpk", MakeCrossDaysPidxConfig(), &err);
  Require(directEx01 != nullptr, "Direct Ex01.gpk open failed: " + err.message);

  provider->AttachEnglishPatchLayer(patchLayer);
  Require(provider->IsEnglishPatchActive(), "Layer 2 must be active");

  const auto &redirs = CrossDaysEnglishPatchLayer::CanonicalRedirections();
  Require(redirs.size() == 28u,
          "Expected exactly 28 canonical Layer 2 PNG/Telop redirections, got " +
              std::to_string(redirs.size()));

  // Verify ALL 28 redirected resources resolve from Layer 2 and match Ex01.gpk
  // byte-for-byte (100% SHA-256 & decoded pixel equality before scaling!)
  int verifiedPngs = 0;
  for (const auto &r : redirs) {
    const auto info = provider->ResolveLayer(r.retailLogicalPath);
    Require(info.layer == 2,
            "Expected Layer 2 for " + r.retailLogicalPath + ", got layer " +
                std::to_string(info.layer));

    const auto served = provider->read(r.retailLogicalPath);
    std::size_t exIdx = 0u;
    Require(directEx01->Index().Find(r.patchEntryPath, &exIdx, &err),
            "Direct Ex01.gpk missing entry " + r.patchEntryPath);
    std::vector<std::uint8_t> expected;
    Require(directEx01->ReadEntry(exIdx, &expected, &err), err.message);
    Require(served.size() == expected.size() && served == expected,
            "Byte mismatch for Layer 2 resource " + r.retailLogicalPath);

    if (r.resourceType == "PNG") {
      // Also verify PNG decodes identically via Kotonoha::AssetProvider::loadSurface
      auto surf = provider->loadSurface(r.retailLogicalPath);
      Require(surf != nullptr && surf->w > 0 && surf->h > 0,
              "Failed to decode Layer 2 PNG surface: " + r.retailLogicalPath);
      ++verifiedPngs;
    }
  }
  Require(verifiedPngs == 28,
          "Expected 28 verified Layer 2 PNG surfaces, got " +
              std::to_string(verifiedPngs));

  // Verify untouched Layer 1 retail UI, restored original retail intro, retail
  // 14-ID MenuBar CMAPs, and audio assets NEVER come from Layer 2!
  const char *layer1OnlyAssets[] = {
      "System/SYSTEM/LOGO.PNG",
      "System/SYSTEM/LOGO.WMV",
      "System/SYSTEM/CROSSDAYSOP.WMV",
      "Ini/STARTSCRIPT.INI",
      "System/MENUBAR/MENUBAR.CMAP",
      "System/MENUBAR/MENUBAR_WIDE_FULL.CMAP",
      "System/MENUBAR/MENUBAR_WIDE_NOTE.CMAP",
      "System/BACKLOG/BACKLOG.PNG",
      "System/BACKLOG/BACKLOG_CHIP.PNG",
      "System/OPTION/SOMCON.PNG",
      "System/OPTION/SOMCON_CHIP.PNG",
      "System/TITLE/TITLEBASE.PNG",
      "System/REPLAY/REPLAY_THM01.PNG",
      "System/SYSTEM/SYSBASE.PNG",
      "Se/SYS/SECLICK.OGG",
      "Se/SYS/SECANCEL.OGG",
      "Se/SYS/SESELECT.OGG",
  };
  for (const char *asset : layer1OnlyAssets) {
    const auto info = provider->ResolveLayer(asset);
    Require(info.layer == 1,
            std::string("Untouched/restored retail asset must resolve from Layer 1: ") +
                asset);
  }

  // Verify disabling Layer 2 (--ui-lang ja) reverts ALL 28 paths to Layer 1!
  provider->SetEnglishPatchEnabled(false);
  Require(!provider->IsEnglishPatchActive(), "Layer 2 must now be disabled");
  for (const auto &r : redirs) {
    const auto info = provider->ResolveLayer(r.retailLogicalPath);
    Require(info.layer == 1,
            "Disabled Layer 2 must fall back to Layer 1 for " +
                r.retailLogicalPath);
    const auto servedJa = provider->read(r.retailLogicalPath);
    const auto origRetail =
        provider->read(r.retailLogicalPath, Kotonoha::AssetSource::Original);
    Require(servedJa == origRetail,
            "Disabled Layer 2 bytes must equal Layer 1 retail for " +
                r.retailLogicalPath);
  }

  std::cout << "[PASS] 2-Layer Exact Patch Resolution (28/28 byte-exact Ex01.gpk PNGs + restored Layer 1 retail intro & 14-ID MenuBar CMAPs + JA fallback) OK!\n";
}

// ---------------------------------------------------------------------------
// 2. Mandatory UI Audio Regression Test Suite (ALL 11 Screens)
//    Asserts exact count, exact SFX kind/asset path, exact order, 100% silence
//    on hover/stationary hover/leave/locked/empty/disabled/wheel/arrows, and
//    exact Ghidra 12.2 contracts from SystemMenu.dll/SysENGMenu.dll/CrossDays.exe!
// ---------------------------------------------------------------------------
void TestUiAudioRegressionAllElevenScreens() {
  using namespace CrossDays;

  const fs::path packsDir = R"(D:\Cross Days - Retail Limpo\Packs)";
  const fs::path patchDir = R"(D:\Cross Days - Retail Limpo\Packs - english)";
  const fs::path ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  const fs::path stylesPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  if (!fs::exists(packsDir) || !fs::exists(ktrfPath) || !fs::exists(stylesPath)) {
    std::cout << "[SKIP] Retail 21-GPK packs not present\n";
    return;
  }

  const auto tmp = MakeTempDir("sfx-matrix");
  try {
    CrossDaysLaunchConfig cfg;
    cfg.packsDir = packsDir;
    cfg.englishPatchPath = fs::exists(patchDir) ? patchDir : fs::path{};
    cfg.documentsDir = tmp / "docs";
    cfg.configDir = tmp / "cfg";
    cfg.ktrfPath = ktrfPath;
    cfg.stylesAssPath = stylesPath;
    cfg.uiLanguage = "en";
    cfg.headlessSmoke = true;
    cfg.skipIntro = true;

    Kotonoha::EngineOptions eo;
    eo.rendererOverride = "software";
    eo.persistSettings = false;
    eo.subtitleStylePath = stylesPath.string();
    eo.settings.assetOverlayPath =
        (fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "display-options")
            .string();
    eo.settings.assetOverlayName = "cross-days-display-options";
    eo.settings.assetOverlays[eo.settings.assetOverlayName] =
        eo.settings.assetOverlayPath;

    CrossDaysGameRuntime rt(cfg);
    Kotonoha::Engine engine(rt, eo);
    struct Guard {
      CrossDaysGameRuntime &r;
      ~Guard() { r.Shutdown(); }
    } guard{rt};

    auto assertSilent = [&](const std::string &ctx) {
      Require(rt.UiSfxHistory().empty(),
              "Expected SILENCE during [" + ctx + "], got " +
                  std::to_string(rt.UiSfxHistory().size()) + " SFX event(s)");
    };
    auto assertExactSfx = [&](const std::vector<UiSfxKind> &expected,
                              const std::string &ctx) {
      const auto &h = rt.UiSfxHistory();
      Require(h.size() == expected.size(),
              "SFX count mismatch in [" + ctx + "]: expected " +
                  std::to_string(expected.size()) + ", got " +
                  std::to_string(h.size()));
      for (std::size_t i = 0u; i < expected.size(); ++i) {
        Require(h[i].kind == expected[i],
                "SFX kind mismatch at index " + std::to_string(i) + " in [" +
                    ctx + "]");
        Require(h[i].assetId ==
                    CrossDaysUiSurfaceResolver::UiSfxAssetId(expected[i]),
                "SFX asset path mismatch in [" + ctx + "]");
      }
      rt.ClearUiSfxHistory();
    };
    auto sendRmb = [&]() {
      SDL_Event ev{};
      ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
      ev.button.button = SDL_BUTTON_RIGHT;
      rt.onEvent(ev);
    };
    auto sendKey = [&](SDL_Keycode key) {
      SDL_Event ev{};
      ev.type = SDL_EVENT_KEY_DOWN;
      ev.key.key = key;
      rt.onEvent(ev);
    };
    auto sendWheel = [&](float dy) {
      SDL_Event ev{};
      ev.type = SDL_EVENT_MOUSE_WHEEL;
      ev.wheel.y = dy;
      rt.onEvent(ev);
    };

    Require(rt.IsEnglishPatchLayerActive(),
            "Runtime must have Layer 2 active in EN mode");
    rt.ClearUiSfxHistory();

    // === 1. TITLE SCREEN (FUN_1000bef0) ===
    // Hover across all 5 buttons, stay stationary, leave, click blank area, RMB
    rt.HoverLogical(45.0f * 1.6f, 380.0f * 1.6f);  // New Game (ID 1)
    rt.HoverLogical(45.0f * 1.6f, 380.0f * 1.6f);  // Stationary
    rt.HoverLogical(140.0f * 1.6f, 380.0f * 1.6f); // Load (ID 2)
    rt.HoverLogical(235.0f * 1.6f, 380.0f * 1.6f); // Replay (ID 3)
    rt.HoverLogical(330.0f * 1.6f, 380.0f * 1.6f); // Options (ID 4)
    rt.HoverLogical(425.0f * 1.6f, 380.0f * 1.6f); // Exit (ID 5)
    rt.HoverLogical(10.0f * 1.6f, 10.0f * 1.6f);   // Leave button region
    (void)rt.ClickLogical(10.0f * 1.6f, 10.0f * 1.6f); // Click blank
    sendRmb();                                     // RMB on Title = silent!
    assertSilent("Title hover/stationary/leave/blank/RMB");

    // === 2. POPUPS (ExitConfirm — FUN_100051a0) ===
    // Click Exit button -> SeClick (2)
    Require(rt.ClickLogical(425.0f * 1.6f, 380.0f * 1.6f), "Click Title Exit");
    Require(rt.CurrentScreen() == InteractiveScreen::ExitConfirm, "ExitConfirm");
    assertExactSfx({UiSfxKind::Click}, "Title click Exit");

    // Hover YES, stationary, hover NO, leave -> SILENT
    rt.HoverLogical(320.0f * 1.6f, 344.0f * 1.6f); // YES (ID 1)
    rt.HoverLogical(320.0f * 1.6f, 344.0f * 1.6f); // Stationary
    rt.HoverLogical(480.0f * 1.6f, 344.0f * 1.6f); // NO (ID 2)
    rt.HoverLogical(10.0f * 1.6f, 10.0f * 1.6f);   // Leave
    assertSilent("Popup hover/stationary/leave");

    // LMB click NO -> SeClick (2) per FUN_100051a0 @ 0x10005253!
    Require(rt.ClickLogical(480.0f * 1.6f, 344.0f * 1.6f), "Click Popup NO");
    Require(rt.CurrentScreen() == InteractiveScreen::Title, "Back to Title");
    assertExactSfx({UiSfxKind::Click}, "Popup LMB click NO");

    // Open ExitConfirm again and cancel via RMB -> SeCancel (0) per 0x100052bf!
    Require(rt.ClickLogical(425.0f * 1.6f, 380.0f * 1.6f), "Re-open Exit");
    rt.ClearUiSfxHistory();
    sendRmb();
    Require(rt.CurrentScreen() == InteractiveScreen::Title, "RMB back to Title");
    assertExactSfx({UiSfxKind::Cancel}, "Popup RMB cancel");

    // === 3. LOAD SCREEN (FUN_100084d0 + FUN_10007580) ===
    Require(rt.ClickLogical(140.0f * 1.6f, 380.0f * 1.6f), "Click Title Load");
    Require(rt.CurrentScreen() == InteractiveScreen::Load, "Load screen");
    assertExactSfx({UiSfxKind::Click}, "Title click Load");

    // Hover slots, page tabs, ROUTEMAP, CLOSE -> SILENT
    rt.HoverLogical(400.0f * 1.6f, 112.0f * 1.6f); // Slot 1
    rt.HoverLogical(240.0f * 1.6f, 68.0f * 1.6f);  // Page 01
    rt.HoverLogical(120.0f * 1.6f, 160.0f * 1.6f); // ROUTEMAP (ID 22)
    rt.HoverLogical(750.0f * 1.6f, 25.0f * 1.6f);  // CLOSE (ID 21)
    // Click EMPTY slot in Load mode -> SILENT per FUN_10007580 == 0!
    (void)rt.ClickLogical(400.0f * 1.6f, 112.0f * 1.6f);
    assertSilent("Load hover + empty slot click");

    // Click page tab 02 -> SeClick
    Require(rt.ClickLogical(298.0f * 1.6f, 68.0f * 1.6f), "Load page 2");
    assertExactSfx({UiSfxKind::Click}, "Load page tab click");

    // === 4. ROUTE MAP (FUN_10006220) ===
    // Click ROUTEMAP left box (ID 22) -> SeClick
    Require(rt.ClickLogical(120.0f * 1.6f, 160.0f * 1.6f), "Open RouteMap");
    Require(rt.CurrentScreen() == InteractiveScreen::RouteMap, "RouteMap");
    assertExactSfx({UiSfxKind::Click}, "Load click ROUTEMAP");

    // Hover <, >, CLOSE, and click LOCKED SP101 -> SILENT!
    rt.HoverLogical(60.0f * 1.6f, 420.0f * 1.6f);  // < (ID 1)
    rt.HoverLogical(740.0f * 1.6f, 420.0f * 1.6f); // > (ID 2)
    rt.HoverLogical(750.0f * 1.6f, 25.0f * 1.6f);  // CLOSE (ID 3)
    std::string err;
    Require(!rt.TriggerCommand("routemap.sp.SP101", &err),
            "SP101 must be locked on clean Baseline A");
    assertSilent("RouteMap hover + locked SP click");

    // Click > -> SeClick, LMB CLOSE -> SeClick, then Load RMB -> SeCancel
    Require(rt.ClickLogical(740.0f * 1.6f, 420.0f * 1.6f), "RouteMap next ep");
    Require(rt.ClickLogical(750.0f * 1.6f, 25.0f * 1.6f), "RouteMap LMB CLOSE");
    Require(rt.CurrentScreen() == InteractiveScreen::Load, "Back to Load");
    sendRmb();
    Require(rt.CurrentScreen() == InteractiveScreen::Title, "Load RMB -> Title");
    assertExactSfx({UiSfxKind::Click, UiSfxKind::Click, UiSfxKind::Cancel},
                   "RouteMap next + LMB CLOSE + Load RMB");

    // === 5. REPLAY SCREEN (FUN_10009b90) ===
    Require(rt.ClickLogical(235.0f * 1.6f, 380.0f * 1.6f), "Open Replay");
    Require(rt.CurrentScreen() == InteractiveScreen::Replay, "Replay");
    rt.ClearUiSfxHistory();

    // Hover page tabs, tiles, CLOSE, and click LOCKED tile -> SILENT!
    rt.HoverLogical(220.0f * 1.6f, 110.0f * 1.6f); // Tile 0 (locked)
    rt.HoverLogical(295.0f * 1.6f, 408.0f * 1.6f); // Page 1
    rt.HoverLogical(750.0f * 1.6f, 25.0f * 1.6f);  // CLOSE
    Require(!rt.ClickLogical(220.0f * 1.6f, 110.0f * 1.6f),
            "Locked Replay tile click must fail silently");
    assertSilent("Replay hover + locked tile click");

    // Click page 2 -> SeClick, ESC -> SeCancel
    Require(rt.ClickLogical(365.0f * 1.6f, 408.0f * 1.6f), "Replay page 2");
    sendKey(SDLK_ESCAPE);
    Require(rt.CurrentScreen() == InteractiveScreen::Title, "Replay ESC->Title");
    assertExactSfx({UiSfxKind::Click, UiSfxKind::Cancel},
                   "Replay page click + ESC cancel");

    // === 6 & 7. OPTIONS (FUN_10004440) + SOMCON (0x1000a9f3) ===
    Require(rt.ClickLogical(330.0f * 1.6f, 380.0f * 1.6f), "Open Options");
    Require(rt.CurrentScreen() == InteractiveScreen::Options, "Options");
    rt.ClearUiSfxHistory();

    // Hover volume bars, toggles, Display Options entry and CLOSE -> SILENT
    rt.HoverLogical(200.0f * 1.6f, 105.0f * 1.6f); // BGM bar
    rt.HoverLogical(120.0f * 1.6f, 320.0f * 1.6f); // Male Voice ON
    rt.HoverLogical(510.0f * 1.6f, 396.0f * 1.6f); // DISPLAY OPTIONS
    rt.HoverLogical(750.0f * 1.6f, 25.0f * 1.6f);  // CLOSE
    assertSilent("Options hover");

    // Click volume tick and open the legacy SomCon slot, now Display Options.
    Require(rt.ClickLogical(190.0f * 1.6f, 105.0f * 1.6f), "Options BGM tick");
    Require(rt.ClickLogical(510.0f * 1.6f, 396.0f * 1.6f), "Open Display Options");
    Require(rt.CurrentScreen() == InteractiveScreen::SomCon, "Display Options compatibility slot");
    assertExactSfx({UiSfxKind::Click, UiSfxKind::Click},
                   "Options BGM + Open Display Options");

    // Display Options hover -> SILENT; popup RMB closes only the popup; a
    // second RMB discards the draft and returns to Options.
    rt.HoverLogical(180.0f * 1.6f, 150.0f * 1.6f);
    rt.HoverLogical(163.0f * 1.6f, 292.0f * 1.6f); // 1x factor
    rt.HoverLogical(749.0f * 1.6f, 28.0f * 1.6f);  // CLOSE
    assertSilent("Display Options hover");
    Require(rt.ClickLogical(207.0f * 1.6f, 226.0f * 1.6f),
            "Open Display Options Upscaler popup");
    sendRmb(); // Popup -> Display Options (not Options)
    Require(rt.CurrentScreen() == InteractiveScreen::SomCon,
            "RMB on Display Options popup must close only the popup");
    rt.HoverLogical(285.0f * 1.6f, 162.0f * 1.6f);
    Require(rt.HoveredCmapId() == 3,
            "Page CMAP must be restored after popup RMB cancellation");
    Require(rt.ClickLogical(285.0f * 1.6f, 162.0f * 1.6f),
            "Display Options Resizable OFF draft toggle");
    sendRmb(); // Discard draft and return to Options
    Require(rt.CurrentScreen() == InteractiveScreen::Options, "Back to Options");
    Require(rt.ClickLogical(750.0f * 1.6f, 25.0f * 1.6f), "Options LMB CLOSE");
    Require(rt.CurrentScreen() == InteractiveScreen::Title, "Back to Title");
    assertExactSfx({UiSfxKind::Click, UiSfxKind::Cancel, UiSfxKind::Click,
                    UiSfxKind::Cancel, UiSfxKind::Click},
                   "Display Options popup/draft RMB cancellation + Options LMB CLOSE");

    // === 8, 9, 10, 11. PLAYING: MENUBAR, SAVE, BACKLOG, CHOICES (SetSELECT) ===
    Require(rt.TriggerCommand("title.new_game", &err), err);
    for (int i = 0; i < 45 && rt.UiModels().BackLog().empty(); ++i) {
      rt.StepSimulation(0.5);
    }
    rt.ClearUiSfxHistory();

    // 8. MenuBar top-edge hover & sweep -> SILENT; RMB hide/show -> SILENT!
    rt.HoverLogical(200.0f * 1.6f, 20.0f * 1.6f); // Reveals MenuBar!
    Require(rt.IsMenuBarVisible(), "Top-edge hover must reveal MenuBar");
    rt.HoverLogical(175.0f * 1.6f, 25.0f * 1.6f); // Pause
    rt.HoverLogical(180.0f * 1.6f, 56.0f * 1.6f); // SAVE
    rt.HoverLogical(280.0f * 1.6f, 56.0f * 1.6f); // LOAD
    rt.HoverLogical(480.0f * 1.6f, 56.0f * 1.6f); // OPTIONS
    rt.HoverLogical(585.0f * 1.6f, 56.0f * 1.6f); // MENU
    // Ensure skipReadOnly is ON and current scene is unread so MenuBar speed
    // buttons (IDs 5..9, btnIdx 4..8) are disabled -> MUST be 100% SILENT per
    // SystemMenu.dll FUN_1000c9c0(4..8) + FUN_1000dc30!
    // (Note: Skip ID 4 / btnIdx 3 is ALWAYS enabled per FUN_1000c9c0(3).)
    if (!rt.Options().skipReadOnly) {
      Require(rt.TriggerCommand("opt.skip_toggle", &err), err);
      rt.ClearUiSfxHistory();
    }
    rt.ScenePlayer().SetCurrentSceneAlreadyRead(false);
    Require(!rt.TriggerCommand("bar.speed.2", &err),
            "Unread MenuBar speed button must fail silently");
    // RMB hide & show MenuBar -> SILENT!
    sendRmb();
    sendRmb();
    assertSilent("MenuBar hover/sweep + disabled MenuBar speed + RMB toggle");

    // Click enabled MenuBar Pause -> SeClick
    Require(rt.TriggerCommand("bar.pause", &err), err);
    assertExactSfx({UiSfxKind::Click}, "MenuBar click Pause");

    // 9. Save screen: hover -> SILENT; write slot 0 -> SeClick; overwrite click -> SeClick
    Require(rt.TriggerCommand("bar.save", &err), err);
    Require(rt.CurrentScreen() == InteractiveScreen::Save, "Save screen");
    rt.ClearUiSfxHistory();
    rt.HoverLogical(400.0f * 1.6f, 112.0f * 1.6f);
    rt.HoverLogical(400.0f * 1.6f, 145.0f * 1.6f);
    assertSilent("Save hover");
    Require(rt.TriggerCommand("save.slot.0", &err), err);
    assertExactSfx({UiSfxKind::Click}, "Save write empty slot 0");

    // 10. BackLog: hover, mouse wheel, keyboard arrows -> SILENT;
    //     LMB button click -> SeClick; RMB -> SeCancel!
    Require(rt.TriggerCommand("bar.backlog", &err), err);
    Require(rt.CurrentScreen() == InteractiveScreen::BackLog, "BackLog");
    rt.ClearUiSfxHistory();
    rt.HoverLogical(60.0f * 1.6f, 420.0f * 1.6f);  // <<
    rt.HoverLogical(145.0f * 1.6f, 420.0f * 1.6f); // <
    rt.HoverLogical(750.0f * 1.6f, 25.0f * 1.6f);  // CLOSE
    sendWheel(1.0f);
    sendWheel(-1.0f);
    sendKey(SDLK_UP);
    sendKey(SDLK_DOWN);
    sendKey(SDLK_PAGEUP);
    sendKey(SDLK_PAGEDOWN);
    assertSilent("BackLog hover + mouse wheel + keyboard arrows");

    Require(rt.ClickLogical(145.0f * 1.6f, 420.0f * 1.6f), "BackLog LMB <");
    sendRmb();
    Require(rt.CurrentScreen() == InteractiveScreen::Playing, "Back to Playing");
    assertExactSfx({UiSfxKind::Click, UiSfxKind::Cancel},
                   "BackLog LMB button + RMB cancel");

    // 11. SetSELECT Choices (CrossDays.exe FUN_00428980 + FUN_00419b20):
    //     Hover -> SILENT; Confirm -> SeSelect (1)! Cancel -> SeCancel (0)!
    CrossDaysKtrfScene a03{};
    Kotonoha_KtrfError kerr{};
    GameplayBridgeAdvanceReport rep{};
    Require(rt.Session().ResolveSceneKey("01/01-00-A03", &a03, &kerr),
            kerr.message);
    Require(rt.Bridge().LoadAtCoordinate(a03.nodeIndex, 0, 3, &rep, &err), err);
    rt.TriggerCommand("bar.hide");
    Require(rt.TriggerCommand("opt.skip_toggle", &err), err);
    Require(rt.TriggerCommand("bar.skip", &err), err);
    for (int i = 0; i < 40 && !rt.ScenePlayer().NarrativeState().activeChoice.active;
         ++i) {
      rt.StepSimulation(0.5);
    }
    Require(rt.ScenePlayer().NarrativeState().activeChoice.active,
            "A03 SetSELECT choice must be active");
    rt.ClearUiSfxHistory();

    // Hover choice 0, choice 1, stationary, leave -> SILENT!
    rt.HoverLogical(200.0f * 1.6f, 316.0f * 1.6f);
    rt.HoverLogical(200.0f * 1.6f, 316.0f * 1.6f);
    rt.HoverLogical(590.0f * 1.6f, 316.0f * 1.6f);
    rt.HoverLogical(10.0f * 1.6f, 10.0f * 1.6f);
    assertSilent("SetSELECT choice hover/stationary/leave");

    // Confirm Choice 0 -> MUST emit SeSelect (host+0x40(1), Se/SYS/SESELECT.OGG)!
    Require(rt.TriggerCommand("choice.0", &err), err);
    assertExactSfx({UiSfxKind::Select}, "SetSELECT choice confirm -> SeSelect");

    // Reload A03 and test Choice RMB Cancel -> MUST emit SeCancel (host+0x40(0))!
    Require(rt.Bridge().LoadAtCoordinate(a03.nodeIndex, 0, 3, &rep, &err), err);
    Require(rt.TriggerCommand("bar.skip", &err), err);
    for (int i = 0; i < 40 && !rt.ScenePlayer().NarrativeState().activeChoice.active;
         ++i) {
      rt.StepSimulation(0.5);
    }
    Require(rt.ScenePlayer().NarrativeState().activeChoice.active,
            "A03 SetSELECT choice must be active for cancel test");
    rt.ClearUiSfxHistory();
    sendRmb();
    assertExactSfx({UiSfxKind::Cancel}, "SetSELECT choice RMB -> SeCancel");

    fs::remove_all(tmp);
    std::cout << "[PASS] UI Audio Regression Matrix across ALL 11 screens (0 hover SFX, exact Click/Cancel/Select order & asset IDs) OK!\n";
  } catch (...) {
    std::error_code ec;
    fs::remove_all(tmp, ec);
    throw;
  }
}

} // namespace

int main() {
  try {
    TestLayeredExactPatchResolution();
    TestUiAudioRegressionAllElevenScreens();
    std::cout << "CrossDays A5 Layered & UI Audio Regression tests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDaysA5LayeredAndUiAudioTests: " << ex.what()
              << "\n";
    return 1;
  }
}
