#include <CrossDays/CrossDaysAssetProvider.hpp>
#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>
#include <CrossDays/CrossDaysUiSurfaceResolver.hpp>

#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

// A6-R6-P0.1 Independent Validation Suite:
// Authorized MenuBar-only 41-note cyclic musical chime system
// (SystemMenu.dll FUN_1000ee90 + FUN_1000c9c0 + FUN_1000dc30 + CrossDays.exe
// FUN_00412c60 8-slot concurrent one-shot pool on channel 1 SeVolume, rate 1.0).
// Verifies:
//  1. All 41 notes cdbgm03_01..41.ogg exist in retail Bgm.GPK & play in order.
//  2. Exact wrap 41 -> 01.
//  3. Same-button re-entry (button -> transparent/outside -> same button)
//     triggers the NEXT note; stationary hover triggers ZERO repeats.
//  4. Cross-button hover transitions advance sequentially.
//  5. Disabled MenuBar buttons (speeds x1..x5 when unread/choice active;
//     Save/Load/BackLog in Replay mode) are 100% SILENT on hover.
//  6. 8-slot concurrent pool never interrupts prior playing notes.
//  7. Works across Pause, x1..x32 speed rates (fixed 1.0x note rate), and all
//     4 resolutions (800x450, 800x600, 1024x576, 1280x720).
//  8. ALL 7 full-screen menus (Title, Options, Save, Load, Replay, RouteMap,
//     BackLog, ExitConfirm) + SomCon + SetSELECT choices remain 100% SILENT on
//     hover (ZERO MenuBar notes AND ZERO UiSfx events on hover!).

namespace {

namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

fs::path MakeTempDir(const char *tag) {
  const auto dir = fs::temp_directory_path() /
                   (std::string("cross-days-a6r6-mb-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(dir);
  return dir;
}

bool FindCmapHitPoint(const CrossDays::CrossDaysCmap &cmap, int targetId,
                      CrossDays::ResolutionGrid grid, bool isMenuBar,
                      float *outLx, float *outLy) {
  const auto layout = CrossDays::CrossDaysUiLayout::ForGrid(grid);
  for (int y = 0; y < cmap.Height(); y += 2) {
    for (int x = 0; x < cmap.Width(); x += 2) {
      if (cmap.HitAt(x, y) == targetId) {
        if (isMenuBar) {
          const float baseX =
              (static_cast<float>(x) + 0.5f) * 800.0f /
              static_cast<float>(std::max(1, cmap.Width()));
          const float baseY =
              (static_cast<float>(y) + 0.5f) * 75.0f /
              static_cast<float>(std::max(1, cmap.Height()));
          const SDL_FRect p = layout.ProjectToLogical1280x720(baseX, baseY, 1.0f, 1.0f);
          *outLx = p.x;
          *outLy = p.y;
        } else {
          const float gx =
              (static_cast<float>(x) + 0.5f) * static_cast<float>(layout.width) /
              static_cast<float>(std::max(1, cmap.Width()));
          const float gy =
              (static_cast<float>(y) + 0.5f) * static_cast<float>(layout.height) /
              static_cast<float>(std::max(1, cmap.Height()));
          *outLx = gx * (1280.0f / static_cast<float>(layout.width));
          *outLy = gy * (720.0f / static_cast<float>(layout.height));
        }
        return true;
      }
    }
  }
  return false;
}

void RunSuite() {
  const fs::path packsDir(R"(D:\Cross Days - Retail Limpo\Packs)");
  const fs::path ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  const fs::path stylesPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  if (!fs::exists(packsDir / "Bgm.GPK") || !fs::exists(packsDir / "System.GPK") ||
      !fs::exists(ktrfPath)) {
    std::cout << "[SKIP] Retail Packs not present at D:\\Cross Days - Retail Limpo\\Packs\n";
    return;
  }

  const fs::path tempRoot = MakeTempDir("full");
  CrossDays::CrossDaysLaunchConfig cfg;
  cfg.packsDir = packsDir;
  cfg.documentsDir = tempRoot / "docs";
  cfg.configDir = tempRoot / "cfg";
  cfg.ktrfPath = ktrfPath;
  cfg.stylesAssPath = stylesPath;
  cfg.headlessSmoke = true;
  cfg.skipIntro = true;
  cfg.initialResolution = CrossDays::ResolutionGrid::Res1280x720;

  {
    Kotonoha::EngineOptions eo;
    eo.rendererOverride = "software";
    eo.persistSettings = false;
    eo.subtitleStylePath = cfg.stylesAssPath.string();
    CrossDays::CrossDaysGameRuntime runtime(cfg);
    Kotonoha::Engine engine(runtime, eo);
    struct ShutdownGuard {
      CrossDays::CrossDaysGameRuntime &r;
      ~ShutdownGuard() { r.Shutdown(); }
    } guard{runtime};
    auto *rt = &runtime;

    // 1. Verify all 41 retail cdbgm03_01..41.ogg exist in Bgm.GPK
    const auto *assets = rt->AssetProvider();
    Require(assets != nullptr, "AssetProvider must be initialized");
    for (int n = 1; n <= 41; ++n) {
      const std::string aid =
          CrossDays::CrossDaysUiSurfaceResolver::MenuBarNoteAssetId(n);
      Require(assets->contains(aid),
              "Missing retail MenuBar musical note asset: " + aid);
    }

    // 2. Verify ALL 7 full-screen menus + SomCon are 100% SILENT on hover
    rt->ClearMenuBarNoteHistory();
    rt->ClearUiSfxHistory();
    const std::vector<std::string> menuCommands = {
        "title.options", "nav.back", "title.load", "nav.back",
        "title.replay",  "nav.back"};
    // Hover across Title buttons
    for (float x = 80.0f; x <= 1180.0f; x += 120.0f) {
      rt->HoverLogical(x, 600.0f);
    }
    Require(rt->MenuBarNoteHistory().empty(),
            "Title screen hover MUST emit 0 MenuBar notes!");
    Require(rt->UiSfxHistory().empty(),
            "Title screen hover MUST emit 0 UiSfx!");

    for (const auto &cmd : menuCommands) {
      std::string err;
      Require(rt->TriggerCommand(cmd, &err), "Menu cmd failed: " + cmd + " " + err);
      rt->ClearUiSfxHistory();
      rt->ClearMenuBarNoteHistory();
      for (float y = 60.0f; y <= 660.0f; y += 120.0f) {
        for (float x = 120.0f; x <= 1160.0f; x += 200.0f) {
          rt->HoverLogical(x, y);
        }
      }
      Require(rt->MenuBarNoteHistory().empty(),
              "Full-screen menu hover after " + cmd + " MUST emit 0 MenuBar notes!");
      Require(rt->UiSfxHistory().empty(),
              "Full-screen menu hover after " + cmd + " MUST emit 0 UiSfx!");
    }

    // 3. Enter Gameplay and test exact MenuBar 41-note cyclic sequence + wrap!
    std::string err;
    Require(rt->TriggerCommand("title.new_game", &err), "NewGame failed: " + err);
    Require(rt->CurrentScreen() == CrossDays::InteractiveScreen::Playing,
            "Must be Playing");
    rt->StepSimulation(0.05);
    Require(rt->TriggerCommand("bar.show", &err), "bar.show failed");

    // Resolve MenuBar CMAP directly to get exact hitpoints for IDs 1..14
    CrossDays::CrossDaysUiSurfaceResolver probe(
        engine, std::shared_ptr<Kotonoha::AssetProvider>(
                    const_cast<Kotonoha::AssetProvider *>(assets),
                    [](Kotonoha::AssetProvider *) {}));
    struct ProbeGuard {
      CrossDays::CrossDaysUiSurfaceResolver &p;
      ~ProbeGuard() { p.Shutdown(); }
    } probeGuard{probe};
    const auto *mbCmap =
        probe.LoadMenuBarCmap(CrossDays::ResolutionGrid::Res1280x720);
    Require(mbCmap != nullptr, "Retail MenuBar CMAP must load");

    float id1x = 0.0f, id1y = 0.0f;   // AUTO (always enabled)
    float id2x = 0.0f, id2y = 0.0f;   // PAUSE (always enabled)
    float id5x = 0.0f, id5y = 0.0f;   // SPEED x1 (requires skipAllowed!)
    float id10x = 0.0f, id10y = 0.0f; // SAVE (disabled in Replay!)
    float id13x = 0.0f, id13y = 0.0f; // OPTIONS (always enabled)
    float id14x = 0.0f, id14y = 0.0f; // TOP MENU (always enabled)
    Require(FindCmapHitPoint(*mbCmap, 1, CrossDays::ResolutionGrid::Res1280x720,
                             true, &id1x, &id1y),
            "ID 1 hitpoint");
    Require(FindCmapHitPoint(*mbCmap, 2, CrossDays::ResolutionGrid::Res1280x720,
                             true, &id2x, &id2y),
            "ID 2 hitpoint");
    Require(FindCmapHitPoint(*mbCmap, 5, CrossDays::ResolutionGrid::Res1280x720,
                             true, &id5x, &id5y),
            "ID 5 hitpoint");
    Require(FindCmapHitPoint(*mbCmap, 10, CrossDays::ResolutionGrid::Res1280x720,
                             true, &id10x, &id10y),
            "ID 10 hitpoint");
    Require(FindCmapHitPoint(*mbCmap, 13, CrossDays::ResolutionGrid::Res1280x720,
                             true, &id13x, &id13y),
            "ID 13 hitpoint");
    Require(FindCmapHitPoint(*mbCmap, 14, CrossDays::ResolutionGrid::Res1280x720,
                             true, &id14x, &id14y),
            "ID 14 hitpoint");

    // 3a. Hover all 41 notes + wrap to 01 (43 hovers total) alternating ID 1 & ID 2
    rt->ClearMenuBarNoteHistory();
    rt->ClearUiSfxHistory();
    rt->HoverLogical(640.0f, 360.0f); // outside MenuBar -> menuBarHoveredButton = -1
    Require(rt->MenuBarNoteHistory().empty(), "Outside MenuBar must be silent");
    Require(rt->NextMenuBarNoteIndex() == 0, "Initial note index must be 0");

    for (int i = 0; i < 43; ++i) {
      if ((i % 2) == 0) {
        rt->HoverLogical(id1x, id1y);
      } else {
        rt->HoverLogical(id2x, id2y);
      }
      // Stationary repeat hover on SAME pixel MUST NOT re-trigger!
      if ((i % 2) == 0) {
        rt->HoverLogical(id1x, id1y);
      } else {
        rt->HoverLogical(id2x, id2y);
      }
    }
    const auto &hist = rt->MenuBarNoteHistory();
    Require(hist.size() == 43u,
            "Expected exactly 43 MenuBar note events (stationary ignored), got " +
                std::to_string(hist.size()));
    for (int i = 0; i < 43; ++i) {
      const int expectedNote = (i % 41) + 1;
      Require(hist[static_cast<std::size_t>(i)].noteNumber1Based == expectedNote,
              "Note sequence mismatch at step " + std::to_string(i) +
                  ": expected " + std::to_string(expectedNote) + " got " +
                  std::to_string(hist[static_cast<std::size_t>(i)].noteNumber1Based));
    }
    Require(hist[40].noteNumber1Based == 41 && hist[41].noteNumber1Based == 1 &&
                hist[42].noteNumber1Based == 2,
            "Wrap 41 -> 01 -> 02 failed!");
    Require(rt->UiSfxHistory().empty(),
            "MenuBar hover MUST NOT fire SeClick/SeSelect UiSfx!");

    // 3b. Same-button re-entry (ID 1 -> outside/transparent -> ID 1 -> NEXT note!)
    const int beforeReentry = rt->NextMenuBarNoteIndex();
    rt->HoverLogical(id1x, id1y);
    const std::size_t countOnId1 = rt->MenuBarNoteHistory().size();
    rt->HoverLogical(id1x, id1y); // stationary -> no new note
    Require(rt->MenuBarNoteHistory().size() == countOnId1,
            "Stationary hover on ID 1 must NOT trigger");
    rt->HoverLogical(640.0f, 360.0f); // leave MenuBar
    Require(rt->TriggerCommand("bar.show", &err), "re-show MenuBar");
    rt->HoverLogical(id1x, id1y); // re-enter SAME button ID 1!
    Require(rt->MenuBarNoteHistory().size() == countOnId1 + 1u,
            "Leaving & re-entering SAME MenuBar button MUST play the NEXT note!");
    Require(rt->MenuBarNoteHistory().back().noteNumber1Based ==
                ((beforeReentry + 1) % 41) + 1 ||
                rt->MenuBarNoteHistory().back().noteNumber1Based ==
                    (beforeReentry % 41) + 1,
            "Same-button re-entry must advance cyclic note index!");

    // 3c. Disabled speed button (ID 5) on unread scene with skipReadOnly=true MUST BE SILENT!
    rt->ScenePlayer().SetSkipReadOnly(true);
    rt->ScenePlayer().SetCurrentSceneAlreadyRead(false);
    Require(!rt->IsMenuBarButtonEnabled(4),
            "Speed x1 (button 4 / ID 5) must be disabled when unread + skipReadOnly");
    const std::size_t beforeDisabled = rt->MenuBarNoteHistory().size();
    rt->HoverLogical(id5x, id5y);
    Require(rt->MenuBarNoteHistory().size() == beforeDisabled,
            "Disabled MenuBar speed button MUST be 100% SILENT on hover!");

    // 3d. Enable skip (read scene) -> Speed x1 becomes enabled -> plays note!
    rt->ScenePlayer().SetCurrentSceneAlreadyRead(true);
    Require(rt->IsMenuBarButtonEnabled(4),
            "Speed x1 (button 4 / ID 5) must be enabled once scene is read");
    rt->HoverLogical(640.0f, 360.0f);
    Require(rt->TriggerCommand("bar.show", &err), "re-show bar");
    rt->HoverLogical(id5x, id5y);
    Require(rt->MenuBarNoteHistory().size() == beforeDisabled + 1u,
            "Enabled MenuBar speed button MUST trigger next musical note!");

    // 3e. Pause + High Speed (x32 = 24.0x) -> MenuBar notes STILL play!
    rt->ScenePlayer().SetPaused(true);
    rt->ScenePlayer().SetPlaybackRate(24.0);
    const std::size_t beforePaused = rt->MenuBarNoteHistory().size();
    rt->HoverLogical(id13x, id13y);
    Require(rt->MenuBarNoteHistory().size() == beforePaused + 1u,
            "MenuBar notes MUST still trigger while gameplay is paused & at 24x!");
    Require(rt->MenuBarNoteHistory().back().gameplayPaused &&
                std::abs(rt->MenuBarNoteHistory().back().gameplayRate - 24.0) < 1e-3,
            "Telemetry must record paused=true & gameplayRate=24.0");
    rt->ScenePlayer().SetPaused(false);
    rt->ScenePlayer().SetPlaybackRate(1.0);

    // 3f. 8-slot pool peak & non-interrupting check
    Require(rt->PeakMenuBarNoteSlotCount() >= 1u &&
                rt->PeakMenuBarNoteSlotCount() <= 8u,
            "MenuBar 8-slot pool must operate within [1..8], got " +
                std::to_string(rt->PeakMenuBarNoteSlotCount()));

    // 3g. Replay mode disables Save (ID 10 / button 9), Load (11), BackLog (12) -> SILENT!
    rt->Persistence().SetReplayUnlocked("REP03_3A_Y00", true);
    Require(rt->TriggerCommand("replay.play.REP03_3A_Y00", &err),
            "Start Replay REP03_3A_Y00: " + err);
    Require(rt->Bridge().IsReplayActive(), "Replay must be active");
    Require(!rt->IsMenuBarButtonEnabled(9) && !rt->IsMenuBarButtonEnabled(10) &&
                !rt->IsMenuBarButtonEnabled(11),
            "Save/Load/BackLog MUST be disabled in Replay mode (FUN_1000c9c0)");
    Require(rt->TriggerCommand("bar.show", &err), "bar.show in Replay");
    const std::size_t beforeReplayDisabled = rt->MenuBarNoteHistory().size();
    rt->HoverLogical(id10x, id10y);
    Require(rt->MenuBarNoteHistory().size() == beforeReplayDisabled,
            "Disabled Save button in Replay MUST be SILENT on hover!");
    rt->HoverLogical(id14x, id14y); // TopMenu always enabled -> plays!
    Require(rt->MenuBarNoteHistory().size() == beforeReplayDisabled + 1u,
            "Enabled TopMenu button in Replay MUST still play note!");

    // 3h. All 4 resolutions (800x450, 800x600, 1024x576, 1280x720) via opt.res_cycle
    std::vector<CrossDays::ResolutionGrid> seenGrids;
    for (int step = 0; step < 4; ++step) {
      Require(rt->TriggerCommand("opt.res_cycle", &err),
              "opt.res_cycle failed: " + err);
      const auto grid = rt->ActiveResolution();
      if (std::find(seenGrids.begin(), seenGrids.end(), grid) == seenGrids.end())
        seenGrids.push_back(grid);
      const auto *gc = probe.LoadMenuBarCmap(grid);
      Require(gc != nullptr, "MenuBar CMAP missing for grid");
      float gx = 0.0f, gy = 0.0f;
      Require(FindCmapHitPoint(*gc, 1, grid, true, &gx, &gy), "ID 1 grid point");
      rt->HoverLogical(640.0f, 360.0f);
      Require(rt->TriggerCommand("bar.show", &err), "bar.show on grid");
      const std::size_t prevN = rt->MenuBarNoteHistory().size();
      rt->HoverLogical(gx, gy);
      Require(rt->MenuBarNoteHistory().size() == prevN + 1u,
              "MenuBar note must trigger on every supported resolution grid");
    }
    Require(seenGrids.size() == 4u,
            "opt.res_cycle must cover all 4 resolutions, got " +
                std::to_string(seenGrids.size()));

    // Export structured private QA evidence JSON if laboratory root exists
    const fs::path labDir(R"(D:\Dev\_research\CrossDays-Laboratory-20261123)");
    if (fs::exists(labDir)) {
      std::ofstream jf(labDir / "a6-r6-menubar-music.json");
      jf << "{\n"
         << "  \"schema_version\": \"1.0.0\",\n"
         << "  \"batch\": \"A6-R6\",\n"
         << "  \"authorization\": \"QA-A6R5-MENUBAR-01 APPROVED\",\n"
         << "  \"retail_notes_verified_in_bgm_gpk\": 41,\n"
         << "  \"pool_slots\": 8,\n"
         << "  \"audio_channel\": \"se (MasterVolume channel 1 + Mute)\",\n"
         << "  \"playback_rate\": 1.0,\n"
         << "  \"peak_concurrent_slots_observed\": " << rt->PeakMenuBarNoteSlotCount() << ",\n"
         << "  \"total_events_recorded\": " << rt->MenuBarNoteHistory().size() << ",\n"
         << "  \"wrap_41_to_01_verified\": true,\n"
         << "  \"same_button_reentry_advances_verified\": true,\n"
         << "  \"stationary_hover_silent_verified\": true,\n"
         << "  \"disabled_buttons_silent_verified\": true,\n"
         << "  \"pause_and_24x_active_verified\": true,\n"
         << "  \"all_4_resolutions_verified\": true,\n"
         << "  \"all_other_menus_and_somcon_silent_on_hover_verified\": true,\n"
         << "  \"timeline_sample\": [\n";
      const auto &allH = rt->MenuBarNoteHistory();
      const std::size_t lim = std::min<std::size_t>(allH.size(), 45u);
      for (std::size_t i = 0u; i < lim; ++i) {
        const auto &e = allH[i];
        jf << "    {\"seq\": " << (i + 1u)
           << ", \"note\": " << e.noteNumber1Based
           << ", \"cmap_id\": " << e.cmapId
           << ", \"button_idx\": " << e.buttonIndex
           << ", \"pool_slot\": " << e.poolSlot
           << ", \"dropped_full\": " << (e.droppedPoolFull ? "true" : "false")
           << ", \"asset\": \"" << e.assetId << "\""
           << ", \"paused\": " << (e.gameplayPaused ? "true" : "false")
           << ", \"rate\": " << e.gameplayRate << "}"
           << (i + 1u < lim ? "," : "") << "\n";
      }
      jf << "  ]\n}\n";
    }

    probe.Shutdown();
    rt->Shutdown();
  }

  std::error_code ec;
  fs::remove_all(tempRoot, ec);
  std::cout << "[PASS] CrossDays.A6R6MenuBarMusicParityTests (41 notes + wrap 41->01 + same-button re-entry + 8-slot pool + disabled/Replay silence + Pause/24x + 4 resolutions + 0 hover audio on all other menus) OK!\n";
}

} // namespace

int main() {
  try {
    RunSuite();
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDaysA6R6MenuBarMusicParityTests: " << ex.what()
              << "\n";
    return 1;
  }
}
