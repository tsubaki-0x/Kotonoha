#include <CrossDays/CrossDaysAssetProvider.hpp>
#include <CrossDays/CrossDaysEnglishUiPrototype.hpp>
#include <CrossDays/CrossDaysLocalization.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>
#include <CrossDays/CrossDaysSpeakerRegistry.hpp>

#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/Runtime.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace CrossDays;
namespace fs = std::filesystem;

std::string JsonEscape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 4u);
  for (char ch : s) {
    if (ch == '\\' || ch == '"')
      out.push_back('\\');
    else if (ch == '\n') {
      out += "\\n";
      continue;
    } else if (ch == '\r')
      continue;
    out.push_back(ch);
  }
  return out;
}

bool SaveFrameBmp(Kotonoha::RendererRef renderer, const fs::path &outPath) {
  Kotonoha::SurfacePtr surf(SDL_RenderReadPixels(&renderer, nullptr));
  if (!surf)
    return false;
  fs::create_directories(outPath.parent_path());
  return SDL_SaveBMP(surf.get(), outPath.string().c_str());
}

struct SceneQaResult {
  std::string scenePath;
  bool loaded = false;
  bool videoFrameObserved = false;
  double videoDurationObserved = -1.0;
  bool bgObserved = false;
  bool bgmObserved = false;
  bool voiceObserved = false;
  std::size_t maxSeChannels = 0;
  bool fadeObserved = false;
  bool choiceObserved = false;
  bool subtitleObserved = false;
  std::string observedSpeakerId;
  std::string observedAssStyle;
  double maxSubtitleDriftSeconds = 0.0;
  std::size_t mediaErrors = 0;
  std::map<std::string, std::size_t> executedCounts;
  std::map<std::string, std::size_t> unimplementedCounts;
  SceneTransitionKind finalTransition = SceneTransitionKind::None;
  std::vector<std::string> capturedFiles;
  std::string error;
};

SceneQaResult RunHeadlessSceneQa(CrossDaysScenePlayer &player,
                                 Kotonoha::RendererRef renderer,
                                 const std::string &scenePath,
                                 const std::string &tag,
                                 const fs::path &captureDir) {
  SceneQaResult r;
  r.scenePath = scenePath;
  if (!player.LoadSceneFromProvider(scenePath, &r.error))
    return r;
  r.loaded = true;

  // Deterministic sampling across key scene moments:
  //  - Advance through opening 3.0s at exact 24Hz (72 ticks)
  //  - Sample first subtitle, first video, fade, and choice moments if later
  std::vector<double> probeTimes = {0.0, 0.5, 1.5, 2.5};
  const auto &cues = player.Subtitles().BoundCues();
  if (!cues.empty())
    probeTimes.push_back(cues.front().startSeconds + 0.25);
  const auto &fades = player.Subtitles().FadeIntervals();
  if (!fades.empty())
    probeTimes.push_back(0.5 * (fades.front().startSeconds +
                                fades.front().endSeconds));
  // Probe near scene end to validate SetSELECT / [Next] termination cleanly.
  if (player.DurationSeconds() > 3.5) {
    probeTimes.push_back(std::max(0.0, player.DurationSeconds() - 1.5));
    probeTimes.push_back(player.DurationSeconds());
  }
  std::sort(probeTimes.begin(), probeTimes.end());

  // Phase 1: Real continuous 24Hz stepping over the first 2.0s (48 frames).
  for (int i = 0; i < 48 && !player.IsFinished(); ++i) {
    player.Advance(renderer, 1.0 / 24.0);
    player.Render(renderer, 1.0f);
    const auto tel = player.SnapshotTelemetry();
    if (tel.videoHasFrame) {
      r.videoFrameObserved = true;
      r.videoDurationObserved = std::max(r.videoDurationObserved,
                                         tel.videoDurationSeconds);
    }
    if (tel.bgActive)
      r.bgObserved = true;
    if (tel.bgmActive)
      r.bgmObserved = true;
    if (tel.voiceActive)
      r.voiceObserved = true;
    r.maxSeChannels = std::max(r.maxSeChannels, tel.activeSeChannels);
    if (tel.fadeAlpha > 0.01f)
      r.fadeObserved = true;
    if (tel.choiceActive)
      r.choiceObserved = true;
    if (!tel.activeCanonicalSpeakerId.empty()) {
      r.subtitleObserved = true;
      if (r.observedSpeakerId.empty()) {
        r.observedSpeakerId = tel.activeCanonicalSpeakerId;
        r.observedAssStyle = tel.activeAssStyle;
      }
    }
    r.maxSubtitleDriftSeconds =
        std::max(r.maxSubtitleDriftSeconds, tel.maxSubtitleDriftSeconds);
  }

  // Phase 2: Targeted seeks to capture representative private visual QA frames
  // (video+dialogue, fade, choice, end transition) without exporting dialogue
  // text to the repository.
  int snapIdx = 0;
  for (double t : probeTimes) {
    player.Seek(renderer, t);
    player.Advance(renderer, 1.0 / 24.0);
    player.Render(renderer, 1.0f);
    const auto tel = player.SnapshotTelemetry();
    if (tel.videoHasFrame) {
      r.videoFrameObserved = true;
      r.videoDurationObserved = std::max(r.videoDurationObserved,
                                         tel.videoDurationSeconds);
    }
    if (tel.bgActive)
      r.bgObserved = true;
    if (tel.bgmActive)
      r.bgmObserved = true;
    if (tel.voiceActive)
      r.voiceObserved = true;
    r.maxSeChannels = std::max(r.maxSeChannels, tel.activeSeChannels);
    if (tel.fadeAlpha > 0.01f)
      r.fadeObserved = true;
    if (tel.choiceActive)
      r.choiceObserved = true;
    if (!tel.activeCanonicalSpeakerId.empty()) {
      r.subtitleObserved = true;
      if (r.observedSpeakerId.empty()) {
        r.observedSpeakerId = tel.activeCanonicalSpeakerId;
        r.observedAssStyle = tel.activeAssStyle;
      }
    }
    r.maxSubtitleDriftSeconds =
        std::max(r.maxSubtitleDriftSeconds, tel.maxSubtitleDriftSeconds);

    if (!captureDir.empty() && snapIdx < 3 &&
        (tel.videoHasFrame || tel.bgActive || !tel.activeCanonicalSpeakerId.empty())) {
      const fs::path bmp =
          captureDir / (tag + "_snap" + std::to_string(snapIdx) + ".bmp");
      if (SaveFrameBmp(renderer, bmp))
        r.capturedFiles.push_back(bmp.string());
      ++snapIdx;
    }
  }

  const auto finalTel = player.SnapshotTelemetry();
  r.mediaErrors = finalTel.mediaErrorCount;
  r.executedCounts = finalTel.executedCommandCounts;
  r.unimplementedCounts = finalTel.unimplementedCommandCounts;
  r.finalTransition = finalTel.transitionKind;
  player.Stop(false);
  return r;
}

} // namespace

// Standalone isolated audiovisual scene QA prototype (A4-M3A).
// Explicitly NOT a playable Cross Days port: loads explicitly selected ORS
// scenes from the 21 untouched retail GPKs in read-only mode to verify real
// Kotonoha FFmpeg video, OGG audio, FadeScene, and libass ASS subtitles.
int main(int argc, char **argv) {
  std::cout << "=== Cross Days — Isolated Scene Prototype (A4-M3 QA — NOT a "
               "playable port) ===\n";

  fs::path retailDir;
  fs::path stylesPath;
  fs::path captureDir;
  std::vector<std::string> scenes;

  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    if (arg == "--retail-dir" && i + 1 < argc)
      retailDir = argv[++i];
    else if (arg == "--styles" && i + 1 < argc)
      stylesPath = argv[++i];
    else if (arg == "--headless-qa" && i + 1 < argc)
      captureDir = argv[++i];
    else if (arg == "--scene" && i + 1 < argc)
      scenes.emplace_back(argv[++i]);
  }

  if (retailDir.empty() || stylesPath.empty()) {
    std::cerr << "Usage: CrossDaysScenePrototype --retail-dir <retail-root> "
                 "--styles <styles.ass> --headless-qa <private-dir> "
                 "[--scene Script/01/01-00-A00.ORS ...]\n";
    return 2;
  }
  if (scenes.empty()) {
    scenes = {
        "Script/01/01-00-A00.ORS", // Video + dialogue + voice + SE + BG
        "Script/01/01-00-A01.ORS", // BlackFade + BGM + video + voice + SE + BG
        "Script/01/01-00-A03.ORS", // SetSELECT choice + video + BGM + voice + SE
        "Script/01/01-00-A12.ORS", // Compact choice + BGM + BG + voice + dialogue
    };
  }

  try {
    StkPidxError gpkErr;
    auto provider =
        CrossDaysAssetProvider::CreateFromRetailDirectory(retailDir, &gpkErr);
    if (!provider) {
      std::cerr << "Failed to mount 21 retail GPKs: " << gpkErr.message << "\n";
      return 1;
    }
    std::shared_ptr<Kotonoha::AssetProvider> sharedProvider(provider.release());

    Kotonoha::EngineOptions options;
    options.rendererOverride = "software";
    options.persistSettings = false;
    options.subtitleStylePath = stylesPath.string();
    Kotonoha::Runtime runtime("Cross Days Isolated Scene Prototype (A4-M3 QA)",
                              "0.3", "org.kotonoha.crossdays.scene-prototype");
    Kotonoha::Engine engine(runtime, options);

    CrossDaysSpeakerRegistry speakers;
    NullReadOnlyPersistence persistence;
    CrossDaysScenePlayer player(engine, sharedProvider, speakers, nullptr,
                                &persistence);

    auto &renderer = engine.GetRenderer();
    std::vector<SceneQaResult> results;
    for (std::size_t i = 0u; i < scenes.size(); ++i) {
      results.push_back(RunHeadlessSceneQa(
          player, renderer, scenes[i], "scene" + std::to_string(i + 1u),
          captureDir));
    }

    // Also run A4-M3B Native English UI Prototype QA against real System.GPK
    // CMAPs (Title, Options, Exit, MenuBar incl. hitbox ID 12) when mounted.
    CrossDaysEnglishUiPrototype uiProto(engine, sharedProvider);
    const auto &titleLay = uiProto.LayoutFor(UiScreenMode::Title);
    const auto &optLay = uiProto.LayoutFor(UiScreenMode::Options);
    const auto &exitLay = uiProto.LayoutFor(UiScreenMode::ExitConfirm);
    const auto &barLay = uiProto.LayoutFor(UiScreenMode::InSceneWithMenuBar);
    const bool menuBarHasId12 =
        std::find(barLay.cmapUniqueIds.begin(), barLay.cmapUniqueIds.end(),
                  12u) != barLay.cmapUniqueIds.end();

    if (!captureDir.empty()) {
      uiProto.Render(renderer);
      SaveFrameBmp(renderer, captureDir / "ui_title_en.bmp");
      uiProto.TriggerAction("title.options");
      uiProto.Render(renderer);
      SaveFrameBmp(renderer, captureDir / "ui_options_en.bmp");
      uiProto.TriggerAction("opt.back");
      uiProto.TriggerAction("title.exit");
      uiProto.Render(renderer);
      SaveFrameBmp(renderer, captureDir / "ui_exit_en.bmp");
      uiProto.TriggerAction("exit.no");
      uiProto.TriggerAction("title.new_game");
      uiProto.Render(renderer);
      SaveFrameBmp(renderer, captureDir / "ui_menubar_en.bmp");
    }

    // Emit metadata-only telemetry JSON (ZERO dialogue text exported!).
    std::ostringstream json;
    json << "{\n  \"prototype_label\": \"Cross Days Isolated Scene & English UI "
            "Prototype (A4-M3A+M3B — NOT a playable port)\",\n  \"scenes\": [\n";
    bool allOk = true;
    for (std::size_t i = 0u; i < results.size(); ++i) {
      const auto &r = results[i];
      if (!r.loaded || r.mediaErrors != 0u)
        allOk = false;
      json << "    {\n";
      json << "      \"scene\": \"" << JsonEscape(r.scenePath) << "\",\n";
      json << "      \"loaded\": " << (r.loaded ? "true" : "false") << ",\n";
      json << "      \"video_frame_observed\": "
           << (r.videoFrameObserved ? "true" : "false") << ",\n";
      json << "      \"video_duration_sec\": " << r.videoDurationObserved
           << ",\n";
      json << "      \"bg_observed\": " << (r.bgObserved ? "true" : "false")
           << ",\n";
      json << "      \"bgm_observed\": " << (r.bgmObserved ? "true" : "false")
           << ",\n";
      json << "      \"voice_observed\": "
           << (r.voiceObserved ? "true" : "false") << ",\n";
      json << "      \"max_se_channels\": " << r.maxSeChannels << ",\n";
      json << "      \"fade_observed\": "
           << (r.fadeObserved ? "true" : "false") << ",\n";
      json << "      \"choice_observed\": "
           << (r.choiceObserved ? "true" : "false") << ",\n";
      json << "      \"subtitle_observed\": "
           << (r.subtitleObserved ? "true" : "false") << ",\n";
      json << "      \"sample_speaker_id\": \""
           << JsonEscape(r.observedSpeakerId) << "\",\n";
      json << "      \"sample_ass_style\": \"" << JsonEscape(r.observedAssStyle)
           << "\",\n";
      json << "      \"max_subtitle_drift_sec\": " << r.maxSubtitleDriftSeconds
           << ",\n";
      json << "      \"media_errors\": " << r.mediaErrors << ",\n";
      json << "      \"captured_private_frames\": " << r.capturedFiles.size()
           << ",\n";
      json << "      \"executed_commands\": {";
      bool first = true;
      for (const auto &[k, v] : r.executedCounts) {
        if (!first)
          json << ", ";
        first = false;
        json << "\"" << JsonEscape(k) << "\": " << v;
      }
      json << "},\n";
      json << "      \"unimplemented_commands\": {";
      first = true;
      for (const auto &[k, v] : r.unimplementedCounts) {
        if (!first)
          json << ", ";
        first = false;
        json << "\"" << JsonEscape(k) << "\": " << v;
      }
      json << "}\n";
      json << "    }" << (i + 1u < results.size() ? "," : "") << "\n";
    }
    json << "  ],\n";
    json << "  \"english_ui_prototype_m3b\": {\n";
    json << "    \"ui_locale\": \"" << JsonEscape(uiProto.Catalog().Locale())
         << "\",\n";
    json << "    \"title_cmap_loaded\": "
         << (titleLay.loadedRetailCmap ? "true" : "false") << ",\n";
    json << "    \"title_cmap_asset\": \"" << JsonEscape(titleLay.cmapAssetId)
         << "\",\n";
    json << "    \"options_cmap_loaded\": "
         << (optLay.loadedRetailCmap ? "true" : "false") << ",\n";
    json << "    \"options_cmap_asset\": \"" << JsonEscape(optLay.cmapAssetId)
         << "\",\n";
    json << "    \"exit_cmap_loaded\": "
         << (exitLay.loadedRetailCmap ? "true" : "false") << ",\n";
    json << "    \"exit_cmap_asset\": \"" << JsonEscape(exitLay.cmapAssetId)
         << "\",\n";
    json << "    \"menubar_cmap_loaded\": "
         << (barLay.loadedRetailCmap ? "true" : "false") << ",\n";
    json << "    \"menubar_cmap_asset\": \"" << JsonEscape(barLay.cmapAssetId)
         << "\",\n";
    json << "    \"menubar_preserves_retail_hitbox_id_12\": "
         << (menuBarHasId12 ? "true" : "false") << "\n";
    json << "  }\n}\n";

    std::cout << json.str();
    if (!captureDir.empty()) {
      fs::create_directories(captureDir);
      std::ofstream out(captureDir / "a4m3a-scene-qa-telemetry.json",
                        std::ios::binary | std::ios::trunc);
      out << json.str();
    }
    return allOk ? 0 : 1;
  } catch (const std::exception &ex) {
    std::cerr << "CrossDaysScenePrototype FAIL: " << ex.what() << "\n";
    return 1;
  }
}
