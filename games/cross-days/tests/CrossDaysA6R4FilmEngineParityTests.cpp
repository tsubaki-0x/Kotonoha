#include <CrossDays/CrossDaysAssetProvider.hpp>
#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>
#include <CrossDays/CrossDaysSpeakerRegistry.hpp>
#include <CrossDays/CrossDaysSubtitleController.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>
#include <CrossDays/CrossDaysUiRenderPlans.hpp>

#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/Runtime.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

// A6-R4 independent validation suite (REQ-005 / REQ-006):
//  1. ORS VM 24-fps clock, delayed-frame catch-up, SkipFRAME/SetSELECT/EndRoll/
//     Exit contracts (FUN_0041e370 / FUN_004205f0 / FUN_0041f540 / 004209c0).
//  2. Refcounted Pause/Resume concurrency matrix vs an independent model of
//     DAT_0048c984+0x178 (FUN_00411cb0 / 0x411d30 + manual 0x4135d0 / 0x413640).
//  3. Measurable synthetic PCM/WAV pipeline + Speed x Audio matrix
//     (FUN_004239a0 / FUN_00429ed0), stale voice/SE expiry under speed-mute.
//  4. Real software-rendered ASS (styles.ass) + original SetSELECT coexistence
//     across the 4 retail grids, measured on captured pixels.

namespace {

namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

bool Near(double a, double b, double eps = 1e-4) {
  return std::fabs(a - b) <= eps;
}

fs::path MakeTempDir(const char *tag) {
  const auto dir = fs::temp_directory_path() /
                   (std::string("cross-days-a6r4-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(dir);
  return dir;
}

SDL_Event MakeKeyEvent(SDL_Keycode key, SDL_Keymod mod = SDL_KMOD_NONE,
                       bool repeat = false) {
  SDL_Event ev{};
  ev.type = SDL_EVENT_KEY_DOWN;
  ev.key.key = key;
  ev.key.mod = mod;
  ev.key.down = true;
  ev.key.repeat = repeat;
  return ev;
}

CrossDays::OrsScript ParseOrs(const std::string &text) {
  CrossDays::OrsScript s;
  CrossDays::OrsParseError err;
  Require(CrossDays::CrossDaysOrsParser::ParseCp932Bytes(
              reinterpret_cast<const std::uint8_t *>(text.data()), text.size(),
              &s, &err),
          "Failed to parse synthetic ORS: " + err.message);
  return s;
}

// ---------------------------------------------------------------------------
// Deterministic RIFF/PCM 16-bit stereo WAV with a monotonically rising
// envelope: any duplicated or backward chunk is mathematically detectable.
// ---------------------------------------------------------------------------
std::vector<Uint8> MakeSyntheticWavPcm16Stereo(double durationSec,
                                               double freqHz,
                                               int sampleRate = 48000) {
  const std::uint32_t numFrames =
      static_cast<std::uint32_t>(std::llround(durationSec * sampleRate));
  const std::uint32_t dataBytes = numFrames * 4u;
  std::vector<Uint8> out;
  out.reserve(44u + dataBytes);
  auto pushU16 = [&](std::uint16_t v) {
    out.push_back(static_cast<Uint8>(v & 0xFFu));
    out.push_back(static_cast<Uint8>((v >> 8u) & 0xFFu));
  };
  auto pushU32 = [&](std::uint32_t v) {
    for (int i = 0; i < 4; ++i)
      out.push_back(static_cast<Uint8>((v >> (8u * i)) & 0xFFu));
  };
  auto pushTag = [&](const char *tag) {
    for (int i = 0; i < 4; ++i)
      out.push_back(static_cast<Uint8>(tag[i]));
  };
  pushTag("RIFF");
  pushU32(36u + dataBytes);
  pushTag("WAVE");
  pushTag("fmt ");
  pushU32(16u);
  pushU16(1u);
  pushU16(2u);
  pushU32(static_cast<std::uint32_t>(sampleRate));
  pushU32(static_cast<std::uint32_t>(sampleRate) * 4u);
  pushU16(4u);
  pushU16(16u);
  pushTag("data");
  pushU32(dataBytes);
  constexpr double kTwoPi = 6.28318530717958647692;
  for (std::uint32_t i = 0u; i < numFrames; ++i) {
    const double t = static_cast<double>(i) / static_cast<double>(sampleRate);
    const double env =
        0.25 + 0.50 * (static_cast<double>(i) /
                       std::max<double>(1.0, static_cast<double>(numFrames)));
    const double s = std::sin(kTwoPi * freqHz * t) * env;
    const auto pcm = static_cast<std::int16_t>(
        std::clamp<long long>(std::llround(s * 32000.0), -32767, 32767));
    pushU16(static_cast<std::uint16_t>(pcm));
    pushU16(static_cast<std::uint16_t>(pcm));
  }
  return out;
}

// Independent PCM verifier: decodes the RIFF payload and checks sample count,
// energy, envelope monotonicity (no duplication / omission / rewind).
void VerifyWavPcmContinuity(const std::vector<Uint8> &wav,
                            std::uint32_t expectedFrames) {
  Require(wav.size() == 44u + expectedFrames * 4u, "Unexpected WAV byte size");
  Require(std::memcmp(wav.data(), "RIFF", 4) == 0 &&
              std::memcmp(wav.data() + 8, "WAVE", 4) == 0 &&
              std::memcmp(wav.data() + 36, "data", 4) == 0,
          "Invalid WAV RIFF/WAVE/data header");
  constexpr std::uint32_t kBlocks = 8u;
  const std::uint32_t blockFrames = expectedFrames / kBlocks;
  double prevRms = 0.0;
  std::uint64_t counted = 0u;
  for (std::uint32_t b = 0u; b < kBlocks; ++b) {
    double e = 0.0;
    for (std::uint32_t i = 0u; i < blockFrames; ++i) {
      const std::uint32_t f = b * blockFrames + i;
      std::int16_t l = 0, r = 0;
      std::memcpy(&l, wav.data() + 44u + f * 4u, 2u);
      std::memcpy(&r, wav.data() + 44u + f * 4u + 2u, 2u);
      Require(l == r, "Stereo channels diverged in synthetic PCM");
      const double v = static_cast<double>(l) / 32768.0;
      e += v * v;
      ++counted;
    }
    const double rms = std::sqrt(e / std::max<std::uint32_t>(1u, blockFrames));
    Require(rms > 0.10, "Synthetic PCM block energy too low (omission?)");
    Require(b == 0u || rms > prevRms,
            "Synthetic PCM envelope not monotonic (duplication/rewind?)");
    prevRms = rms;
  }
  Require(counted == static_cast<std::uint64_t>(blockFrames) * kBlocks,
          "Decoded PCM frame count mismatch");
}

class SyntheticAudioProvider final : public Kotonoha::AssetProvider {
public:
  std::string name() const override { return "SyntheticA6R4Audio"; }
  void AddAsset(std::string id, std::vector<Uint8> bytes) {
    assets_[std::move(id)] = std::move(bytes);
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

// ---------------------------------------------------------------------------
// Independent reference model of DAT_0048c984+0x178 refcount + manual flag.
// ---------------------------------------------------------------------------
struct RefCountPauseModel {
  int refCount = 0;
  bool held[3] = {false, false, false}; // Manual, Modal, Focus
  void Acquire(int i) {
    if (!held[i]) {
      held[i] = true;
      ++refCount;
    }
  }
  void Release(int i) {
    if (held[i]) {
      held[i] = false;
      --refCount;
    }
  }
  void Reset() {
    refCount = 0;
    held[0] = held[1] = held[2] = false;
  }
  bool IsPaused() const { return refCount > 0; }
};

// Independent 24-fps tick model (FUN_0041e370) + mute rule (FUN_004239a0).
struct OrsVmReferenceModel {
  static std::uint64_t Tick(int mm, int ss, int ff) {
    return static_cast<std::uint64_t>((mm * 60 + ss) * 24 + ff);
  }
  static bool ShouldMuteSceneAudio(double speed) { return speed >= 4.0; }
  static double SpeedFromIndex(int idx) {
    constexpr double kTbl[5] = {1.0, 2.0, 4.0, 12.0, 24.0};
    return kTbl[std::clamp(idx, 0, 4)];
  }
};

// Cp932 "勇太" (Yuu) speaker name.
const char *const kYuuCp932 = "\x97\x45\x91\xBE";

// ---------------------------------------------------------------------------
// Test 1: ORS VM contracts.
// ---------------------------------------------------------------------------
void TestOrsVmIndependentContract(Kotonoha::Engine &engine) {
  using namespace CrossDays;

  Require(Near(CrossDaysOrsParser::TickToSeconds(OrsVmReferenceModel::Tick(0, 1, 0)),
               1.0),
          "00:01:00 must equal 24 ticks = 1.0s");
  Require(Near(CrossDaysOrsParser::TickToSeconds(OrsVmReferenceModel::Tick(1, 2, 12)),
               62.5),
          "01:02:12 must equal 1500 ticks = 62.5s");

  const std::string ors =
      std::string("[SkipFRAME]=\"00:02:00\";\r\n"
                  "[BlackFade]=\"00:00:00, IN, 00:00:12\";\r\n"
                  "[WhiteFade]=\"00:00:12, OUT, 00:01:00\";\r\n"
                  "[MoveSom]=\"00:00:12, 4, 00:01:12\";\r\n"
                  "[PrintText]=\"00:00:12, ") +
      kYuuCp932 +
      ", Line A at tick 12, 00:01:00\";\r\n"
      "[SetSELECT]=\"00:01:00, Opt Left, Opt Right, 00:02:00\";\r\n"
      "[EndRoll]=\"00:02:00, 00:03:00\";\r\n"
      "[Exit]=\"00:03:12\";\r\n";
  const OrsScript parsed = ParseOrs(ors);
  Require(parsed.events.size() == 8u, "Expected 8 parsed ORS events, got " +
                                          std::to_string(parsed.events.size()));

  CrossDaysSpeakerRegistry speakers;
  CrossDaysScenePlayer player(engine, nullptr, speakers);
  player.SetSomEnabled(true);
  player.SetSomHardwareConnected(true);
  player.SetSkipReadOnly(false);
  std::string err;
  Require(player.LoadParsedScript("Script/TEST/VM01.ORS", parsed, &err, false),
          err);

  // Delayed-frame catch-up: one 0.75s step covers ticks 0..18. SkipFRAME at
  // tick48 is intentionally still future and must not be reported yet.
  player.Advance(engine.GetRenderer(), 0.75);
  auto tel = player.SnapshotTelemetry();
  for (const char *cmd :
       {"BlackFade", "WhiteFade", "MoveSom", "PrintText"}) {
    Require(tel.executedCommandCounts[cmd] == 1u,
            std::string("Delayed-frame catch-up dropped ") + cmd);
  }
  Require(tel.executedCommandCounts["SkipFRAME"] == 0u,
          "Future SkipFRAME must not fire before its authored tick");
  Require(tel.somActive && tel.somIntensity == 4 && tel.somPwm == 0xCCu,
          "MoveSom FUN_0041df50 PWM mismatch for intensity 4");

  // Retail Skip targets SkipFRAME-24 ticks: 00:02:00 - 00:01:00 = 1.0s.
  // It is not a generic SetSELECT clamp; this fixture aligns the authored
  // SkipFRAME boundary one second after the choice start.
  Require(player.RequestSkip(engine.GetRenderer()), "Skip to SkipFRAME-24 failed");
  Require(Near(player.PositionSeconds(), 1.0, 1e-3),
          "Skip must stop at SkipFRAME-24 (1.0s)");
  Require(player.NarrativeState().activeChoice.active,
          "Choice must be active at 1.0s");
  Require(player.IsSkipAllowedNow(),
          "Read-scene speed controls remain enabled during SetSELECT");
  Require(!player.IsSkipCommandAllowedNow(),
          "Normal Skip command must be blocked during SetSELECT");

  Require(player.RecordChoiceDecision(1), "RecordChoiceDecision(1) failed");
  Require(!player.IsFinished(),
          "Scene must NOT terminate early on choice decision (FUN_0041e350)");

  // First-view EndRoll locks Skip (FUN_004125c0(1)).
  player.SetCurrentSceneAlreadyRead(false);
  player.Advance(engine.GetRenderer(), 1.25); // 2.25s
  tel = player.SnapshotTelemetry();
  Require(tel.executedCommandCounts["SkipFRAME"] == 1u,
          "SkipFRAME must dispatch when ordinary playback crosses tick48");
  Require(tel.endRollActive && tel.skipBlockedByEndRoll,
          "First-view EndRoll must lock Skip");
  Require(!player.IsSkipAllowedNow(), "Skip must be locked in unread EndRoll");

  // +0x3bc end-tick reached -> FUN_004125c0(0) releases lock.
  player.Advance(engine.GetRenderer(), 0.85); // 3.10s
  tel = player.SnapshotTelemetry();
  Require(!tel.endRollActive && !tel.skipBlockedByEndRoll,
          "EndRoll lock must clear after +0x3bc end tick");
  Require(player.IsSkipAllowedNow(), "Skip must unlock after EndRoll");

  // [Exit] (FUN_004205f0 shared branch with [Next]) -> ExitToTitle.
  player.Advance(engine.GetRenderer(), 0.50); // 3.60s
  Require(player.IsFinished() &&
              player.Transition().kind == SceneTransitionKind::ExitToTitle,
          "[Exit] must terminate with ExitToTitle");

  // Already-read EndRoll does NOT lock Skip.
  Require(player.LoadParsedScript("Script/TEST/VM01.ORS", parsed, &err, false),
          err);
  player.SetCurrentSceneAlreadyRead(true);
  player.Seek(engine.GetRenderer(), 2.25);
  Require(player.IsEndRollActive() && player.IsSkipAllowedNow() &&
              player.IsSkipCommandAllowedNow(),
          "Read EndRoll clears host+0xc0 speed veto and does not block normal Skip");

  std::cout << "[PASS] Test 1: ORS VM 24-fps, catch-up, SetSELECT/SkipFRAME/"
               "EndRoll/Exit contracts\n";
}

// A completed IN must never expose a stale preceding OUT. Exercise both
// normal advancement and reconstruction at an arbitrary saved/debug tick.
void TestPairedNarrativeFadeLifetime(Kotonoha::Engine &engine) {
  using namespace CrossDays;
  const auto script = ParseOrs(
      "[WhiteFade]=\"00:01:00, OUT, 00:02:00\";\r\n"
      "[WhiteFade]=\"00:02:00, IN, 00:03:00\";\r\n"
      "[BlackFade]=\"00:04:00, OUT, 00:05:00\";\r\n"
      "[BlackFade]=\"00:05:00, IN, 00:06:00\";\r\n"
      "[WhiteFade]=\"00:07:00, OUT, 00:08:00\";\r\n"
      "[Next]=\"00:10:00\";\r\n");
  CrossDaysSpeakerRegistry speakers;
  CrossDaysScenePlayer player(engine, nullptr, speakers);
  std::string err;
  Require(player.LoadParsedScript("Script/TEST/FADELIFE.ORS", script, &err,
                                  false), err);
  const auto check = [&](double seconds, double alpha) {
    Require(Near(player.PositionSeconds(), seconds), "Fade clock mismatch");
    Require(Near(player.SnapshotTelemetry().fadeAlpha, alpha),
            "Narrative fade alpha mismatch at " + std::to_string(seconds));
  };
  player.Advance(engine.GetRenderer(), 1.5);
  check(1.5, 127.0 / 255.0);
  player.Advance(engine.GetRenderer(), 0.5);
  check(2.0, 1.0);
  player.Advance(engine.GetRenderer(), 0.5);
  check(2.5, 128.0 / 255.0);
  player.Advance(engine.GetRenderer(), 0.5);
  check(3.0, 0.0);
  player.Advance(engine.GetRenderer(), 0.5);
  check(3.5, 0.0);
  player.Seek(engine.GetRenderer(), 6.5);
  check(6.5, 0.0);
  // Original vtable 0x46d608 + 0x2c -> 0x4275b0 marks the object
  // finished when currentTick >= endTick. No later IN is needed to remove it.
  player.Seek(engine.GetRenderer(), 7.5);
  check(7.5, 127.0 / 255.0);
  player.Seek(engine.GetRenderer(), 7.0 + 23.0 / 24.0);
  check(7.0 + 23.0 / 24.0, 244.0 / 255.0);
  player.Seek(engine.GetRenderer(), 8.0);
  check(8.0, 0.0);
  player.Seek(engine.GetRenderer(), 8.5);
  check(8.5, 0.0);
  player.Seek(engine.GetRenderer(), 5.5);
  check(5.5, 128.0 / 255.0);
  player.Seek(engine.GetRenderer(), 3.5);
  check(3.5, 0.0);
  player.Seek(engine.GetRenderer(), 1.5);
  check(1.5, 127.0 / 255.0);
  player.SetPlaybackRate(2.0);
  player.Advance(engine.GetRenderer(), 1.0);
  check(3.5, 0.0);
  std::cout << "[PASS] Paired narrative fades: no stale OUT after IN\n";
}

std::vector<Uint8> MakeSolidVisualBmp(Uint8 r, Uint8 g, Uint8 b) {
  Kotonoha::SurfacePtr surf(SDL_CreateSurface(64, 36, SDL_PIXELFORMAT_RGBA32));
  Require(bool(surf), "Allocate synthetic visual surface");
  const auto *fmt = SDL_GetPixelFormatDetails(SDL_PIXELFORMAT_RGBA32);
  Require(SDL_FillSurfaceRect(surf.get(), nullptr,
                              SDL_MapRGBA(fmt, nullptr, r, g, b, 255)),
          "Fill synthetic visual surface");
  Kotonoha::IOStreamPtr mem(SDL_IOFromDynamicMem());
  Require(bool(mem) && SDL_SaveBMP_IO(surf.get(), mem.get(), false),
          "Encode synthetic visual BMP");
  const Sint64 size = SDL_GetIOSize(mem.get());
  Require(size > 0, "Synthetic BMP size");
  std::vector<Uint8> bytes(static_cast<std::size_t>(size));
  Require(SDL_SeekIO(mem.get(), 0, SDL_IO_SEEK_SET) == 0 &&
              SDL_ReadIO(mem.get(), bytes.data(), bytes.size()) == bytes.size(),
          "Read synthetic BMP");
  return bytes;
}

void TestSyntheticVisualLifetime(Kotonoha::Engine &engine) {
  using namespace CrossDays;
  auto assets = std::make_shared<SyntheticAudioProvider>();
  assets->AddAsset("BG/A.BMP", MakeSolidVisualBmp(24, 72, 120));
  assets->AddAsset("BG/B.BMP", MakeSolidVisualBmp(180, 40, 10));
  CrossDaysSpeakerRegistry speakers;
  CrossDaysScenePlayer player(engine, assets, speakers);
  player.SetSubtitlesVisible(false);
  const auto script = ParseOrs(
      "[CreateBG]=\"00:00:00, BGS, BG/A.BMP, 00:02:00\";\r\n"
      "[CreateBG]=\"00:00:12, BGS, BG/B.BMP, 00:01:00\";\r\n"
      "[WhiteFade]=\"00:00:00, OUT, 00:02:00\";\r\n"
      "[WhiteFade]=\"00:00:12, IN, 00:01:12\";\r\n"
      "[CreateBG]=\"00:03:00, BGS, BG/A.BMP, 00:04:00\";\r\n"
      "[Next]=\"00:04:00\";\r\n");
  std::string error;
  Require(player.LoadParsedScript("Script/TEST/VISUAL.ORS", script, &error, false), error);
  const auto checkPixel = [&](bool active, bool handoff, double coverage,
                              int baseR, int baseG, int baseB) {
    player.Render(engine.GetRenderer(), 1.0f);
    const auto t = player.SnapshotTelemetry();
    Require(t.bgActive == active, "Synthetic BG lifetime mismatch");
    Require(t.hasVisualHandoff == handoff, "Synthetic handoff lifetime mismatch");
    Require(Near(t.fadeAlpha, coverage), "Synthetic overlap coverage mismatch");
    Kotonoha::SurfacePtr pixels(SDL_RenderReadPixels(&engine.GetRenderer(), nullptr));
    Require(bool(pixels), "Read synthetic composite");
    Uint8 r = 0, g = 0, b = 0, a = 0;
    Require(SDL_ReadSurfacePixel(pixels.get(), pixels->w / 2, pixels->h / 2,
                                &r, &g, &b, &a), "Read center pixel");
    const auto expected = [&](int base) { return base + (255 - base) * coverage; };
    Require(std::abs(r - expected(baseR)) <= 3.0 &&
                std::abs(g - expected(baseG)) <= 3.0 &&
                std::abs(b - expected(baseB)) <= 3.0,
            "Synthetic composite differs from independent white source-over");
  };
  // Identical-color overlap has an order-independent source-over reference;
  // do not infer mixed-color tie order from decompiler pointer enumeration.
  player.Advance(engine.GetRenderer(), 0.75);
  checkPixel(true, false, 1.0 - (1.0 - 95.0 / 255.0) * (1.0 - 192.0 / 255.0),
             180, 40, 10);
  player.Advance(engine.GetRenderer(), 0.25);
  checkPixel(true, false, 1.0 - (1.0 - 127.0 / 255.0) * (1.0 - 128.0 / 255.0),
             24, 72, 120);
  player.Seek(engine.GetRenderer(), 1.5);
  checkPixel(true, false, 191.0 / 255.0, 24, 72, 120);
  player.Advance(engine.GetRenderer(), 0.5);
  checkPixel(false, false, 0.0, 0, 0, 0);
  player.Seek(engine.GetRenderer(), 2.5);
  checkPixel(false, false, 0.0, 0, 0, 0);
  Require(player.UnintendedBlackFrameCount() == 0u, "Authored gap flagged as unintended black");
  player.Advance(engine.GetRenderer(), 0.5);
  checkPixel(true, false, 0.0, 24, 72, 120);
  player.Advance(engine.GetRenderer(), 1.0);
  Require(player.IsFinished(), "Synthetic Next missing");
  checkPixel(false, true, 0.0, 24, 72, 120);
  const auto incoming = ParseOrs(
      "[CreateBG]=\"00:00:12, BGS, BG/B.BMP, 00:01:00\";\r\n"
      "[Next]=\"00:02:00\";\r\n");
  Require(player.LoadParsedScript("Script/TEST/INCOMING.ORS", incoming, &error, true), error);
  player.Advance(engine.GetRenderer(), 0.25);
  checkPixel(false, true, 0.0, 24, 72, 120);
  player.Advance(engine.GetRenderer(), 0.25);
  checkPixel(true, false, 0.0, 180, 40, 10);
  player.Advance(engine.GetRenderer(), 0.5);
  checkPixel(false, false, 0.0, 0, 0, 0);
  // Catch-up past expired visual events must not instantiate or resurrect them.
  Require(player.LoadParsedScript("Script/TEST/VISUAL.ORS", script, &error, false), error);
  player.Advance(engine.GetRenderer(), 2.25);
  checkPixel(false, false, 0.0, 0, 0, 0);
  // Previously the seconds epsilon consumed the command before tick 24,
  // but the exact media dispatch rejected it; it then never started.
  const auto edge = ParseOrs(
      "[CreateBG]=\"00:01:00, BGS, BG/A.BMP, 00:02:00\";\r\n"
      "[WhiteFade]=\"00:01:00, IN, 00:02:00\";\r\n"
      "[BlackFade]=\"00:01:00, OUT, 00:02:00\";\r\n"
      "[Next]=\"00:03:00\";\r\n");
  constexpr double halfEpsilon = 0.5e-6;
  for (bool seek : {false, true}) {
    Require(player.LoadParsedScript("Script/TEST/VISUAL_EDGE.ORS", edge, &error, false), error);
    if (seek)
      player.Seek(engine.GetRenderer(), 1.0 - halfEpsilon);
    else
      player.Advance(engine.GetRenderer(), 1.0 - halfEpsilon);
    const auto before = player.SnapshotTelemetry();
    Require(before.masterTick24Fps == 23u && !before.bgActive &&
                Near(before.fadeAlpha, 0.0) &&
                before.executedCommandCounts.count("CreateBG") == 0u &&
                before.executedCommandCounts.count("WhiteFade") == 0u &&
                before.executedCommandCounts.count("BlackFade") == 0u,
            "Visual command consumed before exact start tick");
    player.Advance(engine.GetRenderer(), halfEpsilon);
    auto at = player.SnapshotTelemetry();
    Require(at.masterTick24Fps == 24u && at.bgActive &&
                Near(at.fadeAlpha, 1.0) &&
                at.executedCommandCounts["CreateBG"] == 1u &&
                at.executedCommandCounts["WhiteFade"] == 1u &&
                at.executedCommandCounts["BlackFade"] == 1u,
            "Visual command lost at exact start after sub-tick advance/seek");
    player.Advance(engine.GetRenderer(), halfEpsilon);
    at = player.SnapshotTelemetry();
    Require(at.executedCommandCounts["CreateBG"] == 1u &&
                at.executedCommandCounts["WhiteFade"] == 1u &&
                at.executedCommandCounts["BlackFade"] == 1u,
            "Visual command repeated inside same tick");
  }
  std::cout << "[PASS] Synthetic BG gaps, overlapping white sprites and Next handoff pixels\n";
}

void TestLexicalVisualPriority(Kotonoha::Engine &engine) {
  using namespace CrossDays;
  auto assets = std::make_shared<SyntheticAudioProvider>();
  assets->AddAsset("BG/A.BMP", MakeSolidVisualBmp(24, 72, 120));
  assets->AddAsset("BG/B.BMP", MakeSolidVisualBmp(180, 40, 10));
  CrossDaysSpeakerRegistry speakers;
  CrossDaysScenePlayer player(engine, assets, speakers);
  player.SetSubtitlesVisible(false);
  OrsScript script;
  const auto addBg = [&](const char *asset, Kotonoha_SceneTick start,
                         Kotonoha_SceneTick end) {
    OrsEvent ev;
    ev.ordinal = script.events.size();
    ev.kind = OrsCommandKind::CreateBG;
    ev.rawCommand = "CreateBG";
    ev.resourcePath = asset;
    ev.modeTag = "BGS";
    ev.hasStartTick = ev.hasEndTick = true;
    ev.startTick = start;
    ev.endTick = end;
    script.events.push_back(ev);
  };
  for (Kotonoha_SceneTick i = 0; i < 8; ++i)
    addBg("BG/B.BMP", i, i + 1);
  addBg("BG/A.BMP", 8, 16);   // BGS9
  addBg("BG/B.BMP", 12, 20);  // BGS10
  OrsEvent tail;
  tail.kind = OrsCommandKind::Next;
  tail.hasStartTick = true;
  tail.startTick = 24;
  script.events.push_back(tail);
  std::string error;
  const auto check = [&](Kotonoha_SceneTick tick,
                         std::vector<std::string> expected,
                         int red, int green, int blue) {
    player.Render(engine.GetRenderer(), 1.0f);
    const auto t = player.SnapshotTelemetry();
    Require(t.masterTick24Fps == tick, "Lexical BG clock drift");
    Require(t.activeVisualKeys == expected && t.renderedVisualKeys == expected,
            "Original BGS lexical order mismatch at tick " + std::to_string(tick));
    Require(!t.videoActive && t.bgActive == !expected.empty() &&
                !t.hasVisualHandoff && t.mediaErrorCount == 0,
            "Unexpected lexical BG lifetime state");
    Kotonoha::SurfacePtr pixels(SDL_RenderReadPixels(&engine.GetRenderer(), nullptr));
    Require(bool(pixels), "Read lexical BG composite");
    Uint8 r = 0, g = 0, b = 0, a = 0;
    Require(SDL_ReadSurfacePixel(pixels.get(), pixels->w / 2, pixels->h / 2,
                                &r, &g, &b, &a), "Read lexical BG center");
    Require(std::abs(int(r) - red) <= 3 && std::abs(int(g) - green) <= 3 &&
                std::abs(int(b) - blue) <= 3,
            "BGS9 must cover BGS10 until its own authored end");
  };
  Require(player.LoadParsedScript("Script/TEST/BGS_LEXICAL.ORS", script, &error, false), error);
  player.Advance(engine.GetRenderer(), 0.0);
  for (int tick = 1; tick <= 12; ++tick)
    player.Advance(engine.GetRenderer(), 1.0 / 24.0);
  // Explicit independent expected order: 0x40b690, 0x41d647.
  check(12, {"BGS10", "BGS9"}, 24, 72, 120);
  Require(player.SnapshotTelemetry().executedCommandCounts.at("CreateBG") == 10u,
          "Fresh path must construct all ten backgrounds once");
  player.SetPaused(true);
  player.Advance(engine.GetRenderer(), 1.0);
  check(12, {"BGS10", "BGS9"}, 24, 72, 120);
  player.SetPaused(false);
  player.SetPlaybackRate(2.0);
  player.Advance(engine.GetRenderer(), 2.0 / 24.0);
  check(16, {"BGS10"}, 180, 40, 10);
  player.Advance(engine.GetRenderer(), 2.0 / 24.0);
  check(20, {}, 0, 0, 0);
  player.SetPlaybackRate(1.0);
  // Stable authored names during explicit seek/catch-up are a port policy;
  // the original preload counter after skipped constructors is not certified.
  player.Seek(engine.GetRenderer(), 12.0 / 24.0);
  check(12, {"BGS10", "BGS9"}, 24, 72, 120);
  player.Seek(engine.GetRenderer(), 16.0 / 24.0);
  check(16, {"BGS10"}, 180, 40, 10);
  Require(player.LoadParsedScript("Script/TEST/BGS_LEXICAL.ORS", script, &error, false), error);
  player.Advance(engine.GetRenderer(), 12.0 / 24.0);
  check(12, {"BGS10", "BGS9"}, 24, 72, 120);
  player.Stop(false);
  Require(player.SnapshotTelemetry().activeVisualKeys.empty(),
          "Stop must release all lexical visual slots");
  std::cout << "[PASS] BGS9/BGS10 lexical pixel order, lifetime, pause/rate/seek/catch-up\n";
}

void TestRetailVisualOverlaps(Kotonoha::Engine &engine,
                              std::shared_ptr<Kotonoha::AssetProvider> assets,
                              const CrossDays::CrossDaysSpeakerRegistry &speakers) {
  using namespace CrossDays;
  struct OverlapCase {
    const char *path;
    Kotonoha_SceneTick oldStart, newStart, oldEnd, newEnd;
    std::size_t oldSerial, newSerial;
    OrsCommandKind oldKind, newKind;
    std::size_t topSerial;
  };
  constexpr auto bg = OrsCommandKind::CreateBG;
  constexpr auto mv = OrsCommandKind::PlayMovie;
  // All 21 equal-priority pairs from the independent raw Script.GPK census
  // (lab/a6-r22-validation/visual-interval-census.json). Hard-code both
  // intervals and the expected top serial, including the two digit-boundary
  // exceptions. Do not obtain keys or intervals from ScenePlayer telemetry.
  const OverlapCase cases[] = {
      {"Script/02/02-00-A14.ORS", 2633, 2758, 2832, 2924, 16, 17, bg, bg, 17},
      {"Script/02/02-00-A34.ORS", 299, 950, 952, 1238, 3, 4, mv, mv, 4},
      {"Script/02/02-00-D53.ORS", 257, 741, 744, 1278, 3, 4, bg, bg, 4},
      {"Script/02/02-00-E21.ORS", 85, 173, 174, 326, 2, 3, bg, bg, 3},
      {"Script/02/02-00-E47.ORS", 229, 484, 492, 770, 4, 5, bg, bg, 5},
      {"Script/02/02-00-I99.ORS", 2311, 2577, 2579, 2846, 9, 10, bg, bg, 9},
      {"Script/02/02-00-K14.ORS", 1199, 1649, 1662, 1760, 8, 9, mv, bg, 9},
      {"Script/03/03-01-A15.ORS", 1761, 1927, 1930, 2002, 19, 20, bg, bg, 20},
      {"Script/03/03-01-D12.ORS", 1814, 2108, 2118, 2392, 6, 7, bg, bg, 7},
      {"Script/03/03-01-M00.ORS", 241, 424, 426, 495, 4, 5, bg, bg, 5},
      {"Script/03/03-03-B24.ORS", 120, 239, 240, 359, 2, 3, bg, bg, 3},
      {"Script/03/03-04-I17.ORS", 120, 285, 286, 727, 2, 3, bg, bg, 3},
      {"Script/03/03-07-A05.ORS", 1252, 1723, 1724, 2031, 7, 8, bg, bg, 8},
      {"Script/03/03-07-C14.ORS", 570, 776, 778, 989, 3, 4, bg, bg, 4},
      {"Script/03/03-3N-V00.ORS", 8290, 8507, 8508, 9102, 34, 35, bg, bg, 35},
      {"Script/03/03-3N-V01.ORS", 8290, 8507, 8508, 9102, 34, 35, bg, bg, 35},
      {"Script/04/04-4T-T03.ORS", 0, 68, 69, 218, 1, 2, bg, bg, 2},
      {"Script/04/04-4T-U05.ORS", 416, 760, 765, 1186, 3, 4, bg, bg, 4},
      {"Script/04/04-4Y-U23.ORS", 3203, 3503, 3504, 3552, 13, 14, mv, mv, 14},
      {"Script/04/04-Y0-E19.ORS", 0, 398, 403, 599, 1, 2, bg, bg, 2},
      {"Script/04/04-Y0-K02.ORS", 1384, 1460, 1466, 1539, 9, 10, bg, bg, 9},
  };
  static_assert(sizeof(cases) / sizeof(cases[0]) == 21);
  std::size_t verified = 0, bgPairs = 0, moviePairs = 0, mixedPairs = 0;
  std::size_t digitBoundaryPairs = 0;
  std::size_t nativeMediaCases = 0, projectedMediaCases = 0;
  const auto key = [](std::size_t serial) { return "BGS" + std::to_string(serial); };
  const auto hasRetailResource = [&](const OrsEvent &ev) {
    std::string path = ev.resourcePath;
    std::replace(path.begin(), path.end(), '\\', '/');
    const auto extensions = ev.kind == bg
        ? std::vector<std::string>{"", ".PNG", ".png", ".BMP", ".bmp"}
        : std::vector<std::string>{"", ".WMV", ".wmv", ".MP4", ".mp4"};
    return std::any_of(extensions.begin(), extensions.end(),
                       [&](const auto &ext) { return assets->contains(path + ext); });
  };
  // Real, known-decodable fixture resources from earlier native overlap cases.
  // A34's old movie is live for 653 ticks, longer than any missing K14 movie.
  // They are referenced only by the isolated test projection, never installed
  // as a runtime alias or extracted to disk.
  std::string fixtureBgA, fixtureBgB, fixtureMovie;
  for (const auto &c : cases) {
    const auto bytes = assets->read(c.path);
    OrsScript parsed, visual;
    OrsParseError parseError;
    Require(CrossDaysOrsParser::ParseCp932Bytes(bytes.data(), bytes.size(),
                                               &parsed, &parseError), parseError.message);
    for (const auto &ev : parsed.events)
      if (ev.kind == OrsCommandKind::CreateBG || ev.kind == OrsCommandKind::PlayMovie)
        visual.events.push_back(ev);
    // Independent oracle: raw authored media order and half-open intervals;
    // original string comparison (0x41d647) then stable priority-1000 draw
    // insertion (0x40b690). Seek uses the port's authored ordinal policy.
    const auto events = visual.events;
    Require(c.oldSerial > 0 && c.newSerial <= events.size() &&
                c.oldSerial < c.newSerial, "Invalid census serial");
    const auto matches = [&](std::size_t serial, Kotonoha_SceneTick begin,
                             Kotonoha_SceneTick end, OrsCommandKind kind) {
      const auto &ev = events.at(serial - 1);
      return ev.kind == kind && ev.hasStartTick && ev.hasEndTick &&
             ev.startTick == begin && ev.endTick == end;
    };
    Require(matches(c.oldSerial, c.oldStart, c.oldEnd, c.oldKind) &&
                matches(c.newSerial, c.newStart, c.newEnd, c.newKind),
            std::string("Authored overlap metadata changed: ") + c.path);
    Require(c.oldStart < c.newStart && c.newStart < c.oldEnd &&
                c.oldEnd < c.newEnd, "Unexpected census interval order");
    std::size_t overlapPairs = 0;
    for (std::size_t i = 0; i < events.size(); ++i)
      for (std::size_t j = i + 1; j < events.size(); ++j)
        if (std::max(events[i].startTick, events[j].startTick) <
            std::min(events[i].endTick, events[j].endTick))
          ++overlapPairs;
    Require(overlapPairs == 1, std::string("Census pair count changed: ") + c.path);
    const auto oldKey = key(c.oldSerial);
    const auto newKey = key(c.newSerial);
    const auto topKey = key(c.topSerial);
    Require(std::max(oldKey, newKey) == topKey, "Independent lexical census top mismatch");
    bgPairs += c.oldKind == bg && c.newKind == bg;
    moviePairs += c.oldKind == mv && c.newKind == mv;
    mixedPairs += c.oldKind != c.newKind;
    digitBoundaryPairs += c.topSerial == c.oldSerial;
    // Only visual commands, no dialogue, choice or save activity. Keep all
    // earlier media entries for stable authored BGS reconstruction. Put the
    // synthetic Next AFTER every media end so no tested end is a handoff.
    OrsEvent tail;
    tail.kind = OrsCommandKind::Next;
    tail.hasStartTick = true;
    for (const auto &ev : visual.events)
      tail.startTick = std::max(tail.startTick, ev.endTick);
    tail.startTick += 2;
    visual.events.push_back(tail);
    const auto sec = [](Kotonoha_SceneTick t) { return CrossDaysOrsParser::TickToSeconds(t); };
    const std::string path = c.path;
    const std::size_t expectedMissing =
        path == "Script/02/02-00-K14.ORS" ? 16 :
        path == "Script/04/04-4T-T03.ORS" ? 13 :
        path == "Script/04/04-4T-U05.ORS" ? 6 : 0;
    const auto missing = static_cast<std::size_t>(std::count_if(
        events.begin(), events.end(), [&](const auto &ev) {
          return !hasRetailResource(ev);
        }));
    // Raw Event01..04/Movie01..04 index census: these three scripts have
    // no matching media at all in the mounted retail archives. Fail if
    // any unexpected reference is missing; never silently substitute it.
    Require(missing == expectedMissing,
            "Unexpected retail resource availability: " + path +
            " missing=" + std::to_string(missing) +
            " expected=" + std::to_string(expectedMissing));
    if (expectedMissing) {
      Require(missing == events.size(),
              "Known absent-media projection must match the entire raw census");
      // First exercise the actual unmodified authored references. This
      // distinguishes the K14 tick-1648 failure from clock/decoder failure:
      // asset lookup fails before opening any decoder. Preserve the
      // production missing-resource diagnostic and verify both boundaries.
      CrossDaysScenePlayer unavailable(engine, assets, speakers);
      unavailable.SetSubtitlesVisible(false);
      std::string unavailableError;
      Require(unavailable.LoadParsedScript(path, visual, &unavailableError, false),
              unavailableError);
      const auto checkMissing = [&](Kotonoha_SceneTick tick,
                                    std::size_t expectedCount,
                                    std::size_t expectedSerial) {
        const auto t = unavailable.SnapshotTelemetry();
        const auto &errors = unavailable.NarrativeState().mediaErrors;
        Require(t.masterTick24Fps == tick,
                "Missing resource must not disrupt clock: " + path);
        Require(t.mediaErrorCount == expectedCount && errors.size() == expectedCount,
                "Missing resource must be reported exactly once per event: " + path);
        const auto &ev = events.at(expectedSerial - 1);
        const auto &record = errors.back();
        Require(record.kind == ev.kind && record.atTick == ev.startTick &&
                    record.eventOrdinal == ev.ordinal &&
                    record.requestedPath == ev.resourcePath &&
                    record.errorMessage == (ev.kind == bg ? "Background asset not found"
                                                          : "Movie asset not found"),
                "Wrong missing-resource diagnostic: " + path);
        Require(t.activeVisualKeys.empty() && !t.bgActive && !t.videoActive &&
                    !t.hasVisualHandoff,
                "Missing resource must not fabricate live media: " + path);
      };
      unavailable.Seek(engine.GetRenderer(), sec(c.newStart - 1));
      checkMissing(c.newStart - 1, 1u, c.oldSerial);
      unavailable.Advance(engine.GetRenderer(), 1.0 / 24.0);
      checkMissing(c.newStart, 2u, c.newSerial);
      unavailable.Stop(false);
      Require(!fixtureBgA.empty() && !fixtureBgB.empty() && !fixtureMovie.empty(),
              "Native reference fixtures not initialized");
      for (std::size_t i = 0; i < events.size(); ++i) {
        auto &ev = visual.events[i];
        ev.resourcePath = ev.kind == mv ? fixtureMovie :
                          (i % 2 == 0 ? fixtureBgA : fixtureBgB);
        Require(hasRetailResource(ev), "Test-only substitute not available: " + path);
      }
      ++projectedMediaCases;
      std::cout << "[PROJECTED MEDIA] " << path << " missing=" << missing
                << "; original missing-resource diagnostics verified; "
                   "exact authored metadata, test-only existing media references\n";
    } else {
      ++nativeMediaCases;
      if (path == "Script/02/02-00-A14.ORS") {
        fixtureBgA = events.at(c.oldSerial - 1).resourcePath;
        fixtureBgB = events.at(c.newSerial - 1).resourcePath;
      }
      if (path == "Script/02/02-00-A34.ORS")
        fixtureMovie = events.at(c.oldSerial - 1).resourcePath;
    }
    CrossDaysScenePlayer player(engine, assets, speakers);
    player.SetSubtitlesVisible(false);
    std::string error;
    Require(player.LoadParsedScript(c.path, std::move(visual), &error, false), error);
    const auto check = [&](Kotonoha_SceneTick tick, bool requireOldFrame = false) {
      player.Render(engine.GetRenderer(), 1.0f);
      const auto t = player.SnapshotTelemetry();
      const std::string where = std::string(c.path) + " tick " + std::to_string(tick);
      Require(t.masterTick24Fps == tick, "Visual overlap clock: " + where +
                  " actual=" + std::to_string(t.masterTick24Fps));
      std::string diagnostic;
      for (const auto &record : player.NarrativeState().mediaErrors)
        diagnostic += " [" + record.requestedPath + ": " + record.errorMessage + "]";
      Require(t.mediaErrorCount == 0, "Visual overlap media: " + where + diagnostic);
      std::vector<std::string> expected;
      std::vector<std::string> expectedBgs;
      std::size_t expectedMovies = 0;
      for (std::size_t i = 0; i < events.size(); ++i) {
        const auto &ev = events[i];
        if (tick < ev.startTick || tick >= ev.endTick)
          continue;
        expected.push_back(key(i + 1));
        if (ev.kind == bg)
          expectedBgs.push_back(key(i + 1));
        else
          ++expectedMovies;
      }
      // Independent ascending code-unit comparison, e.g. BGS10 < BGS9.
      std::sort(expected.begin(), expected.end());
      Require(t.activeVisualKeys == expected, "Authored overlap slots: " + where);
      Require(t.activeMovieCount == expectedMovies &&
                  t.videoActive == (expectedMovies != 0) &&
                  t.bgActive == !expectedBgs.empty(),
              "Independent authored media lifetimes: " + where);
      Require(!t.hasVisualHandoff, "No intra-scene handoff allowed: " + where);
      // Drawing can skip unavailable movie textures, but never a drawable BG,
      // reorder or draw a retired object. Require all backgrounds explicitly
      // rather than deriving their presence from the implementation's output.
      std::vector<std::string> drawnExpected;
      for (const auto &key : expected)
        if (std::find(expectedBgs.begin(), expectedBgs.end(), key) != expectedBgs.end() ||
            std::find(t.renderedVisualKeys.begin(), t.renderedVisualKeys.end(), key) !=
            t.renderedVisualKeys.end())
          drawnExpected.push_back(key);
      Require(t.renderedVisualKeys == drawnExpected, "Original overlap draw order: " + where);
      if (c.newStart <= tick && tick < c.oldEnd) {
        Require(expected.size() == 2 && expected.back() == topKey,
                "Independent census winner: " + where);
        if (std::find(expectedBgs.begin(), expectedBgs.end(), topKey) != expectedBgs.end() ||
            std::find(t.renderedVisualKeys.begin(), t.renderedVisualKeys.end(), topKey) !=
                t.renderedVisualKeys.end())
          Require(!t.renderedVisualKeys.empty() && t.renderedVisualKeys.back() == topKey,
                  "Wrong top layer at authored overlap: " + where);
      }
      if (requireOldFrame && c.oldKind == mv)
        Require(std::find(t.renderedVisualKeys.begin(), t.renderedVisualKeys.end(), oldKey) !=
                    t.renderedVisualKeys.end(),
                "Old decoded movie must survive incoming decoder start: " + where);
    };
    // Sweep all actual overlap ticks in a single forward run, including the
    // adjacent ticks. This distinguishes independent live decoders from a
    // replacement/reopen policy. Retain the existing old-frame assertion.
    player.Seek(engine.GetRenderer(), sec(c.newStart - 1));
    check(c.newStart - 1, true);
    for (auto tick = c.newStart; tick < c.oldEnd; ++tick) {
      player.Advance(engine.GetRenderer(), 1.0 / 24.0);
      check(tick, true);
    }
    player.Advance(engine.GetRenderer(), 1.0 / 24.0);
    check(c.oldEnd);
    // Seek boundaries in reverse chronological order; check all sprites,
    // including adjacent third media outside the overlap, not just the pair.
    std::vector<Kotonoha_SceneTick> edges;
    for (const auto boundary : {c.oldStart, c.newStart, c.oldEnd, c.newEnd}) {
      if (boundary > 0)
        edges.push_back(boundary - 1);
      edges.push_back(boundary);
      edges.push_back(boundary + 1);
    }
    std::sort(edges.rbegin(), edges.rend());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    for (const auto tick : edges) {
      player.Seek(engine.GetRenderer(), sec(tick));
      check(tick);
    }
    player.Stop(false);
    ++verified;
    std::cout << "[PASS] R23 " << (expectedMissing ? "projected" : "native")
              << " media overlap " << c.path
              << " [" << c.newStart << ',' << c.oldEnd << ") top=" << topKey << '\n';
  }
  Require(verified == 21 && bgPairs == 18 && moviePairs == 2 &&
              mixedPairs == 1 && digitBoundaryPairs == 2 &&
              nativeMediaCases == 18 && projectedMediaCases == 3,
          "Complete original overlap census coverage");
  std::cout << "[PASS] All 21 retail metadata overlap cases, 18 BG/BG, 2 movie/movie, "
               "1 BG/movie, 2 lexical digit-boundary reversals; "
               "18 native media, 3 projected missing-media cases\n";
}

void TestRetailFadeCensusDifferential(Kotonoha::Engine &engine) {
  using namespace CrossDays;
  using Tick = Kotonoha_SceneTick;
  constexpr auto black = OrsCommandKind::BlackFade;
  constexpr auto white = OrsCommandKind::WhiteFade;
  constexpr auto bg = OrsCommandKind::CreateBG;
  constexpr auto mv = OrsCommandKind::PlayMovie;
  struct Fade {
    OrsCommandKind kind;
    Tick start, end;
    bool in;
  };
  struct Fixture {
    const char *path;
    std::uint32_t node;
    std::vector<Fade> fades;
  };
  // Independent metadata: a6-r22-validation/visual-interval-census.json
  // (Script.GPK SHA256 b9a17e3290a9bd6cbd9a3963c62e2d89cb9ec98f1ef81a0c2faffcde44d6ff8b).
  // IN/OUT checked separately by strict CP932 raw-line matching on the lab
  // archive, not inferred from the engine's parsed events.
  const Fixture cases[] = {
      {"Script/02/02-00-A23.ORS", 139, {{white,316,328,false},{white,328,340,true},
          {white,556,568,false},{white,568,580,true},{black,840,864,false}}},
      {"Script/02/02-00-X10.ORS", 588, {{white,72,78,false},{white,78,84,true},
          {white,141,153,false},{white,153,165,true},{black,1570,1594,false}}},
      {"Script/03/03-01-A15.ORS", 626, {{black,395,419,false},{black,419,443,true},
          {white,1715,1721,false},{white,1721,1727,true},{white,1736,1742,false},
          {white,1742,1748,true},{white,1755,1761,false},{white,1761,1767,true}}},
      {"Script/04/04-4B-X00.ORS", 1330, {{black,0,20,true},{white,624,648,false},
          {white,6446,6458,false},{black,7464,7488,false}}},
      {"Script/02/02-00-N00.ORS", 525, {{white,9101,9113,false},{white,9113,9125,true},
          {white,9497,9503,false},{white,9503,9509,true},{white,9714,9726,false},
          {white,9726,9738,true},{black,10504,10528,false}}},
  };
  const fs::path packs = R"(D:\Cross Days - Retail Limpo\Packs)";
  if (!fs::exists(packs / "Script.GPK")) {
    std::cout << "[SKIP] Retail packs absent; five-scene fade census\n";
    return;
  }
  StkPidxError mountError;
  auto mounted = CrossDaysAssetProvider::CreateFromRetailDirectory(packs, &mountError);
  Require(bool(mounted), "Fade census retail mount: " + mountError.message);
  auto assets = std::shared_ptr<Kotonoha::AssetProvider>(std::move(mounted));
  CrossDaysKtrfSession session;
  Kotonoha_KtrfError graphError{};
  const auto route = fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  Require(session.OpenFile(route.string().c_str(), true, &graphError), graphError.message);
  auto synthetic = std::make_shared<SyntheticAudioProvider>();
  synthetic->AddAsset("BG/FADEBASE.BMP", MakeSolidVisualBmp(32, 96, 176));
  CrossDaysSpeakerRegistry speakers;
  auto &renderer = engine.GetRenderer();
  const auto sec = [](Tick tick) { return CrossDaysOrsParser::TickToSeconds(tick); };
  using Pixel = std::array<Uint8, 3>;
  const auto pixels = [&]() {
    Kotonoha::SurfacePtr surface(SDL_RenderReadPixels(&renderer, nullptr));
    Require(bool(surface), "Read fade census frame");
    std::array<Pixel, 5> out{};
    const std::array<std::pair<int,int>,5> samples{{
        {1,1},{3,1},{2,2},{1,3},{3,3}}};
    for (std::size_t i = 0; i < samples.size(); ++i) {
      Uint8 a = 0;
      Require(SDL_ReadSurfacePixel(surface.get(), surface->w * samples[i].first / 4,
                                  surface->h * samples[i].second / 4,
                                  &out[i][0], &out[i][1], &out[i][2], &a),
              "Read fade census pixel");
    }
    return out;
  };
  std::size_t verifiedFades = 0, nativeBgCases = 0, nativeMovieCases = 0;
  bool nativeBlack = false, nativeWhite = false;
  for (const auto &fixture : cases) {
    const std::string path = fixture.path;
    CrossDaysKtrfScene scene;
    const auto key = path.substr(7, path.size() - 7 - 4);
    Require(session.ResolveSceneKey(key, &scene, &graphError) &&
                scene.nodeIndex == fixture.node && scene.orsLogicalPath == path,
            "Fade census KTRF identity changed: " + path);
    const auto raw = assets->read(path);
    OrsScript parsed, fadeOnly, nativeVisuals, bareVisuals;
    OrsParseError parseError;
    Require(CrossDaysOrsParser::ParseCp932Bytes(raw.data(), raw.size(),
                                              &parsed, &parseError),
            "Fade census parse: " + path + " " + parseError.message);
    std::vector<OrsEvent> nativeEvents;
    Tick end = 0;
    for (const auto &ev : parsed.events) {
      if (ev.kind == black || ev.kind == white) {
        Require(fadeOnly.events.size() < fixture.fades.size(), "Extra authored fade: " + path);
        const auto &ref = fixture.fades[fadeOnly.events.size()];
        Require(ev.kind == ref.kind && ev.hasStartTick && ev.hasEndTick &&
                    ev.startTick == ref.start && ev.endTick == ref.end &&
                    ev.modeTag == (ref.in ? "IN" : "OUT"),
                "Fade census metadata mismatch: " + path);
        fadeOnly.events.push_back(ev);
        end = std::max(end, ev.endTick);
      } else if (ev.kind == bg || ev.kind == mv) {
        nativeEvents.push_back(ev);
      }
    }
    Require(fadeOnly.events.size() == fixture.fades.size(), "Missing authored fade: " + path);
    verifiedFades += fixture.fades.size();
    // 0x41cb80 integer division (lines 23–33, 63–66) and the previously
    // certified 0x4275b0 retirement predicate. Reference values are derived
    // from the independent fixture table, never the player's current state.
    const auto oracle = [&](Tick tick) {
      int alpha = 0, color = 0;
      bool live = false;
      for (const auto &ref : fixture.fades) {
        if (tick < ref.start || tick >= ref.end)
          continue;
        Require(!live, "Unexpected fade overlap in reference census: " + path);
        live = true;
        const int floorAlpha = static_cast<int>((tick - ref.start) * 255u /
                                                (ref.end - ref.start));
        alpha = ref.in ? 255 - floorAlpha : floorAlpha;
        color = ref.kind == white ? 255 : 0;
      }
      return std::pair<int,int>{alpha,color};
    };
    const auto checkComposite = [&](const std::array<Pixel,5> &base,
                                    const std::array<Pixel,5> &actual,
                                    Tick tick) {
      const auto [alpha, color] = oracle(tick);
      for (std::size_t i = 0; i < base.size(); ++i)
        for (std::size_t channel = 0; channel < 3; ++channel) {
          const double expected =
              (base[i][channel] * (255 - alpha) + color * alpha) / 255.0;
          Require(std::abs(int(actual[i][channel]) - expected) <= 3.0,
                  "Fade source-over color mismatch: " + path +
                  " tick " + std::to_string(tick));
        }
    };
    OrsEvent tail;
    tail.kind = OrsCommandKind::Next;
    tail.hasStartTick = true;
    tail.startTick = end + 3;
    // Known nonblack/nonwhite synthetic base, original fade events unchanged.
    // This isolates color, quantization and lifetime from decoder readiness.
    OrsEvent solid;
    solid.kind = bg;
    solid.rawCommand = "CreateBG";
    solid.resourcePath = "BG/FADEBASE.BMP";
    solid.modeTag = "BGS";
    solid.hasStartTick = solid.hasEndTick = true;
    solid.startTick = 0;
    solid.endTick = tail.startTick;
    OrsScript isolated = fadeOnly;
    isolated.events.insert(isolated.events.begin(), solid);
    isolated.events.push_back(tail);
    CrossDaysScenePlayer projected(engine, synthetic, speakers);
    projected.SetSubtitlesVisible(false);
    std::string error;
    Require(projected.LoadParsedScript(path, isolated, &error, false), error);
    std::array<Pixel,5> solidBase;
    solidBase.fill(Pixel{32,96,176});
    const auto checkProjected = [&](Tick tick) {
      const auto [alpha, color] = oracle(tick);
      (void)color;
      const auto t = projected.SnapshotTelemetry();
      Require(t.masterTick24Fps == tick && Near(t.fadeAlpha, alpha / 255.0),
              "Fade tick/alpha mismatch: " + path + " tick " + std::to_string(tick));
      projected.Render(renderer, 1.0f);
      checkComposite(solidBase, pixels(), tick);
    };
    // Merge nearby intervals into one window to cover rapid flashes and
    // shared OUT/IN boundaries in uninterrupted forward play.
    std::vector<std::pair<Tick,Tick>> windows;
    for (const auto &ref : fixture.fades) {
      const Tick lo = ref.start ? ref.start - 1 : 0, hi = ref.end + 1;
      if (!windows.empty() && lo <= windows.back().second + 12)
        windows.back().second = hi;
      else
        windows.emplace_back(lo, hi);
    }
    for (const auto &[lo, hi] : windows) {
      projected.Seek(renderer, sec(lo));
      checkProjected(lo);
      for (Tick tick = lo + 1; tick <= hi; ++tick) {
        projected.Advance(renderer, 1.0 / 24.0);
        checkProjected(tick);
      }
      for (Tick tick = hi; tick > lo; --tick) {
        projected.Seek(renderer, sec(tick));
        checkProjected(tick);
      }
      projected.Seek(renderer, sec(lo));
      projected.SetPlaybackRate(4.0);
      projected.Advance(renderer, sec(hi - lo) / 4.0);
      checkProjected(hi);
      projected.SetPlaybackRate(1.0);
    }
    projected.Stop(false);

    // Native visual-only projections retain authored resource paths/ticks.
    // Sample each fade edge and midpoint. Compare original BG pixels with and
    // without the authored overlay, rather than assuming the BG color.
    // Movie-only samples exercise actual decode/render and alpha telemetry;
    // do not equate two independent async decoder textures pixel-for-pixel.
    const auto available = [&](const OrsEvent &ev) {
      std::string resource = ev.resourcePath;
      std::replace(resource.begin(), resource.end(), '\\', '/');
      const auto extensions = ev.kind == bg
          ? std::vector<std::string>{"", ".PNG", ".png", ".BMP", ".bmp"}
          : std::vector<std::string>{"", ".WMV", ".wmv", ".MP4", ".mp4"};
      return std::any_of(extensions.begin(), extensions.end(),
                         [&](const auto &ext) { return assets->contains(resource + ext); });
    };
    bool checkedNativeBg = false, checkedNativeMovie = false;
    std::size_t missingNativeSamples = 0, nonSingleLayerSamples = 0;
    std::size_t nativeBgSamples = 0, movieNoFrame = 0;
    std::vector<Tick> sampleTicks;
    for (const auto &ref : fixture.fades) {
      if (ref.start) sampleTicks.push_back(ref.start - 1);
      for (Tick t : {ref.start, ref.start + 1, (ref.start + ref.end) / 2,
                     ref.end - 1, ref.end, ref.end + 1})
        sampleTicks.push_back(t);
    }
    std::sort(sampleTicks.begin(), sampleTicks.end());
    sampleTicks.erase(std::unique(sampleTicks.begin(), sampleTicks.end()), sampleTicks.end());
    for (const Tick tick : sampleTicks) {
      std::vector<OrsEvent> live;
      for (const auto &ev : nativeEvents)
        if (ev.startTick <= tick && tick < ev.endTick)
          live.push_back(ev);
      if (live.size() != 1) {
        ++nonSingleLayerSamples;
        continue;
      }
      if (!available(live.front())) {
        ++missingNativeSamples;
        continue; // explicitly not a native pixel/decode certificate
      }
      const auto &ev = live.front();
      // Test every single-background sample, at most one interior native
      // movie per fixture to bound decoder cost.
      const auto [alpha, color] = oracle(tick);
      if (ev.kind == mv && (checkedNativeMovie || alpha == 0 || alpha == 255))
        continue;
      OrsEvent nativeTail = tail;
      nativeTail.startTick = std::max(tail.startTick, ev.endTick + 2);
      nativeVisuals = fadeOnly;
      nativeVisuals.events.insert(nativeVisuals.events.begin(), ev);
      nativeVisuals.events.push_back(nativeTail);
      CrossDaysScenePlayer actual(engine, assets, speakers);
      actual.SetSubtitlesVisible(false);
      Require(actual.LoadParsedScript(path, nativeVisuals, &error, false), error);
      actual.Seek(renderer, sec(tick));
      actual.Render(renderer, 1.0f);
      const auto tel = actual.SnapshotTelemetry();
      Require(tel.masterTick24Fps == tick && Near(tel.fadeAlpha, alpha / 255.0) &&
                  tel.mediaErrorCount == 0 && !tel.hasVisualHandoff,
              "Native fade/media mismatch: " + path + " tick " + std::to_string(tick));
      if (ev.kind == bg) {
        Require(tel.bgActive && !tel.renderedVisualKeys.empty(),
                "Native BG failed to draw: " + path);
        const auto faded = pixels();
        bareVisuals.events = {ev, nativeTail};
        CrossDaysScenePlayer bare(engine, assets, speakers);
        bare.SetSubtitlesVisible(false);
        Require(bare.LoadParsedScript(path, bareVisuals, &error, false), error);
        bare.Seek(renderer, sec(tick));
        bare.Render(renderer, 1.0f);
        Require(!bare.SnapshotTelemetry().renderedVisualKeys.empty(),
                "Native unfaded BG failed to draw: " + path);
        checkComposite(pixels(), faded, tick);
        checkedNativeBg = true;
        ++nativeBgSamples;
        nativeBlack |= alpha > 0 && color == 0;
        nativeWhite |= alpha > 0 && color == 255;
      } else {
        Require(tel.videoActive, "Native movie must be authored-live: " + path);
        if (tel.videoHasFrame) {
          Require(!tel.renderedVisualKeys.empty(), "Decoded native movie not drawn: " + path);
          checkedNativeMovie = true;
        } else
          ++movieNoFrame;
      }
      actual.Stop(false);
    }
    nativeBgCases += checkedNativeBg;
    nativeMovieCases += checkedNativeMovie;
    std::cout << "[PASS] Fade census node=" << fixture.node << ' ' << path
              << " fades=" << fixture.fades.size()
              << " nativeBGsamples=" << nativeBgSamples << " nativeMovie=" << checkedNativeMovie
              << " missingMediaSamples=" << missingNativeSamples
              << " noSingleLayer=" << nonSingleLayerSamples
              << " movieNoFrame=" << movieNoFrame << '\n';
  }
  Require(verifiedFades == 29 && nativeBgCases >= 2 && nativeBlack && nativeWhite,
          "Fade census must cover all 29 authored fades and native BG pixels of both colors");
  Require(nativeMovieCases >= 1, "At least one real decoded movie fade must be rendered");
  std::cout << "[PASS] Independent five-scene fade census: 29 authored fades; native BG/movie render coverage\n";
}

void TestRetailNode80Fade(Kotonoha::Engine &engine) {
  using namespace CrossDays;
  const fs::path retailPacks = R"(D:\Cross Days - Retail Limpo\Packs)";
  if (!fs::exists(retailPacks / "Script.GPK")) {
    std::cout << "[SKIP] Retail packs absent; node 80 fade metadata\n";
    return;
  }
  StkPidxError mountError;
  auto provider = CrossDaysAssetProvider::CreateFromRetailDirectory(
      retailPacks, &mountError);
  Require(provider != nullptr, "Node 80 mount failed: " + mountError.message);
  constexpr const char *path = "Script/01/01-00-J01.ORS";
  const auto raw = provider->read(path);
  OrsScript parsed;
  OrsParseError parseError;
  Require(CrossDaysOrsParser::ParseCp932Bytes(raw.data(), raw.size(), &parsed,
                                            &parseError),
          "Node 80 parse failed: " + parseError.message);

  // Project the actual retail fade events into an isolated timeline. This
  // avoids decoding media or exporting any original dialogue/script text.
  OrsScript fades;
  // Keep metadata-only independent reference events before moving the projection.
  std::vector<OrsEvent> visualEvents;
  Kotonoha_SceneTick duration = 0;
  constexpr double reportedSeconds = 29.63;
  constexpr Kotonoha_SceneTick reportedTick = 711;
  double expectedAlpha = 0.0;
  std::size_t activeCount = 0;
  for (const auto &ev : parsed.events) {
    if (ev.hasStartTick)
      duration = std::max(duration, ev.startTick);
    if (ev.hasEndTick)
      duration = std::max(duration, ev.endTick);
    if (ev.kind == OrsCommandKind::CreateBG || ev.kind == OrsCommandKind::PlayMovie) {
      visualEvents.push_back(ev);
      std::cout << "[NODE80] " << ev.rawCommand << " ordinal=" << ev.ordinal
                << " startTick=" << ev.startTick << " endTick=" << ev.endTick
                << '\n';
    }
    if (ev.kind != OrsCommandKind::WhiteFade &&
        ev.kind != OrsCommandKind::BlackFade)
      continue;
    fades.events.push_back(ev);
    std::cout << "[NODE80] " << ev.rawCommand << ' ' << ev.modeTag
              << " startTick=" << ev.startTick << " endTick=" << ev.endTick
              << '\n';
    if (ev.startTick <= reportedTick && reportedTick < ev.endTick) {
      ++activeCount;
      const auto progress = (reportedTick - ev.startTick) * 255u /
                            (ev.endTick - ev.startTick);
      expectedAlpha = (ev.modeTag == "IN" ? 255u - progress : progress) /
                      255.0;
    }
  }
  Require(duration > reportedTick, "Node 80 ends before reported time");
  Require(!fades.events.empty(), "Node 80 has no authored fade events");
  const auto fadeEvents = fades.events;
  const auto expectedCoverage = [&](Kotonoha_SceneTick tick) {
    double uncovered = 1.0;
    for (const auto &ev : fadeEvents) {
      if (!ev.hasStartTick || !ev.hasEndTick || tick < ev.startTick ||
          tick >= ev.endTick)
        continue;
      const auto ramp = (tick - ev.startTick) * 255u /
                        (ev.endTick - ev.startTick);
      const auto alpha = ev.modeTag == "IN" ? 255u - ramp : ramp;
      uncovered *= 1.0 - alpha / 255.0;
    }
    return 1.0 - uncovered;
  };
  expectedAlpha = expectedCoverage(reportedTick);
  OrsEvent tail;
  tail.kind = OrsCommandKind::Next;
  tail.hasStartTick = true;
  tail.startTick = duration;
  fades.events.push_back(tail);

  CrossDaysSpeakerRegistry speakers;
  CrossDaysScenePlayer player(engine, nullptr, speakers);
  std::string error;
  Require(player.LoadParsedScript(path, std::move(fades), &error, false),
          error);
  player.Seek(engine.GetRenderer(), reportedSeconds);
  const auto actualAlpha = player.SnapshotTelemetry().fadeAlpha;
  std::cout << "[NODE80] seconds=" << reportedSeconds
            << " tick=" << reportedTick << " active=" << activeCount
            << " expectedAlpha=" << expectedAlpha
            << " actualAlpha=" << actualAlpha << '\n';
  Require(Near(actualAlpha, expectedAlpha),
          "Node 80 alpha differs from original half-open 24Hz fade contract");

  // Exhaustive integer-tick sweeps across both owner-reported windows.
  // 0x41cb80: quantized alpha, 0x4275b0: exact exclusive end.
  // Also reconstruct in reverse order to expose stale state after seeks.
  const std::vector<std::pair<Kotonoha_SceneTick, Kotonoha_SceneTick>> windows{
      {528, 720}, {984, 1033}};
  const auto checkFadeTick = [&](Kotonoha_SceneTick tick) {
    const auto t = player.SnapshotTelemetry();
    Require(t.masterTick24Fps == tick, "Node 80 fade clock drift");
    Require(Near(t.fadeAlpha, expectedCoverage(tick)),
            "Node 80 fade coverage mismatch at tick " + std::to_string(tick));
  };
  for (const auto &[first, last] : windows) {
    player.Seek(engine.GetRenderer(), CrossDaysOrsParser::TickToSeconds(first));
    checkFadeTick(first);
    for (auto tick = first + 1; tick <= last; ++tick) {
      player.Advance(engine.GetRenderer(), 1.0 / 24.0);
      checkFadeTick(tick);
    }
    for (auto tick = last; tick > first; --tick) {
      player.Seek(engine.GetRenderer(), CrossDaysOrsParser::TickToSeconds(tick));
      checkFadeTick(tick);
    }
  }

  // Also exercise actual retail media, not only the isolated fade projection.
  auto sharedProvider = std::shared_ptr<Kotonoha::AssetProvider>(std::move(provider));
  CrossDaysScenePlayer actual(engine, sharedProvider, speakers);
  Require(actual.LoadSceneFromProvider(path, &error, false), error);
  actual.Seek(engine.GetRenderer(), reportedSeconds);
  actual.Render(engine.GetRenderer(), 1.0f);
  const auto tel = actual.SnapshotTelemetry();
  Require(Near(tel.fadeAlpha, expectedAlpha),
          "Actual retail node 80 must not retain a white fade");
  Require(tel.mediaErrorCount == 0 && (tel.bgActive || tel.videoHasFrame),
          "Actual retail node 80 must have a visible scene layer");
  Kotonoha::SurfacePtr pixels(SDL_RenderReadPixels(&engine.GetRenderer(), nullptr));
  Require(bool(pixels), "Read actual retail node 80 frame");
  Kotonoha::SurfacePtr rgba(SDL_ConvertSurface(pixels.get(), SDL_PIXELFORMAT_RGBA32));
  Require(bool(rgba), "Convert actual retail node 80 frame");
  size_t nonwhite = 0, samples = 0;
  for (int y = rgba->h / 10; y < rgba->h * 8 / 10; y += 4) {
    const auto *row = static_cast<const Uint8 *>(rgba->pixels) + y * rgba->pitch;
    for (int x = rgba->w / 10; x < rgba->w * 9 / 10; x += 4) {
      const auto *p = row + x * 4;
      if (p[0] < 245 || p[1] < 245 || p[2] < 245)
        ++nonwhite;
      ++samples;
    }
  }
  Require(nonwhite > samples / 10, "Node 80 scene must not be obscured by white");
  std::cout << "[NODE80] actual media nonwhite samples=" << nonwhite
            << "/" << samples << '\n';
  if (const char *out = std::getenv("CROSS_DAYS_NODE80_CAPTURE")) {
    Require(SDL_SaveBMP(pixels.get(), out), "Save private node 80 QA frame");
  }

  // 0x423a90 (CreateBG) and 0x426ae0 (PlayMovie) mark their independent
  // timed objects finished at currentTick >= endTick. Verify active media
  // separately from fade coverage, not merely that some pixel is non-white.
  Require(!visualEvents.empty(), "Node 80 has no authored visual media");
  actual.SetSubtitlesVisible(false);
  const auto checkVisualTick = [&](Kotonoha_SceneTick tick) {
    bool expectBg = false, expectMovie = false;
    for (const auto &ev : visualEvents) {
      if (ev.hasStartTick && ev.hasEndTick && ev.startTick <= tick &&
          tick < ev.endTick) {
        expectBg |= ev.kind == OrsCommandKind::CreateBG;
        expectMovie |= ev.kind == OrsCommandKind::PlayMovie;
      }
    }
    actual.Render(engine.GetRenderer(), 1.0f);
    const auto t = actual.SnapshotTelemetry();
    const std::string where = " at node 80 tick " + std::to_string(tick);
    Require(t.masterTick24Fps == tick, "Media clock drift" + where);
    Require(Near(t.fadeAlpha, expectedCoverage(tick)), "Live fade mismatch" + where);
    Require(t.mediaErrorCount == 0, "Media decode error" + where);
    Require(t.bgActive == expectBg, "BG lifetime differs from original" + where);
    Require(t.videoActive == expectMovie, "Movie lifetime differs from original" + where);
    if (expectMovie && !expectBg && expectedCoverage(tick) < 0.95)
      Require(t.videoHasFrame, "Active movie without decoded frame" + where);
  };
  for (const auto &[first, last] : windows) {
    actual.Seek(engine.GetRenderer(), CrossDaysOrsParser::TickToSeconds(first));
    checkVisualTick(first);
    for (auto tick = first + 1; tick <= last; ++tick) {
      actual.Advance(engine.GetRenderer(), 1.0 / 24.0);
      checkVisualTick(tick);
    }
    // Seek exact boundaries and their neighbours in a different order.
    for (const auto &ev : visualEvents) {
      for (const auto boundary : {ev.startTick, ev.endTick}) {
        if (boundary <= first || boundary >= last)
          continue;
        for (const auto tick : {boundary + 1, boundary, boundary - 1}) {
          actual.Seek(engine.GetRenderer(), CrossDaysOrsParser::TickToSeconds(tick));
          checkVisualTick(tick);
        }
      }
    }
  }
  std::cout << "[PASS] Node 80 full fade/media tick windows 22–30/41–43s\n";

  // Use an actual node-80 movie resource without exporting it; the authored
  // synthetic timing isolates the exact end tick, genuine gap and Next handoff.
  const auto movie = std::find_if(visualEvents.begin(), visualEvents.end(),
      [](const auto &ev) {
        return ev.kind == OrsCommandKind::PlayMovie && ev.hasStartTick &&
               ev.hasEndTick && ev.endTick - ev.startTick >= 24u;
      });
  Require(movie != visualEvents.end(), "No node 80 movie suitable for lifetime fixture");
  actual.Stop(false);
  CrossDaysScenePlayer moviePlayer(engine, sharedProvider, speakers);
  moviePlayer.SetSubtitlesVisible(false);
  const auto makeMovieScript = [&](Kotonoha_SceneTick begin,
                                   Kotonoha_SceneTick end,
                                   Kotonoha_SceneTick next) {
    OrsScript script;
    auto ev = *movie;
    ev.startTick = begin;
    ev.endTick = end;
    script.events.push_back(ev);
    OrsEvent tail;
    tail.kind = OrsCommandKind::Next;
    tail.hasStartTick = true;
    tail.startTick = next;
    script.events.push_back(tail);
    return script;
  };
  const auto checkMovie = [&](bool active, bool handoff) {
    moviePlayer.Render(engine.GetRenderer(), 1.0f);
    const auto t = moviePlayer.SnapshotTelemetry();
    Require(t.videoActive == active && t.hasVisualHandoff == handoff,
            "Isolated real movie lifetime/handoff mismatch");
    if (active)
      Require(t.videoHasFrame, "Isolated real movie has no decoded frame");
    Require(t.mediaErrorCount == 0, "Isolated real movie decode error");
  };
  Require(moviePlayer.LoadParsedScript("Script/TEST/MOVIE.ORS",
      makeMovieScript(0, 24, 48), &error, false), error);
  moviePlayer.Advance(engine.GetRenderer(), 23.0 / 24.0);
  checkMovie(true, false);
  moviePlayer.Advance(engine.GetRenderer(), 1.0 / 24.0);
  checkMovie(false, false);
  moviePlayer.Seek(engine.GetRenderer(), 1.25);
  checkMovie(false, false);
  moviePlayer.Seek(engine.GetRenderer(), 0.5);
  checkMovie(true, false);
  moviePlayer.Advance(engine.GetRenderer(), 1.5);
  checkMovie(false, false);
  Require(moviePlayer.LoadParsedScript("Script/TEST/MOVIE_NEXT.ORS",
      makeMovieScript(0, 24, 24), &error, false), error);
  moviePlayer.Advance(engine.GetRenderer(), 23.0 / 24.0);
  checkMovie(true, false);
  moviePlayer.Advance(engine.GetRenderer(), 1.0 / 24.0);
  checkMovie(false, true);
  Require(moviePlayer.LoadParsedScript("Script/TEST/MOVIE_INCOMING.ORS",
      makeMovieScript(12, 36, 48), &error, true), error);
  moviePlayer.Advance(engine.GetRenderer(), 0.25);
  checkMovie(false, true);
  moviePlayer.Advance(engine.GetRenderer(), 0.25);
  checkMovie(true, false);
  moviePlayer.Advance(engine.GetRenderer(), 1.0);
  checkMovie(false, false);
  for (bool seek : {false, true}) {
    Require(moviePlayer.LoadParsedScript("Script/TEST/MOVIE_EDGE.ORS",
        makeMovieScript(24, 48, 72), &error, false), error);
    constexpr double halfEpsilon = 0.5e-6;
    if (seek)
      moviePlayer.Seek(engine.GetRenderer(), 1.0 - halfEpsilon);
    else
      moviePlayer.Advance(engine.GetRenderer(), 1.0 - halfEpsilon);
    const auto before = moviePlayer.SnapshotTelemetry();
    Require(before.masterTick24Fps == 23u && !before.videoActive &&
                before.executedCommandCounts.count("PlayMovie") == 0u,
            "Movie command consumed before exact start tick");
    moviePlayer.Advance(engine.GetRenderer(), halfEpsilon);
    auto at = moviePlayer.SnapshotTelemetry();
    Require(at.masterTick24Fps == 24u && at.videoActive &&
                at.executedCommandCounts["PlayMovie"] == 1u &&
                at.mediaErrorCount == 0u,
            "Movie command lost at exact start after sub-tick advance/seek");
    moviePlayer.Advance(engine.GetRenderer(), halfEpsilon);
    at = moviePlayer.SnapshotTelemetry();
    Require(at.executedCommandCounts["PlayMovie"] == 1u,
            "Movie command repeated inside same tick");
  }
  std::cout << "[PASS] Real movie exact expiry, authored gap and Next handoff\n";
  moviePlayer.Stop(false);
  TestRetailVisualOverlaps(engine, sharedProvider, speakers);
}

// ---------------------------------------------------------------------------
// Test 2: Refcounted Pause/Resume concurrency matrix (+ runtime integration).
// ---------------------------------------------------------------------------
void TestRefcountedPauseConcurrency(Kotonoha::Engine &engine) {
  using namespace CrossDays;
  using PR = CrossDaysScenePlayer::PauseReason;

  const std::string ors = std::string("[PrintText]=\"00:00:00, ") + kYuuCp932 +
                          ", Hold test, 00:10:00\";\r\n"
                          "[Next]=\"00:10:00\";\r\n";
  const OrsScript parsed = ParseOrs(ors);
  CrossDaysSpeakerRegistry speakers;
  CrossDaysScenePlayer player(engine, nullptr, speakers);
  std::string err;
  Require(player.LoadParsedScript("Script/TEST/PAUSE.ORS", parsed, &err, false),
          err);

  RefCountPauseModel ref;
  auto sync = [&](const char *step) {
    Require(player.IsPaused() == ref.IsPaused(),
            std::string("Pause state diverged from +0x178 model at: ") + step);
    Require(static_cast<int>(player.PauseHoldCount()) == ref.refCount,
            std::string("Pause hold count diverged at: ") + step);
  };

  // A: Manual -> Modal -> close Modal -> still paused.
  player.AcquirePauseHold(PR::Manual);
  ref.Acquire(0);
  sync("Manual");
  player.AcquirePauseHold(PR::ModalOverlay);
  ref.Acquire(1);
  sync("Manual+Modal");
  player.AcquirePauseHold(PR::ModalOverlay); // idempotent like manual flag
  sync("Modal re-acquire idempotent");
  player.ReleasePauseHold(PR::ModalOverlay);
  ref.Release(1);
  sync("Modal released");
  Require(player.IsPaused(), "Closing a modal MUST NOT resume manual pause");
  const double frozen = player.PositionSeconds();
  player.Advance(engine.GetRenderer(), 1.0);
  Require(player.PositionSeconds() == frozen, "Clock advanced while paused");

  // B: Manual + FocusLoss -> focus gained -> still paused.
  player.AcquirePauseHold(PR::FocusLoss);
  ref.Acquire(2);
  sync("Manual+Focus");
  player.ReleasePauseHold(PR::FocusLoss);
  ref.Release(2);
  sync("Focus released");
  Require(player.IsPaused(), "Regaining focus MUST NOT resume manual pause");

  // 1 -> 0 resumes.
  player.ReleasePauseHold(PR::Manual);
  ref.Release(0);
  sync("All released");
  player.Advance(engine.GetRenderer(), 0.5);
  Require(Near(player.PositionSeconds(), 0.5, 1e-6),
          "Clock failed to advance after 1->0 resume");

  // C: Modal + Focus, release in reverse order.
  player.AcquirePauseHold(PR::ModalOverlay);
  ref.Acquire(1);
  player.AcquirePauseHold(PR::FocusLoss);
  ref.Acquire(2);
  sync("Modal+Focus");
  player.ReleasePauseHold(PR::FocusLoss);
  ref.Release(2);
  sync("Focus released, Modal held");
  Require(player.IsPaused(), "Modal must still hold pause");
  player.ReleasePauseHold(PR::ModalOverlay);
  ref.Release(1);
  sync("Both released");

  // D: Back / Load / Title clear every hold.
  player.AcquirePauseHold(PR::Manual);
  player.AcquirePauseHold(PR::ModalOverlay);
  player.ClearAllPauseHolds();
  ref.Reset();
  sync("ClearAllPauseHolds");
  player.AcquirePauseHold(PR::Manual);
  Require(player.LoadParsedScript("Script/TEST/PAUSE.ORS", parsed, &err, false),
          err);
  ref.Reset();
  sync("Scene reload clears holds");

  std::cout << "[PASS] Test 2a: Refcounted pause matrix vs +0x178 model\n";
}

void TestRuntimePauseIntegration() {
  using namespace CrossDays;
  using PR = CrossDaysScenePlayer::PauseReason;
  const fs::path retailPacks = R"(D:\Cross Days - Retail Limpo\Packs)";
  if (!fs::exists(retailPacks / "Script.GPK") ||
      !fs::exists(retailPacks / "System.GPK")) {
    std::cout << "[SKIP] Retail packs absent; runtime pause integration\n";
    return;
  }
  const fs::path work = MakeTempDir("pause-rt");
  CrossDaysLaunchConfig cfg;
  cfg.packsDir = retailPacks;
  cfg.documentsDir = work / "docs";
  cfg.configDir = work / "cfg";
  cfg.ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  cfg.stylesAssPath = fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  cfg.headlessSmoke = true;
  cfg.skipIntro = true;
  Kotonoha::EngineOptions eo;
  eo.rendererOverride = "software";
  eo.persistSettings = false;
  eo.subtitleStylePath = cfg.stylesAssPath.string();
  CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, eo);
  struct Guard {
    CrossDaysGameRuntime &r;
    fs::path w;
    ~Guard() {
      r.Shutdown();
      std::error_code ec;
      fs::remove_all(w, ec);
    }
  } guard{rt, work};

  std::string err;
  Require(rt.TriggerCommand("title.new_game", &err), err);
  Require(rt.CurrentScreen() == InteractiveScreen::Playing, "Not Playing");
  auto &sp = rt.ScenePlayer();

  // SPACE -> Manual hold.
  Require(rt.onEvent(MakeKeyEvent(SDLK_SPACE)), "SPACE pause failed");
  Require(sp.HasPauseHold(PR::Manual) && sp.PauseHoldCount() == 1u,
          "Manual hold not acquired");
  // OS auto-repeat SPACE must be ignored (no double toggle).
  Require(!rt.onEvent(MakeKeyEvent(SDLK_SPACE, SDL_KMOD_NONE, true)),
          "Auto-repeat SPACE must be ignored");
  Require(sp.HasPauseHold(PR::Manual), "Auto-repeat SPACE toggled pause");

  // Options open/close keeps manual pause.
  Require(rt.onEvent(MakeKeyEvent(SDLK_O, SDL_KMOD_LCTRL)), "Ctrl+O failed");
  Require(rt.CurrentScreen() == InteractiveScreen::Options, "Options not open");
  Require(sp.PauseHoldCount() == 2u, "Expected Manual+Modal = 2 holds");
  Require(rt.TriggerCommand("nav.back", &err), err);
  Require(rt.CurrentScreen() == InteractiveScreen::Playing, "Not back to Playing");
  Require(sp.IsPaused() && sp.HasPauseHold(PR::Manual) &&
              sp.PauseHoldCount() == 1u,
          "Closing Options clobbered manual pause (A6-R3 divergence)");

  // Focus loss/gain keeps manual pause.
  SDL_Event fl{};
  fl.type = SDL_EVENT_WINDOW_FOCUS_LOST;
  rt.onEvent(fl);
  Require(sp.PauseHoldCount() == 2u, "Expected Manual+Focus = 2 holds");
  SDL_Event fg{};
  fg.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
  rt.onEvent(fg);
  Require(sp.IsPaused() && sp.PauseHoldCount() == 1u,
          "Focus gain clobbered manual pause (A6-R3 divergence)");
  const double frozen = sp.PositionSeconds();
  rt.StepSimulation(0.5);
  Require(Near(sp.PositionSeconds(), frozen, 1e-9), "Clock moved while paused");

  // SPACE releases the last hold.
  Require(rt.onEvent(MakeKeyEvent(SDLK_SPACE)), "SPACE resume failed");
  Require(!sp.IsPaused() && sp.PauseHoldCount() == 0u, "Resume failed");

  // Focus loss alone pauses and resumes (A6-R3 behaviour preserved).
  rt.onEvent(fl);
  Require(sp.IsPaused() && sp.HasPauseHold(PR::FocusLoss), "Focus loss pause");
  rt.onEvent(fg);
  Require(!sp.IsPaused(), "Focus gain must resume when no other hold");

  std::cout << "[PASS] Test 2b: Runtime Manual/Options/Focus pause integration"
               " + auto-repeat guard\n";
}

// ---------------------------------------------------------------------------
// Test 3: Measurable synthetic PCM + Speed x Audio matrix.
// ---------------------------------------------------------------------------
void TestSyntheticPcmAndSpeedAudioMatrix(Kotonoha::Engine &engine) {
  using namespace CrossDays;

  const auto bgmWav = MakeSyntheticWavPcm16Stereo(6.0, 440.0);
  const auto v1Wav = MakeSyntheticWavPcm16Stereo(1.0, 880.0);
  const auto v2Wav = MakeSyntheticWavPcm16Stereo(1.0, 1320.0);
  const auto seWav = MakeSyntheticWavPcm16Stereo(0.8, 660.0);
  VerifyWavPcmContinuity(bgmWav, 6u * 48000u);
  VerifyWavPcmContinuity(v1Wav, 48000u);
  VerifyWavPcmContinuity(v2Wav, 48000u);
  VerifyWavPcmContinuity(seWav, 38400u);

  auto provider = std::make_shared<SyntheticAudioProvider>();
  provider->AddAsset("BGM/CD_BGM/a6r4bgm.OGG", bgmWav); // WAV payload, probed
  provider->AddAsset("Voice01/a6r4v1.WAV", v1Wav);
  provider->AddAsset("Voice01/a6r4v2.WAV", v2Wav);
  provider->AddAsset("Se/a6r4se.WAV", seWav);

  const OrsScript parsed = ParseOrs(
      "[PlayBgm]=\"00:00:00, BGM/CD_BGM/a6r4bgm, 00:06:00\";\r\n"
      "[PlayVoice]=\"00:00:00, Voice01/a6r4v1, 0, kot, 00:01:00\";\r\n"
      "[PlaySe]=\"00:00:00, 0, Se/a6r4se, 00:00:20\";\r\n"
      "[PlayVoice]=\"00:01:12, Voice01/a6r4v2, 0, kot, 00:02:12\";\r\n"
      "[Next]=\"00:06:00\";\r\n");

  CrossDaysSpeakerRegistry speakers;
  CrossDaysScenePlayer player(engine, provider, speakers);
  std::string err;
  Require(player.LoadParsedScript("Script/TEST/PCM01.ORS", parsed, &err, false),
          err);

  player.SetPlaybackRate(OrsVmReferenceModel::SpeedFromIndex(0));
  player.Advance(engine.GetRenderer(), 0.25);
  auto t = player.SnapshotTelemetry();
  Require(t.mediaErrorCount == 0u,
          "Synthetic PCM media errors: " + std::to_string(t.mediaErrorCount));
  Require(t.bgmActive && t.bgmInstanceId != 0u, "BGM failed to start");
  Require(!t.audioMutedBySpeed, "x1 must not mute scene audio");
  Require(t.activeVoiceCount == 1u, "Voice 1 must be active at 0.25s");
  Require(t.activeSeChannels == 1u, "SE must be active at 0.25s");
  const std::uint64_t bgmId = t.bgmInstanceId;

  // Full 5-entry speed matrix vs independent mute rule.
  for (int idx = 0; idx < 5; ++idx) {
    const double spd = OrsVmReferenceModel::SpeedFromIndex(idx);
    player.SetPlaybackRate(spd);
    Require(Near(player.PlaybackRate(), spd), "Speed clamped at idx " +
                                                  std::to_string(idx));
    Require(player.IsAudioMutedBySpeed() ==
                OrsVmReferenceModel::ShouldMuteSceneAudio(spd),
            "Speed mute rule diverged at idx " + std::to_string(idx));
    Require(player.SnapshotTelemetry().bgmInstanceId == bgmId,
            "BGM restarted on speed change idx " + std::to_string(idx));
  }

  // x2 -> x4 -> x2 continuity.
  player.SetPlaybackRate(2.0);
  player.Advance(engine.GetRenderer(), 0.05); // 0.35s
  player.SetPlaybackRate(4.0);
  player.Advance(engine.GetRenderer(), 0.025); // 0.45s
  player.SetPlaybackRate(2.0);
  t = player.SnapshotTelemetry();
  Require(!t.audioMutedBySpeed && t.bgmInstanceId == bgmId &&
              t.activeVoiceCount == 1u,
          "x2->x4->x2 broke BGM/voice continuity");

  // x32 (24x) fast-forward past every short cue: stale voice/SE expire
  // (FUN_0041f420 / FUN_0041e280) and late voice 2 is never spawned.
  player.SetPlaybackRate(24.0);
  player.Advance(engine.GetRenderer(), 0.15); // +3.6s -> 4.05s
  t = player.SnapshotTelemetry();
  Require(t.bgmActive && t.bgmInstanceId == bgmId, "BGM lost during 24x");
  Require(t.activeVoiceCount == 0u, "Stale voices must expire under 24x mute");
  Require(t.activeSeChannels == 0u, "Stale SE must expire under 24x mute");
  Require(t.executedCommandCounts["PlayVoice"] == 2u,
          "Both PlayVoice events must be accounted for");

  // x32 -> x1: no stale voice resurrected, same BGM, zero backward regression.
  player.SetPlaybackRate(1.0);
  player.Advance(engine.GetRenderer(), 0.10);
  t = player.SnapshotTelemetry();
  Require(!t.audioMutedBySpeed, "x1 must unmute");
  Require(t.bgmActive && t.bgmInstanceId == bgmId, "BGM restarted on x32->x1");
  Require(t.activeVoiceCount == 0u, "Stale voice resurrected after x32->x1");
  Require(t.unexpectedBackwardAudioRegressions == 0u,
          "Backward audio regression detected");

  // User mute is independent of speed mute (mixer channels untouched).
  for (const char *ch : {"bgm", "voice", "se"}) {
    auto c = engine.GetAudio().channel(ch);
    Require(c && !c->isMuted(),
            std::string("Speed mute must not alter user mixer mute: ") + ch);
  }

  std::cout << "[PASS] Test 3: Synthetic PCM continuity + Speed x Audio matrix"
               " (x2->x4->x2, x32->x1, stale cue expiry)\n";
}

// ---------------------------------------------------------------------------
// Test 4: Real rendered ASS + SetSELECT coexistence across 4 grids.
// ---------------------------------------------------------------------------
void TestAssChoiceVisualCoexistence() {
  using namespace CrossDays;
  const fs::path retailPacks = R"(D:\Cross Days - Retail Limpo\Packs)";
  if (!fs::exists(retailPacks / "Script.GPK") ||
      !fs::exists(retailPacks / "System.GPK")) {
    std::cout << "[SKIP] Retail packs absent; visual coexistence\n";
    return;
  }
  const fs::path outDir =
      R"(D:\Dev\_research\CrossDays-Laboratory-20261123\a6-r4-visual-qa)";
  const fs::path work = MakeTempDir("visual");
  CrossDaysLaunchConfig cfg;
  cfg.packsDir = retailPacks;
  cfg.documentsDir = work / "docs";
  cfg.configDir = work / "cfg";
  cfg.ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  cfg.stylesAssPath = fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  cfg.headlessSmoke = true;
  cfg.skipIntro = true;
  Kotonoha::EngineOptions eo;
  eo.rendererOverride = "software";
  eo.persistSettings = false;
  eo.subtitleStylePath = cfg.stylesAssPath.string();
  CrossDaysGameRuntime rt(cfg);
  Kotonoha::Engine engine(rt, eo);
  struct Guard {
    CrossDaysGameRuntime &r;
    fs::path w;
    ~Guard() {
      r.Shutdown();
      std::error_code ec;
      fs::remove_all(w, ec);
    }
  } guard{rt, work};
  Require(engine.GetSubtitleStyle().has_value(),
          "styles.ass must be loaded unmodified (REQ-004)");

  std::string err;
  Require(rt.TriggerCommand("title.new_game", &err), err);
  for (int i = 0; i < 12; ++i)
    rt.StepSimulation(0.5); // let any episode Telop finish (<= 120 ticks)

  // 2-line subtitle overlapping a 2-option SetSELECT (shape of 124/155 retail
  // choices; longest retail overlap 04/04-A0-B12 is multiline).
  const OrsScript parsed = ParseOrs(
      std::string("[PrintText]=\"00:00:00, ") + kYuuCp932 +
      ", I wanted to ask you about Roka and the club\\nbefore we head home "
      "together today, 00:05:00\";\r\n"
      "[SetSELECT]=\"00:00:00, Ask about Roka..., About the club..., "
      "00:05:00\";\r\n"
      "[Next]=\"00:05:00\";\r\n");
  Require(rt.ScenePlayer().LoadParsedScript("Script/TEST/COEXIST.ORS", parsed,
                                            &err, false),
          err);
  rt.StepSimulation(0.20);
  Require(rt.IsChoiceOverlayActive(), "Choice overlay must be active");

  for (int pass = 0; pass < 4; ++pass) {
    const ResolutionGrid grid = rt.ActiveResolution();
    const auto layout = CrossDaysUiLayout::ForGrid(grid);
    const std::string tag =
        std::to_string(layout.width) + "x" + std::to_string(layout.height);

    // Original choice coordinates are untouched (FUN_00427ac0 table).
    const SDL_FRect base =
        CrossDaysUiRenderPlans::ComputeOriginalChoiceSlotRectBase(2, 0, grid);
    const SDL_FRect logical =
        layout.ProjectToLogical1280x720(base.x, base.y, base.w, base.h);
    const float expectedTop = (grid == ResolutionGrid::Res800x450)   ? 674.4f
                              : (grid == ResolutionGrid::Res800x600) ? 637.65f
                                                                     : 680.0f;
    Require(std::fabs(logical.y - expectedTop) < 0.5f,
            "Original choice Y drifted at " + tag + ": " +
                std::to_string(logical.y));

    const fs::path bmp = outDir / ("ass_choice_coexist_" + tag + ".bmp");
    Require(rt.SaveScreenshotBmp(bmp), "SaveScreenshotBmp failed " + tag);
    Require(rt.ScenePlayer().Subtitles().ActiveChoiceAvoidanceMarginV() == 108,
            "ASS choice-avoidance MarginV must be 108 during visible choice");

    Kotonoha::SurfacePtr raw(SDL_LoadBMP(bmp.string().c_str()));
    Require(raw != nullptr, "Failed to reload " + bmp.string());
    Kotonoha::SurfacePtr rgba(SDL_ConvertSurface(raw.get(), SDL_PIXELFORMAT_RGBA32));
    Require(rgba != nullptr, "SDL_ConvertSurface failed");
    const double sy = static_cast<double>(rgba->h) / 720.0;
    const double sx = static_cast<double>(rgba->w) / 1280.0;
    const int split = static_cast<int>(std::floor(logical.y - 6.0f));
    int subMax = -1, choiceMin = 10000;
    const auto *px = static_cast<const std::uint8_t *>(rgba->pixels);
    for (int ly = 520; ly < 720; ++ly) {
      const int y = std::min(rgba->h - 1, static_cast<int>(ly * sy));
      const auto *row = px + static_cast<std::size_t>(y) * rgba->pitch;
      bool lit = false;
      for (int lx = 40; lx < 1240 && !lit; ++lx) {
        const int x = std::min(rgba->w - 1, static_cast<int>(lx * sx));
        const auto *p = row + x * 4;
        lit = (p[0] > 96u || p[1] > 96u || p[2] > 96u);
      }
      if (!lit)
        continue;
      if (ly < split)
        subMax = std::max(subMax, ly);
      else
        choiceMin = std::min(choiceMin, ly);
    }
    std::cout << "  [VISUAL " << tag << "] choiceTop=" << logical.y
              << " subtitleBottomLit=" << subMax
              << " choiceTopLit=" << choiceMin
              << " gap=" << (choiceMin - subMax) << "px -> " << bmp.string()
              << "\n";
    Require(subMax > 520, "ASS subtitle not rendered in lifted band at " + tag);
    Require(choiceMin < 720, "Choice text not rendered at " + tag);
    Require(choiceMin - subMax >= 8,
            "ASS subtitle collided with SetSELECT choice at " + tag);

    Require(rt.TriggerCommand("opt.res_cycle", &err), err);
  }
  Require(rt.ActiveResolution() == ResolutionGrid::Res1280x720,
          "Resolution cycle must return to 1280x720");

  // Lift remains during fade-out, then reverts to styles.ass MarginV.
  Require(rt.TriggerCommand("choice.0", &err), err);
  rt.StepSimulation(0.10);
  rt.render(engine.GetRenderer(), 1.0f);
  Require(rt.ScenePlayer().Subtitles().ActiveChoiceAvoidanceMarginV() == 108,
          "Lift must persist during the 2s choice fade-out");
  rt.StepSimulation(1.2);
  rt.StepSimulation(1.0);
  rt.render(engine.GetRenderer(), 1.0f);
  Require(!rt.IsChoiceOverlayVisible(), "Choice fade-out should be complete");
  Require(rt.ScenePlayer().Subtitles().ActiveChoiceAvoidanceMarginV() == 0,
          "Lift must revert after choice fade (styles.ass untouched)");

  std::cout << "[PASS] Test 4: Real rendered ASS + SetSELECT coexistence across"
               " 4 grids\n";
}

} // namespace

int main() {
  try {
    struct DummyRuntime final : public Kotonoha::Runtime {
      DummyRuntime()
          : Kotonoha::Runtime("CrossDaysA6R4Test", "0.1", "cross-days-a6r4-test") {}
      void init(Kotonoha::Engine &) override {}
      void render(Kotonoha::RendererRef, float) override {}
      void update() override {}
      bool onEvent(Kotonoha::EventRef) override { return false; }
    };
    {
      Kotonoha::EngineOptions eo;
      eo.rendererOverride = "software";
      eo.persistSettings = false;
      eo.subtitleStylePath =
          (fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass").string();
      DummyRuntime dummy;
      Kotonoha::Engine engine(dummy, eo);
      TestOrsVmIndependentContract(engine);
      TestPairedNarrativeFadeLifetime(engine);
      TestSyntheticVisualLifetime(engine);
      TestLexicalVisualPriority(engine);
      TestRetailNode80Fade(engine);
      TestRetailFadeCensusDifferential(engine);
      TestRefcountedPauseConcurrency(engine);
      TestSyntheticPcmAndSpeedAudioMatrix(engine);
    }
    TestRuntimePauseIntegration();
    TestAssChoiceVisualCoexistence();
    std::cout << "[ALL PASS] CrossDaysA6R4FilmEngineParityTests\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDaysA6R4FilmEngineParityTests: " << ex.what()
              << "\n";
    return 1;
  }
}
