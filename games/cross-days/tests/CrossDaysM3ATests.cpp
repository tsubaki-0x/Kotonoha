#include <CrossDays/CrossDaysLocalization.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>
#include <CrossDays/CrossDaysSpeakerRegistry.hpp>

#include <Kotonoha/SceneTime.h>
#include <Kotonoha/core/AssetProvider.hpp>
#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/Runtime.hpp>
#include <Kotonoha/parsers/AssStyle.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace CrossDays;
namespace fs = std::filesystem;

int gPassed = 0;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

// Synthetic in-memory AssetProvider for deterministic M3A tests without any
// retail game files. Supplies minimal valid BMP backgrounds & invalid media
// blobs to verify safe error handling.
class MemoryAssetProvider final : public Kotonoha::AssetProvider {
public:
  std::string name() const override { return "SyntheticMemory"; }

  void AddAsset(std::string id, std::vector<Uint8> bytes) {
    assets_[std::move(id)] = std::move(bytes);
  }

  static std::vector<Uint8> MakeSolidBmp(int w, int h, Uint8 r, Uint8 g,
                                         Uint8 b) {
    Kotonoha::SurfacePtr surf(
        SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32));
    Require(bool(surf), "Failed to allocate synthetic BMP surface");
    const auto *fmt = SDL_GetPixelFormatDetails(SDL_PIXELFORMAT_RGBA32);
    const Uint32 px = SDL_MapRGBA(fmt, nullptr, r, g, b, 255);
    Require(SDL_FillSurfaceRect(surf.get(), nullptr, px),
            "Failed to fill synthetic BMP surface");
    Kotonoha::IOStreamPtr mem(SDL_IOFromDynamicMem());
    Require(bool(mem), "SDL_IOFromDynamicMem failed");
    Require(SDL_SaveBMP_IO(surf.get(), mem.get(), false),
            "SDL_SaveBMP_IO failed");
    const Sint64 sz = SDL_GetIOSize(mem.get());
    Require(sz > 0, "Synthetic BMP has zero size");
    std::vector<Uint8> out(static_cast<std::size_t>(sz));
    Require(SDL_SeekIO(mem.get(), 0, SDL_IO_SEEK_SET) == 0, "Seek failed");
    Require(SDL_ReadIO(mem.get(), out.data(), out.size()) == out.size(),
            "Read failed");
    return out;
  }

protected:
  bool containsAsset(const std::string &id) const override {
    return assets_.find(id) != assets_.end();
  }
  std::vector<Uint8> readAsset(const std::string &id) const override {
    const auto it = assets_.find(id);
    if (it == assets_.end())
      throw std::runtime_error("Missing synthetic asset: " + id);
    return it->second;
  }
  std::vector<std::string> listAsset(const std::string &prefix) const override {
    std::vector<std::string> out;
    for (const auto &[k, _] : assets_) {
      if (prefix.empty() || k.rfind(prefix, 0u) == 0u)
        out.push_back(k);
    }
    return out;
  }

private:
  std::map<std::string, std::vector<Uint8>> assets_;
};

struct FrameStats {
  int totalLit = 0;
  int brightPixels = 0;
  int darkOutlinePixels = 0;
  std::uint64_t silhouetteHash = 14695981039346656037ull;
};

FrameStats InspectSubtitleBand(Kotonoha::RendererRef renderer, Uint8 bgR,
                               Uint8 bgG, Uint8 bgB) {
  Kotonoha::SurfacePtr px(SDL_RenderReadPixels(&renderer, nullptr));
  Require(bool(px), "SDL_RenderReadPixels failed");
  FrameStats s;
  // Inspect bottom subtitle band (y in [480, 720)).
  for (int y = std::max(0, px->h - 240); y < px->h; ++y) {
    for (int x = 0; x < px->w; ++x) {
      Uint8 r = 0, g = 0, b = 0, a = 0;
      SDL_ReadSurfacePixel(px.get(), x, y, &r, &g, &b, &a);
      const int diff = std::abs(int(r) - int(bgR)) +
                       std::abs(int(g) - int(bgG)) +
                       std::abs(int(b) - int(bgB));
      if (diff > 35) {
        ++s.totalLit;
        const double luma = 0.299 * r + 0.587 * g + 0.114 * b;
        if (luma > 200.0)
          ++s.brightPixels;
        if (luma < 120.0)
          ++s.darkOutlinePixels;
        s.silhouetteHash ^= static_cast<std::uint64_t>((y * 1315423911u) ^ x);
        s.silhouetteHash *= 1099511628211ull;
      }
    }
  }
  return s;
}

// ============================================================================
// 1. Master 24-fps Clock, Tick/ms/PTS, Pause/Resume, Seek, and Zero Drift
// ============================================================================
void TestClockSyncPauseSeekAndUnimplemented(Kotonoha::Engine &engine) {
  // Exact Kotonoha_SceneTick <-> microseconds <-> seconds conversions.
  Require(Kotonoha_SceneTickToMicroseconds(24u) == 1000000u,
          "24 ticks must equal exactly 1,000,000 us");
  Require(Kotonoha_SceneTickToMillisecondsCeil(12u) == 500u,
          "12 ticks must equal exactly 500 ms");
  Require(std::abs(CrossDaysOrsParser::TickToSeconds(1440u) - 60.0) < 1e-12,
          "1440 ticks must equal 60.0s");

  auto assets = std::make_shared<MemoryAssetProvider>();
  assets->AddAsset("Event01/BG_DARK.BMP",
                   MemoryAssetProvider::MakeSolidBmp(64, 36, 16, 16, 24));
  assets->AddAsset("Event01/BG_LIGHT.BMP",
                   MemoryAssetProvider::MakeSolidBmp(64, 36, 240, 240, 236));
  // Malformed media blob to verify graceful error recording without crash.
  assets->AddAsset("Movie01/CORRUPT.WMV", {0xde, 0xad, 0xbe, 0xef});

  const std::string ors =
      "[SkipFRAME]=\"00:00:00\";\n"
      "[CreateBG]=\"00:00:00, BGS, Event01/BG_DARK, 00:04:00\";\n"
      "[PlayMovie]=\"00:00:00, Movie01/CORRUPT, 0, 00:01:00\";\n"
      "[PlayBgm]=\"00:00:00, BGM/MISSING_TRACK, 00:04:00\";\n"
      "[PlaySe]=\"00:00:00, 1, Se01/MISSING_SE, 00:01:00\";\n"
      "[PlayVoice]=\"00:00:00, Voice01/MISSING_VOICE, 0, yuu, 00:01:00\";\n"
      "[PrintText]=\"00:00:00, 勇気, １つ目の台詞です。, 00:02:00\";\n"
      "[BlackFade]=\"00:01:00, IN, 00:02:00\";\n"
      "[MoveSom]=\"00:01:12, 1, 00:02:00\";\n"
      "[PrintText]=\"00:02:00, 路夏, ２つ目の台詞です。, 00:03:00\";\n"
      "[SetSELECT]=\"00:02:12, 選択肢Ａ, 選択肢Ｂ, 00:03:12\";\n"
      "[UnknownFuture]=\"00:03:00, foo\";\n"
      "[Next]=\"00:04:00\";\n"
      ";\n";

  OrsScript script;
  OrsParseError perr;
  Require(CrossDaysOrsParser::ParseUtf8(ors, &script, &perr),
          "Synthetic M3A ORS parse failed: " + perr.message);

  CrossDaysSpeakerRegistry speakers;
  NullReadOnlyPersistence persistence;
  Require(persistence.IsReadOnly(), "Prototype persistence MUST be read-only");

  CrossDaysScenePlayer player(engine, assets, speakers, nullptr, &persistence);
  std::string loadErr;
  Require(player.LoadParsedScript("Script/SYN/TEST_M3A.ORS", script, &loadErr),
          "LoadParsedScript failed: " + loadErr);

  auto &renderer = engine.GetRenderer();

  // Advance in 24Hz steps (1/24s) to 1.5s (36 steps) — verify zero cumulative
  // subtitle drift, active fade, BG active, and safe media error recording.
  for (int i = 0; i < 36; ++i)
    player.Advance(renderer, 1.0 / 24.0);

  auto tel = player.SnapshotTelemetry();
  Require(tel.masterTick24Fps == 36u, "Expected tick 36 at 1.5s");
  Require(tel.maxSubtitleDriftSeconds < 1e-6,
          "Unexpected subtitle clock drift");
  Require(tel.bgActive, "CreateBG did not activate");
  Require(tel.activeCanonicalSpeakerId == "yuu" &&
              tel.activeAssStyle == "Yuu",
          "Speaker/style mismatch at 1.5s");
  Require(tel.fadeAlpha > 0.4f && tel.fadeAlpha < 0.6f,
          "BlackFade IN midpoint alpha mismatch");
  // MoveSom at 00:01:12 (1.5s) is now implemented (M5B hardware-separated:
  // intensity 1 -> PWM 0x33, safe no-op when SomCon hardware is absent!).
  Require(tel.executedCommandCounts.count("MoveSom") == 1u &&
              tel.unimplementedCommandCounts.count("MoveSom") == 0u &&
              tel.somPwm == 0x33u && !tel.somActive,
          "MoveSom M5B hardware-separated PWM/no-op verification failed");
  // Missing/corrupt media MUST be logged without crashing!
  Require(tel.mediaErrorCount >= 3u,
          "Missing/corrupt media errors were not logged safely");

  // Pause & Resume check: advancing while paused MUST NOT move clock.
  player.SetPaused(true);
  const double pausedPos = player.PositionSeconds();
  player.Advance(renderer, 0.5);
  Require(std::abs(player.PositionSeconds() - pausedPos) < 1e-9,
          "Scene clock advanced while paused");
  player.SetPaused(false);

  // Advance to 2.6s (inside SetSELECT window 2.5s..3.5s) and verify choice!
  player.Advance(renderer, 1.1);
  tel = player.SnapshotTelemetry();
  Require(tel.choiceActive && tel.activeCanonicalSpeakerId == "roka",
          "SetSELECT or Roka cue not active at 2.6s");

  // Seek backward to 0.5s -> choice must clear, Yuu cue must return.
  player.Seek(renderer, 0.5);
  tel = player.SnapshotTelemetry();
  Require(!tel.choiceActive && tel.activeCanonicalSpeakerId == "yuu" &&
              tel.masterTick24Fps == 12u,
          "Backward seek failed to resynchronize scene state");

  // Seek to 2.6s and select choice 1 -> clean KTRF-ready transition!
  player.Seek(renderer, 2.6);
  Require(player.SelectChoice(1) && player.IsFinished() &&
              player.Transition().kind == SceneTransitionKind::ChoiceSelected &&
              player.Transition().selectedChoiceIndex == 1,
          "SelectChoice did not produce ChoiceSelected transition");

  // Seek to 2.8s and advance across 3.0s (UnknownFuture) to 4.0s ([Next]).
  player.Seek(renderer, 2.8);
  player.Advance(renderer, 0.4); // crosses 3.0s UnknownFuture
  player.Advance(renderer, 0.9); // reaches SetSELECT endTick-1 and times out
  Require(player.DidChoiceTimeOut() && !player.IsFinished(),
          "SetSELECT timeout must be polled before the later [Next] boundary");
  player.Advance(renderer, 0.9); // later poll crosses 4.0s [Next]
  tel = player.SnapshotTelemetry();
  Require(player.IsFinished() &&
              player.Transition().kind == SceneTransitionKind::NextScene &&
              tel.unimplementedCommandCounts.count("UnknownFuture") == 1u,
          "[Next] transition or UnknownFuture logging failed");

  player.Stop(false);
  Require(!player.IsLoaded(), "Stop() did not clean up scene state");
  ++gPassed;
}

// ============================================================================
// 2. Subtitle Visual QA: Light & Dark Backgrounds + Glyph/Tofu Verification
// ============================================================================
void TestSubtitleGlyphsAndLegibilityOnLightAndDark(Kotonoha::Engine &engine) {
  const fs::path realStyles =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  auto assets = std::make_shared<MemoryAssetProvider>();
  assets->AddAsset("Event01/DARK.BMP",
                   MemoryAssetProvider::MakeSolidBmp(64, 36, 16, 16, 24));
  assets->AddAsset("Event01/LIGHT.BMP",
                   MemoryAssetProvider::MakeSolidBmp(64, 36, 240, 240, 236));

  // Verify real distinct glyphs (NOT identical tofu boxes!) across JP, EN,
  // PT-BR, ES, Cyrillic, and Chinese using the REAL Cross Days styles.ass!
  CrossDaysSpeakerRegistry speakers;
  CrossDaysSubtitleController subs(engine, 1280, 720);
  subs.setStyle(Kotonoha::AssStyle::load(realStyles.string()));
  auto &renderer = engine.GetRenderer();

  const auto renderTextHash = [&](const std::string &text, Uint8 bgR, Uint8 bgG,
                                  Uint8 bgB) -> FrameStats {
    subs.setCues({{0.0, 2.0, text, "Yuu", false}}, 46.0f);
    subs.setPosition(0.5);
    SDL_SetRenderDrawBlendMode(&renderer, SDL_BLENDMODE_NONE);
    SDL_SetRenderDrawColor(&renderer, bgR, bgG, bgB, 255);
    SDL_RenderClear(&renderer);
    subs.render(renderer, 1.0f);
    return InspectSubtitleBand(renderer, bgR, bgG, bgB);
  };

  // 1) Distinct glyph silhouettes prove real font rendering (not missing-glyph
  // tofu boxes, which would hash identically for different codepoints!).
  const auto jpA = renderTextHash("あいうえお日本語", 16, 16, 24);
  const auto jpB = renderTextHash("かきくけこ勇気路夏", 16, 16, 24);
  Require(jpA.totalLit > 400 && jpB.totalLit > 400 &&
              jpA.silhouetteHash != jpB.silhouetteHash,
          "Japanese glyphs failed or rendered identical tofu boxes");

  const auto ptA = renderTextHash("Ação, coração, é, õ, ç!", 16, 16, 24);
  const auto esA = renderTextHash("¡Año, niño, qué tal!", 16, 16, 24);
  const auto cyrA = renderTextHash("Привет мир ДЖЗ", 16, 16, 24);
  const auto cyrB = renderTextHash("Здравствуйте ЯЮЭ", 16, 16, 24);
  const auto zhA = renderTextHash("中文测试字幕", 16, 16, 24);
  const auto zhB = renderTextHash("跨日视觉小说", 16, 16, 24);
  Require(ptA.totalLit > 400 && esA.totalLit > 400,
          "PT-BR/ES accented glyphs failed to render");
  Require(cyrA.totalLit > 400 && cyrB.totalLit > 400 &&
              cyrA.silhouetteHash != cyrB.silhouetteHash,
          "Cyrillic glyphs failed or collapsed to tofu boxes");
  Require(zhA.totalLit > 400 && zhB.totalLit > 400 &&
              zhA.silhouetteHash != zhB.silhouetteHash,
          "Chinese glyphs failed or collapsed to tofu boxes");

  // 2) Legibility over BOTH dark (#101018) and light (#F0F0EC) backgrounds:
  // bright fill must pop on dark bg, and dark outline/shadow must pop on light bg!
  const auto onDark = renderTextHash("Legibility Check 字幕テスト", 16, 16, 24);
  const auto onLight = renderTextHash("Legibility Check 字幕テスト", 240, 240, 236);
  Require(onDark.brightPixels > 300,
          "Subtitle fill lacked brightness over dark background");
  Require(onLight.darkOutlinePixels > 300,
          "Subtitle outline/shadow lacked dark contrast over light background");
  ++gPassed;
}

} // namespace

int main() {
  try {
    Kotonoha::EngineOptions options;
    options.rendererOverride = "software";
    options.persistSettings = false;
    options.subtitleStylePath =
        (fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass")
            .string();
    Kotonoha::Runtime runtime("Cross Days A4-M3A Synthetic QA", "1",
                              "org.kotonoha.crossdays.m3a-test");
    Kotonoha::Engine engine(runtime, options);

    TestClockSyncPauseSeekAndUnimplemented(engine);
    TestSubtitleGlyphsAndLegibilityOnLightAndDark(engine);
    std::cout << "CrossDaysM3ATests PASS (" << gPassed
              << "/2 test groups succeeded)\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CrossDaysM3ATests FAIL: " << ex.what() << "\n";
    return 1;
  }
}
