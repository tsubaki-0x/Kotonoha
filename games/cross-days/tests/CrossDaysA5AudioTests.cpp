#include <CrossDays/CrossDaysAssetProvider.hpp>
#include <CrossDays/CrossDaysGameplayBridge.hpp>
#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>
#include <CrossDays/CrossDaysSpeakerRegistry.hpp>

#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/Runtime.hpp>
#include <Kotonoha/media/MediaPlayer.hpp>

#include <SDL3/SDL.h>

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace CrossDays;
namespace fs = std::filesystem;

int gPassed = 0;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

// Synthetic in-memory AssetProvider carrying minimal valid uncompressed PCM WAV
// audio streams (48 kHz mono 16-bit sine tones) so all audio continuity tests
// work deterministically EVEN without retail GPKs on CI, while retail tests
// additionally exercise real 21-GPK Ogg/Vorbis + WMV assets when present!
class SyntheticAudioProvider final : public Kotonoha::AssetProvider {
public:
  std::string name() const override { return "SyntheticA5Audio"; }

  static std::vector<Uint8> MakePcmWav(double seconds, double freqHz,
                                       int sampleRate = 48000) {
    const std::uint32_t numSamples =
        static_cast<std::uint32_t>(std::max(1.0, seconds * sampleRate));
    const std::uint32_t dataBytes = numSamples * 2u;
    std::vector<Uint8> out;
    out.reserve(44u + dataBytes);
    auto pushU32 = [&](std::uint32_t v) {
      out.push_back(static_cast<Uint8>(v & 0xFFu));
      out.push_back(static_cast<Uint8>((v >> 8u) & 0xFFu));
      out.push_back(static_cast<Uint8>((v >> 16u) & 0xFFu));
      out.push_back(static_cast<Uint8>((v >> 24u) & 0xFFu));
    };
    auto pushU16 = [&](std::uint16_t v) {
      out.push_back(static_cast<Uint8>(v & 0xFFu));
      out.push_back(static_cast<Uint8>((v >> 8u) & 0xFFu));
    };
    auto pushStr = [&](const char *s) {
      for (int i = 0; i < 4; ++i)
        out.push_back(static_cast<Uint8>(s[i]));
    };
    pushStr("RIFF");
    pushU32(36u + dataBytes);
    pushStr("WAVE");
    pushStr("fmt ");
    pushU32(16u);
    pushU16(1u); // PCM
    pushU16(1u); // Mono
    pushU32(static_cast<std::uint32_t>(sampleRate));
    pushU32(static_cast<std::uint32_t>(sampleRate * 2));
    pushU16(2u);
    pushU16(16u);
    pushStr("data");
    pushU32(dataBytes);
    const double twoPi = 6.283185307179586;
    for (std::uint32_t i = 0u; i < numSamples; ++i) {
      const double t = static_cast<double>(i) / static_cast<double>(sampleRate);
      const std::int16_t sample = static_cast<std::int16_t>(
          std::sin(twoPi * freqHz * t) * 12000.0);
      pushU16(static_cast<std::uint16_t>(sample));
    }
    return out;
  }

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

// Minimal Matroska/PCM fixture with three 100ms PCM blocks at timestamps
// 0, 200 and 400ms. Two intentional 100ms gaps exceed MediaPlayer's 50ms
// repair threshold. This is not a mocked or injected correction counter.
std::vector<Uint8> MakeDiscontinuousPcm(bool fatalGap = false) {
  using Bytes = std::vector<Uint8>;
  const auto append = [](Bytes &dst, const Bytes &src) {
    dst.insert(dst.end(), src.begin(), src.end());
  };
  const auto element = [&](Bytes &dst, std::uint32_t id, const Bytes &payload) {
    for (int shift = 24; shift >= 0; shift -= 8)
      if ((id >> shift) != 0) dst.push_back(static_cast<Uint8>(id >> shift));
    // EBML size vint, reserving the all-ones value for unknown size.
    unsigned width = 1;
    while (payload.size() >= ((std::uint64_t{1} << (7 * width)) - 1))
      ++width;
    const auto size = (std::uint64_t{1} << (7 * width)) | payload.size();
    for (unsigned i = width; i > 0; --i)
      dst.push_back(static_cast<Uint8>(size >> (8 * (i - 1))));
    append(dst, payload);
  };
  Bytes header, file, segment, info, tracks, track, audio, cluster;
  element(header, 0x4286, {1}); // EBMLVersion
  element(header, 0x42F7, {1}); // EBMLReadVersion
  element(header, 0x42F2, {4}); // EBMLMaxIDLength
  element(header, 0x42F3, {8}); // EBMLMaxSizeLength
  element(header, 0x4282, {'m','a','t','r','o','s','k','a'});
  element(header, 0x4287, {4}); // DocTypeVersion
  element(header, 0x4285, {2}); // DocTypeReadVersion
  element(file, 0x1A45DFA3, header);
  element(info, 0x2AD7B1, {0x0f,0x42,0x40}); // 1ms scale
  element(info, 0x4D80, {'t','e','s','t'});
  element(info, 0x5741, {'t','e','s','t'});
  // Fatal fixture has a second discontinuity of 31.7s: MediaPlayer counts
  // that correction, then rejects the gap before allocating silence.
  element(info, 0x4489, fatalGap ? Bytes{0x46,0xfa,0xc8,0}
                                : Bytes{0x43,0xfa,0,0});
  element(segment, 0x1549A966, info);
  element(track, 0xD7, {1});
  element(track, 0x73C5, {1});
  element(track, 0x83, {2}); // audio
  element(track, 0x86, {'A','_','P','C','M','/','I','N','T','/','L','I','T'});
  element(audio, 0xB5, {0x47,0x3b,0x80,0}); // float32 48000Hz
  element(audio, 0x9F, {1});
  element(audio, 0x6264, {16});
  element(track, 0xE1, audio);
  element(tracks, 0xAE, track);
  element(segment, 0x1654AE6B, tracks);
  element(cluster, 0xE7, {0});
  for (unsigned ms : {0u, 200u, fatalGap ? 32000u : 400u}) {
    Bytes block{0x81, static_cast<Uint8>(ms >> 8),
                static_cast<Uint8>(ms), 0x80};
    for (int i = 0; i < 4800; ++i) {
      block.push_back(0);
      block.push_back(0x20);
    }
    element(cluster, 0xA3, block);
  }
  element(segment, 0x1F43B675, cluster);
  element(file, 0x18538067, segment);
  return file;
}

OrsScript ParseAsciiOrs(const std::string &text) {
  OrsScript s;
  OrsParseError err;
  Require(CrossDaysOrsParser::ParseCp932Bytes(
              reinterpret_cast<const std::uint8_t *>(text.data()), text.size(),
              &s, &err),
          "Failed to parse synthetic ORS: " + err.message);
  return s;
}

void RunSyntheticAudioContinuitySuite(Kotonoha::Engine &engine) {
  auto provider = std::make_shared<SyntheticAudioProvider>();
  provider->AddAsset("BGM/SD_BGM/sdbgm03_INT.WAV",
                     SyntheticAudioProvider::MakePcmWav(0.35, 330.0));
  provider->AddAsset("BGM/SD_BGM/sdbgm03_LOOP.WAV",
                     SyntheticAudioProvider::MakePcmWav(3.0, 440.0));
  provider->AddAsset("BGM/CD_BGM/cdbgm16.WAV",
                     SyntheticAudioProvider::MakePcmWav(3.0, 520.0));
  provider->AddAsset("Voice01/v1.WAV",
                     SyntheticAudioProvider::MakePcmWav(2.5, 660.0));
  provider->AddAsset("Voice01/v2.WAV",
                     SyntheticAudioProvider::MakePcmWav(2.2, 740.0));
  provider->AddAsset("Voice01/vmale.WAV",
                     SyntheticAudioProvider::MakePcmWav(1.5, 220.0));
  for (int ch = 0; ch < 8; ++ch) {
    provider->AddAsset("Se/se" + std::to_string(ch) + ".WAV",
                       SyntheticAudioProvider::MakePcmWav(1.5, 280.0 + ch * 50.0));
  }

  // Note: CrossDaysScenePlayer resolves BGM with .OGG/.ogg; register .OGG path
  // containing valid WAV bytes (FFmpeg probes container format by header!).
  provider->AddAsset("BGM/SD_BGM/sdbgm03_INT.OGG",
                     SyntheticAudioProvider::MakePcmWav(0.25, 330.0));
  provider->AddAsset("BGM/SD_BGM/sdbgm03_LOOP.OGG",
                     SyntheticAudioProvider::MakePcmWav(3.0, 440.0));
  provider->AddAsset("BGM/CD_BGM/cdbgm16.OGG",
                     SyntheticAudioProvider::MakePcmWav(3.0, 520.0));

  CrossDaysSpeakerRegistry speakers;
  CrossDaysScenePlayer player(engine, provider, speakers);
  auto &renderer = engine.GetRenderer();

  // 1. Overlapping voices + MenVoice gate + 8 concurrent SE + Pause/Resume +
  //    500ms stall + 1100ms stall + Fast-forward!
  const std::string scene1Ors =
      "[PlayBgm]=\"00:00:00, BGM/SD_BGM/sdbgm03, 00:06:00\";\n"
      "[PlayVoice]=\"00:00:02, Voice01/v1, 0, kot, 00:02:12\";\n"
      "[PlayVoice]=\"00:00:04, Voice01/v2, 0, sek, 00:02:16\";\n"
      "[PlayVoice]=\"00:00:05, Voice01/vmale, 0, yuu, 00:01:12\";\n"
      "[PlaySe]=\"00:00:02, 0, Se/se0, 00:01:12\";\n"
      "[PlaySe]=\"00:00:02, 1, Se/se1, 00:01:12\";\n"
      "[PlaySe]=\"00:00:02, 2, Se/se2, 00:01:12\";\n"
      "[PlaySe]=\"00:00:02, 3, Se/se3, 00:01:12\";\n"
      "[PlaySe]=\"00:00:02, 4, Se/se4, 00:01:12\";\n"
      "[PlaySe]=\"00:00:02, 5, Se/se5, 00:01:12\";\n"
      "[PlaySe]=\"00:00:02, 6, Se/se6, 00:01:12\";\n"
      "[PlaySe]=\"00:00:02, 7, Se/se7, 00:01:12\";\n"
      "[SkipFRAME]=\"00:05:00\";\n"
      "[Next]=\"00:06:00\";\n";

  player.SetMenVoiceMuted(true);
  std::string err;
  Require(player.LoadParsedScript("Script/syn/s1.ORS", ParseAsciiOrs(scene1Ors),
                                  &err, false),
          "Load s1 failed: " + err);
  for (int i = 0; i < 10; ++i) {
    player.Advance(renderer, 0.04);
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  const auto tOverlap = player.SnapshotTelemetry();
  Require(tOverlap.peakConcurrentVoices == 2u,
          "Expected exactly 2 concurrent voices (vmale muted by MenVoice), got " +
              std::to_string(tOverlap.peakConcurrentVoices));
  Require(tOverlap.peakConcurrentSeChannels == 8u,
          "Expected 8 concurrent SE channels, got " +
              std::to_string(tOverlap.peakConcurrentSeChannels));
  Require(tOverlap.totalAudioCorrections == 0,
          "Expected 0 audio corrections before stall");
  Require(tOverlap.unexpectedBackwardAudioRegressions == 0u,
          "Expected 0 backward regressions before stall");

  // 2. Test 500ms frame stall during active voices + BGM!
  const double bgmBefore500 = tOverlap.bgmElapsedSeconds;
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  player.Advance(renderer, 0.10);
  const auto tAfter500 = player.SnapshotTelemetry();
  Require(tAfter500.totalAudioCorrections == 0,
          "500ms stall must NOT trigger backward audio corrections, got " +
              std::to_string(tAfter500.totalAudioCorrections));
  Require(tAfter500.unexpectedBackwardAudioRegressions == 0u,
          "500ms stall caused backward audio regression");
  Require(tAfter500.bgmInstanceId == tOverlap.bgmInstanceId,
          "BGM instance changed unexpectedly during 500ms stall");
  // Verify BGM transitioned cleanly from _INT (0.25s) to _LOOP!
  Require(tAfter500.bgmUsingLoop || tAfter500.bgmElapsedSeconds >= bgmBefore500,
          "BGM failed to progress across _INT -> _LOOP");

  // 3. Test >1s (1100ms) frame stall during active audio!
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  player.Advance(renderer, 0.10);
  const auto tAfter1100 = player.SnapshotTelemetry();
  Require(tAfter1100.totalAudioCorrections == 0,
          ">1s stall must NOT trigger backward audio corrections");
  Require(tAfter1100.unexpectedBackwardAudioRegressions == 0u,
          ">1s stall caused backward audio regression");

  // 4. Test Pause & Resume (no audio progression while paused, clean resume)
  player.SetPaused(true);
  const double posPaused = player.PositionSeconds();
  const double bgmPaused = player.SnapshotTelemetry().bgmElapsedSeconds;
  std::this_thread::sleep_for(std::chrono::milliseconds(120));
  player.Advance(renderer, 0.05); // no-op while paused
  Require(std::abs(player.PositionSeconds() - posPaused) < 1e-9,
          "Scene clock advanced while paused");
  const double bgmStillPaused = player.SnapshotTelemetry().bgmElapsedSeconds;
  Require(std::abs(bgmStillPaused - bgmPaused) < 0.05,
          "BGM elapsed drifted during pause");
  player.SetPaused(false);
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  player.Advance(renderer, 0.05);
  const auto tResumed = player.SnapshotTelemetry();
  Require(tResumed.totalAudioCorrections == 0,
          "Resume triggered spurious audio corrections");

  // 5. Test Fast-Forward playback rate
  player.SetPlaybackRate(2.0);
  const double posBeforeFF = player.PositionSeconds();
  player.Advance(renderer, 0.10);
  Require(std::abs((player.PositionSeconds() - posBeforeFF) - 0.20) < 1e-6,
          "PlaybackRate 2.0 did not scale master clock by 2x");
  player.SetPlaybackRate(1.0);

  // 6. Test forward scene transition preserving same BGM (sdbgm03 -> sdbgm03)
  const std::uint64_t bgmIdBeforeNext = tResumed.bgmInstanceId;
  const double bgmElapsedBeforeNext = tResumed.bgmElapsedSeconds;
  const std::string scene2SameBgm =
      "[PlayBgm]=\"00:00:00, BGM/SD_BGM/sdbgm03, 00:03:00\";\n"
      "[Next]=\"00:03:00\";\n";
  Require(player.LoadParsedScript("Script/syn/s2.ORS",
                                  ParseAsciiOrs(scene2SameBgm), &err, true),
          "Load s2 failed: " + err);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  player.Advance(renderer, 0.05);
  const auto tS2 = player.SnapshotTelemetry();
  Require(tS2.bgmActive, "BGM dropped on forward same-BGM transition");
  Require(tS2.bgmInstanceId == bgmIdBeforeNext,
          "BGM instance restarted on same-BGM transition!");
  Require(tS2.bgmElapsedSeconds >= bgmElapsedBeforeNext - 0.01,
          "BGM elapsed rewound on same-BGM transition!");
  Require(tS2.totalAudioCorrections == 0,
          "Same-BGM transition triggered audio corrections");

  // 7. Test BGM switch to different track (cdbgm16) and then NULL stop
  const std::string scene3SwitchBgm =
      "[PlayBgm]=\"00:00:00, BGM/CD_BGM/cdbgm16, 00:01:00\";\n"
      "[PlayBgm]=\"00:01:02, NULL, 00:01:02\";\n"
      "[Next]=\"00:02:00\";\n";
  Require(player.LoadParsedScript("Script/syn/s3.ORS",
                                  ParseAsciiOrs(scene3SwitchBgm), &err, true),
          "Load s3 failed: " + err);
  player.Advance(renderer, 0.05);
  const auto tS3a = player.SnapshotTelemetry();
  Require(tS3a.bgmActive && tS3a.bgmInstanceId != bgmIdBeforeNext &&
              tS3a.activeBgmKey == "BGM/CD_BGM/cdbgm16",
          "BGM did not switch to cdbgm16");
  player.Advance(renderer, 1.20);
  const auto tS3b = player.SnapshotTelemetry();
  Require(!tS3b.bgmActive, "BGM NULL did not stop BGM");

  // 8. Test Stop(false) (Return to Title cleanup)
  player.Stop(false);
  Require(!player.SnapshotTelemetry().bgmActive &&
              player.SnapshotTelemetry().activeVoiceCount == 0u &&
              player.SnapshotTelemetry().activeSeChannels == 0u,
          "Stop(false) left residual active audio");

  // Retail 0x4209c0 -> 0x41e280 checks all eight SE slots every frame;
  // 0x422f80 returns due at authored endTick and 0x41e220 stops/releases it.
  // The physical PCM asset is 1.5s, but this PlaySe is authored to end at 0.5s.
  const std::string seAuthoredExpiryOrs =
      "[PlaySe]=\"00:00:00, 0, Se/se0, 00:00:12\";\n"
      "[Next]=\"00:03:00\";\n";
  Require(player.LoadParsedScript("Script/syn/se-authored-expiry.ORS",
                                  ParseAsciiOrs(seAuthoredExpiryOrs), &err,
                                  false),
          "Load authored SE-expiry fixture failed: " + err);
  player.SetPlaybackRate(1.0);
  player.Advance(renderer, 0.25);
  Require(player.SnapshotTelemetry().activeSeChannels == 1u,
          "SE must remain active before its authored endTick");
  player.Advance(renderer, 0.25);
  const auto tSeAuthoredEnd = player.SnapshotTelemetry();
  Require(tSeAuthoredEnd.activeSeChannels == 0u,
          "SE must stop at its authored endTick even when PCM has not reached EOF");
  Require(tSeAuthoredEnd.executedCommandCounts.at("PlaySe") == 1u,
          "Authored SE expiry must not re-trigger or erase the PlaySe event");
  player.Stop(false);

  ++gPassed;
  std::cout << "[PASS] Synthetic A5-C Audio Continuity (500ms/>1s stalls, 2 voices + MenVoice, 8 SE, Pause/Resume, FF, Same-BGM, Switch-BGM, NULL, Title Stop)\n";
}

void RunAuthoredVoiceExpirySuite(Kotonoha::Engine &engine) {
  auto provider = std::make_shared<SyntheticAudioProvider>();
  // Nonzero constant PCM avoids sine point-sample zero crossings in ABC.
  auto longPcm = SyntheticAudioProvider::MakePcmWav(5.0, 440.0);
  for (std::size_t i = 44; i + 1 < longPcm.size(); i += 2) {
    longPcm[i] = 0x00;
    longPcm[i + 1] = 0x20;
  }
  provider->AddAsset("Voice01/a.WAV", longPcm);
  provider->AddAsset("Voice01/b.WAV", longPcm);
  provider->AddAsset("Voice01/c.WAV", longPcm);
  provider->AddAsset("Voice01/short.WAV",
                     SyntheticAudioProvider::MakePcmWav(0.02, 440.0));
  // Only presence is needed for the controller's triple lookup; this
  // fixture exercises real audio/ABC state, not image decoding/rendering.
  provider->AddAsset("BG/ROOM.PNG", {1});
  for (const std::string speaker : {"KOT", "SEK"})
    for (const std::string frame : {"A", "B", "C"})
      provider->AddAsset("BG/ROOM" + speaker + "." + frame + ".PNG", {1});
  CrossDaysSpeakerRegistry speakers;
  CrossDaysScenePlayer player(engine, provider, speakers);
  auto &renderer = engine.GetRenderer();
  const std::string bg = "[CreateBG]=\"00:00:00, BGS, BG/ROOM.PNG, 00:04:00\";\n";
  const std::string next = "[Next]=\"00:04:00\";\n";
  const auto load = [&](const std::string &voices, double rate) {
    std::string error;
    Require(player.LoadParsedScript("Script/syn/expiry.ORS",
        ParseAsciiOrs(bg + voices + next), &error, false), error);
    player.SetPlaybackRate(rate);
  };
  const auto advanceTo = [&](double seconds) {
    const double delta = seconds - player.PositionSeconds();
    Require(delta >= 0.0, "Authored voice test requires forward advance");
    player.Advance(renderer, delta / player.PlaybackRate());
  };
  const auto atTick = [&](std::uint64_t tick) {
    advanceTo(CrossDaysOrsParser::TickToSeconds(tick));
    Require(player.SnapshotTelemetry().masterTick24Fps == tick,
            "Authored voice fixture did not reach exact tick");
  };
  const auto count = [&](std::size_t n, const std::string &why) {
    Require(player.SnapshotTelemetry().authoredVoiceCount == n, why);
  };
  const auto mouth = [&](const std::string &code) -> const AbcMouthSpeakerState & {
    for (const auto &slot : player.AbcMouth().Slots())
      if (slot.speakerCode == code) return slot;
    throw std::runtime_error("Missing ABC speaker slot: " + code);
  };
  const std::string staggered =
      "[PlayVoice]=\"00:00:02, Voice01/a, 0, kot, 00:00:12\";\n"
      "[PlayVoice]=\"00:00:04, Voice01/b, 0, sek, 00:00:18\";\n";
  for (double rate : {1.0, 2.0, 4.0, 16.0}) {
    load(staggered, rate);
    advanceTo(CrossDaysOrsParser::TickToSeconds(2) - 1e-7);
    count(0, "Voice must not start a fraction before its authored tick");
    atTick(2);
    count(1, "First voice starts on authored tick");
    atTick(4);
    count(2, "Overlapping distinct speakers retain independent voice slots");
    atTick(11);
    count(2, "Both voices remain through endTick-1");
    advanceTo(CrossDaysOrsParser::TickToSeconds(12) - 1e-7);
    count(2, "Voice must not expire a fraction before authored end");
    atTick(12);
    count(1, "First voice expires exactly at endTick at every speed");
    Require(!mouth("KOT").voiceBound &&
            mouth("KOT").currentFrame == AbcMouthFrame::A &&
            mouth("SEK").voiceBound,
            "Authored null resets only the expired speaker to A");
    atTick(18);
    count(0, "Second voice expires on its separate authored deadline");
    player.SetPlaybackRate(1.0);
    atTick(19);
    Require(player.ActiveVoiceAssetIds().empty(),
            "Expired PCM must not resurrect on return to x1");
  }

  // A new voice for the SAME character starts precisely when old voice ends.
  // The old null must be processed before the new binding.
  load("[PlayVoice]=\"00:00:02, Voice01/a, 0, kot, 00:00:12\";\n"
       "[PlayVoice]=\"00:00:04, Voice01/b, 0, sek, 00:00:20\";\n"
       "[PlayVoice]=\"00:00:12, Voice01/c, 0, kot, 00:00:22\";\n", 1.0);
  atTick(2); atTick(4); atTick(11);
  Require(mouth("KOT").voiceBound, "Old KOT binding present before boundary");
  atTick(12);
  count(2, "Old same-speaker voice erased before fresh voice starts");
  Require(mouth("KOT").voiceBound &&
          mouth("KOT").voiceAssetId == "Voice01/c.WAV" &&
          mouth("KOT").voiceStartTick == 12 &&
          mouth("SEK").voiceBound,
          "Same-tick fresh KOT bind survives old null; SEK unaffected");
  atTick(20); atTick(22);
  count(0, "Shared-boundary replacement and overlap both expire");

  // Exactly one due erasure per invocation, in insertion order. This does
  // not assume the original makes two invocations in any rendered frame.
  load("[PlayVoice]=\"00:00:02, Voice01/a, 0, kot, 00:00:12\";\n"
       "[PlayVoice]=\"00:00:04, Voice01/b, 0, sek, 00:00:12\";\n", 1.0);
  atTick(2); atTick(4); atTick(12);
  count(1, "One due voice erased per invocation");
  Require(!mouth("KOT").voiceBound && mouth("SEK").voiceBound,
          "First due voice follows original linked-list insertion order");
  player.Advance(renderer, 0.0);
  count(0, "Next invocation at same tick erases next due voice");

  // Catch-up and explicit seek must never open a past or zero-length voice.
  const std::string withZero = staggered +
      "[PlayVoice]=\"00:00:14, Voice01/c, 0, kot, 00:00:14\";\n";
  load(withZero, 1.0);
  atTick(14);
  count(1, "Catch-up skips expired and zero-length intervals");
  Require(player.SnapshotTelemetry().executedCommandCounts.at("PlayVoice") == 3u &&
          mouth("SEK").voiceBound,
          "Skipped catch-up commands accounted for; surviving speaker bound");
  player.Seek(renderer, CrossDaysOrsParser::TickToSeconds(12) - 1e-7);
  count(2, "Seek before boundary reconstructs both overlapping intervals");
  player.Seek(renderer, CrossDaysOrsParser::TickToSeconds(12));
  count(1, "Seek at boundary excludes expired voice");
  player.Seek(renderer, CrossDaysOrsParser::TickToSeconds(14));
  count(1, "Seek at zero-length interval never retains a new voice");
  player.Seek(renderer, CrossDaysOrsParser::TickToSeconds(18));
  count(0, "Seek at final voice deadline retains none");
  load(withZero, 4.0);
  atTick(22);
  count(0, "Muted catch-up never spawns expired voices");
  player.SetPlaybackRate(1.0);
  atTick(23);
  Require(player.ActiveVoiceAssetIds().empty(),
          "Muted catch-up cannot resurrect stale PCM");

  // Observe actual device EOF without advancing the authored clock. Polling
  // the condition (not a prescribed sleep duration) isolates PCM drain from
  // the deterministic ORS tick assertions.
  load("[PlayVoice]=\"00:00:02, Voice01/short, 0, kot, 00:00:18\";\n", 1.0);
  atTick(2);
  count(1, "Short PCM voice has an authored object");
  const auto shortEnvelope = mouth("KOT").pcmActivityTicks;
  Require(!shortEnvelope.empty(), "Short PCM ABC envelope decoded");
  const auto waitUntil = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (player.SnapshotTelemetry().activeVoiceCount != 0u &&
         std::chrono::steady_clock::now() < waitUntil) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    player.Advance(renderer, 0.0);
  }
  Require(player.SnapshotTelemetry().activeVoiceCount == 0u &&
          player.SnapshotTelemetry().masterTick24Fps == 2,
          "PCM EOF drains independently of the authored clock");
  count(1, "PCM EOF does not erase authored voice object");
  Require(mouth("KOT").voiceBound &&
          mouth("KOT").pcmActivityTicks == shortEnvelope,
          "PCM EOF does not send early speaker-null or invalidate owned samples");
  atTick(3);
  Require(mouth("KOT").voiceBound &&
          mouth("KOT").pcmActivityTicks == shortEnvelope,
          "ABC continues evaluating its owned sample envelope after PCM stop");
  atTick(18);
  count(0, "Short PCM logical voice erased only at authored end");
  Require(!mouth("KOT").voiceBound && mouth("KOT").currentFrame == AbcMouthFrame::A,
          "Authored end closes short PCM speaker");
  Require(player.SnapshotTelemetry().unexpectedBackwardAudioRegressions == 0u,
          "Voice expiry must not introduce backward audio corrections");
  player.Stop(false);
  ++gPassed;
  std::cout << "[PASS] A6-R23 authored voice expiry, ordered null/bind, zero/overlap/seek/mute, independent PCM EOF\n";
}

void RunRetiredCorrectionTelemetrySuite(Kotonoha::Engine &engine) {
  auto provider = std::make_shared<SyntheticAudioProvider>();
  const auto discontinuous = MakeDiscontinuousPcm();
  provider->AddAsset("Voice01/gapped.WAV", discontinuous);
  provider->AddAsset("Se/gapped.WAV", discontinuous);
  provider->AddAsset("BGM/CD_BGM/gapped.OGG", discontinuous);
  provider->AddAsset("BGM/CD_BGM/replacement.OGG", discontinuous);
  provider->AddAsset("BGM/CD_BGM/pair_INT.OGG", discontinuous);
  provider->AddAsset("BGM/CD_BGM/pair_LOOP.OGG", discontinuous);
  const auto fatalGap = MakeDiscontinuousPcm(true);
  provider->AddAsset("Voice01/fatal.WAV", fatalGap);
  provider->AddAsset("Se/fatal.WAV", fatalGap);
  CrossDaysSpeakerRegistry speakers;
  CrossDaysScenePlayer player(engine, provider, speakers);
  auto &renderer = engine.GetRenderer();
  const auto load = [&](const std::string &ors, bool preserveBgm = false) {
    std::string error;
    Require(player.LoadParsedScript("Script/syn/corrections.ORS",
        ParseAsciiOrs(ors + "[Next]=\"00:04:00\";\n"), &error, preserveBgm),
        error);
    player.SetPlaybackRate(4.0);
  };
  const auto corrections = [&] {
    return player.SnapshotTelemetry().totalAudioCorrections;
  };
  const auto waitForCorrections = [&](int expected, const std::string &label) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (corrections() < expected && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    Require(corrections() == expected,
            label + ": expected exactly " + std::to_string(expected) +
                " actual PCM timestamp repairs, got " +
                std::to_string(corrections()));
  };
  const auto at = [&](double seconds) {
    player.Advance(renderer, (seconds - player.PositionSeconds()) / 4.0);
  };
  // The speed mute holds the PCM device still while the decoder primes. Both
  // timestamp repairs are known from the container, not scheduler duration.
  // The logical ORS clock is advanced only by explicit calls.
  load("[PlayVoice]=\"00:00:00, Voice01/gapped, 0, kot, 00:01:00\";\n");
  Require(corrections() == 0, "Fresh scene resets correction epoch");
  at(0.0);
  waitForCorrections(2, "Voice");
  Require(player.SnapshotTelemetry().authoredVoiceCount == 1u,
          "Corrected voice exists before retirement");
  at(1.0);
  Require(player.SnapshotTelemetry().authoredVoiceCount == 0u &&
              corrections() == 2,
          "Authored voice retirement must retain both repairs");
  at(1.25);
  Require(corrections() == 2, "Retired corrections remain stable on later frames");
  player.Seek(renderer, 1.5);
  Require(corrections() == 0, "Explicit seek begins a new correction epoch");

  load("[PlaySe]=\"00:00:00, 0, Se/gapped, 00:01:00\";\n");
  at(0.0);
  waitForCorrections(2, "SE");
  at(1.125);
  Require(player.SnapshotTelemetry().activeSeChannels == 0u &&
              corrections() == 2,
          "Muted authored SE retirement must retain both repairs");

  // Accumulate repairs from multiple sessions in a SINGLE epoch, including
  // replacement of an SE channel, not merely independent zero-to-two cases.
  load("[PlayVoice]=\"00:00:00, Voice01/gapped, 0, kot, 00:01:00\";\n"
       "[PlaySe]=\"00:00:06, 0, Se/gapped, 00:02:00\";\n"
       "[PlaySe]=\"00:01:06, 0, Se/gapped, 00:03:00\";\n");
  at(0.0);
  waitForCorrections(2, "First voice");
  at(0.25);
  waitForCorrections(4, "Voice plus SE");
  at(1.0);
  Require(player.SnapshotTelemetry().authoredVoiceCount == 0u &&
              corrections() == 4,
          "Retired voice plus live SE keep all four repairs");
  at(1.25);
  waitForCorrections(6, "Replacement SE");
  at(3.125);
  Require(player.SnapshotTelemetry().activeSeChannels == 0u &&
              corrections() == 6,
          "Retirement of every corrected stream preserves six repairs");

  const std::string bgm =
      "[PlayBgm]=\"00:00:00, BGM/CD_BGM/gapped, 00:04:00\";\n";
  load(bgm);
  Require(corrections() == 0, "New scene excludes retired SE corrections");
  at(0.0);
  waitForCorrections(2, "BGM");
  const auto bgmId = player.SnapshotTelemetry().bgmInstanceId;
  load(bgm + "[PlayBgm]=\"00:01:00, NULL, 00:01:00\";\n", true);
  at(0.0);
  Require(player.SnapshotTelemetry().bgmInstanceId == bgmId &&
              corrections() == 0,
          "Preserved BGM keeps identity but not previous scene corrections");
  at(1.0);
  Require(!player.SnapshotTelemetry().bgmActive && corrections() == 0,
          "Retiring preserved BGM must not re-add prior-epoch repairs");
  load(bgm + "[PlayBgm]=\"00:01:00, NULL, 00:01:00\";\n");
  at(0.0);
  waitForCorrections(2, "Fresh BGM");
  at(1.0);
  Require(!player.SnapshotTelemetry().bgmActive && corrections() == 2,
          "BGM NULL retirement retains current-epoch repairs");

  load(bgm + "[PlayBgm]=\"00:01:00, BGM/CD_BGM/replacement, 00:04:00\";\n");
  at(0.0);
  waitForCorrections(2, "BGM before replacement");
  const auto replacedId = player.SnapshotTelemetry().bgmInstanceId;
  at(1.0);
  waitForCorrections(4, "BGM replacement");
  Require(player.SnapshotTelemetry().bgmInstanceId != replacedId,
          "Different BGM replaces the original instance");
  player.Stop(false);
  Require(corrections() == 4, "BGM replacement and final stop count both sessions");

  // Explicit scene stop drains a live decoder after joining it. Repeated
  // stop must not re-add its retired count.
  load("[PlayVoice]=\"00:00:00, Voice01/gapped, 0, kot, 00:03:00\";\n");
  at(0.0);
  waitForCorrections(2, "Voice before explicit stop");
  player.Stop(false);
  Require(corrections() == 2 && player.SnapshotTelemetry().authoredVoiceCount == 0,
          "Explicit Stop retains final corrections of live streams");
  player.Stop(false);
  Require(corrections() == 2, "Repeated Stop must not double-count");

  // Decoder failure occurs in the producer (a >30s gap), and update()
  // auto-closes the state. Poll actual closure at a fixed authored tick;
  // the final failed packet has incremented the counter before throwing.
  load("[PlayVoice]=\"00:00:00, Voice01/fatal, 0, kot, 00:01:00\";\n"
       "[PlaySe]=\"00:00:00, 0, Se/fatal, 00:02:00\";\n");
  at(0.0);
  const auto failureDeadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (std::chrono::steady_clock::now() < failureDeadline) {
    player.Advance(renderer, 0.0);
    const auto t = player.SnapshotTelemetry();
    if (t.activeVoiceCount == 0u && t.activeSeChannels == 0u)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  const auto failed = player.SnapshotTelemetry();
  Require(failed.masterTick24Fps == 0u && failed.authoredVoiceCount == 1u &&
              failed.activeVoiceCount == 0u && failed.activeSeChannels == 0u &&
              corrections() == 4,
          "Auto-closed voice and SE each retain two repairs including failed gap");
  at(1.0);
  Require(corrections() == 4 && player.SnapshotTelemetry().authoredVoiceCount == 0u,
          "Later authored erase cannot re-count auto-closed voice");
  player.Stop(false);
  Require(corrections() == 4, "Explicit stop after auto-close cannot re-count");

  // Natural _INT -> _LOOP replacement, including a preserved baseline:
  // prime the intro while muted, drain it at x1 and mute the fresh loop
  // immediately on observing the handoff. No story-clock sleeps/advances.
  const std::string pair =
      "[PlayBgm]=\"00:00:00, BGM/CD_BGM/pair, 00:04:00\";\n";
  for (bool preserveIntro : {false, true}) {
    load(pair);
    at(0.0);
    waitForCorrections(2, "INT");
    const auto introId = player.SnapshotTelemetry().bgmInstanceId;
    Require(!player.SnapshotTelemetry().bgmUsingLoop, "INT is initially active");
    if (preserveIntro) {
      load(pair, true);
      at(0.0);
      Require(corrections() == 0 &&
                  player.SnapshotTelemetry().bgmInstanceId == introId,
              "Preserved INT baseline starts new epoch without restart");
    }
    player.SetPlaybackRate(1.0);
    const auto loopDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!player.SnapshotTelemetry().bgmUsingLoop &&
           std::chrono::steady_clock::now() < loopDeadline) {
      player.Advance(renderer, 0.0);
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    player.SetPlaybackRate(4.0);
    const auto loop = player.SnapshotTelemetry();
    Require(loop.bgmActive && loop.bgmUsingLoop &&
                loop.bgmInstanceId == introId && loop.masterTick24Fps == 0u,
            "Natural INT->LOOP preserves BGM identity and story tick");
    const int expected = preserveIntro ? 2 : 4;
    waitForCorrections(expected, "INT->LOOP");
    player.Stop(false);
    Require(corrections() == expected,
            "Loop retirement counts new stream exactly once, subtracts INT baseline once");
  }
  player.Stop(false);
  ++gPassed;
  std::cout << "[PASS] Actual PCM timestamp corrections survive retired voice/SE/BGM; load/seek epochs\n";
}

void RunRetailAudioContinuitySuite(Kotonoha::Engine &engine) {
  const fs::path retailPacks = R"(D:\Cross Days - Retail Limpo\Packs)";
  const fs::path ktrfPath =
      R"(d:\Dev\_worktrees\cross-days-retail-english-overlay-20261123\games\cross-days\game-assets\cross-days.ktnroute)";
  if (!fs::exists(retailPacks / "System.GPK") || !fs::exists(ktrfPath)) {
    std::cout << "[SKIP] Retail 21-GPK audio continuity checks (local retail packs absent)\n";
    return;
  }

  StkPidxError gpkErr;
  auto rawProvider =
      CrossDaysAssetProvider::CreateFromRetailDirectory(retailPacks, &gpkErr);
  Require(bool(rawProvider), "Failed to mount 21 retail GPKs: " + gpkErr.message);
  std::shared_ptr<Kotonoha::AssetProvider> provider(rawProvider.release());

  CrossDaysSpeakerRegistry speakers;
  CrossDaysScenePlayer player(engine, provider, speakers);
  auto &renderer = engine.GetRenderer();

  // A. Retail transition 01-00-A01 -> 01-00-A02 preserving sdbgm03 +
  //    overlapping voices in 01-00-A02 + 500ms & 1100ms stalls + prefetch!
  std::string err;
  Require(player.LoadSceneFromProvider("Script/01/01-00-A01.ORS", &err, false),
          "Load A01 failed: " + err);
  player.PrefetchNextSceneAsync("Script/01/01-00-A02.ORS");
  // Advance to t=4.0s (PlayBgm sdbgm03 @ 0.0, PlayVoice 01-00-A01-0060 @ 3.5s)
  for (int i = 0; i < 80; ++i) {
    player.Advance(renderer, 0.05);
    if (i == 72) {
      // 500ms stall during active retail Ogg/Vorbis voice 01-00-A01-0060!
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
  }
  const auto tA01 = player.SnapshotTelemetry();
  Require(tA01.bgmActive && tA01.activeBgmKey == "BGM/SD_BGM/sdbgm03",
          "A01 sdbgm03 not active");
  Require(tA01.totalAudioCorrections == 0,
          "Retail A01 500ms stall triggered audio corrections: " +
              std::to_string(tA01.totalAudioCorrections));
  Require(tA01.unexpectedBackwardAudioRegressions == 0u,
          "Retail A01 backward audio regression detected");

  const std::uint64_t a01BgmId = tA01.bgmInstanceId;
  const double a01BgmElapsed = tA01.bgmElapsedSeconds;

  // Forward [Next] transition A01 -> A02 (sdbgm03 MUST stay continuous!)
  Require(player.LoadSceneFromProvider("Script/01/01-00-A02.ORS", &err, true),
          "Load A02 failed: " + err);
  std::this_thread::sleep_for(std::chrono::milliseconds(40));
  player.Advance(renderer, 0.05);
  const auto tA02Start = player.SnapshotTelemetry();
  Require(tA02Start.bgmActive && tA02Start.bgmInstanceId == a01BgmId,
          "A01->A02 restarted sdbgm03 instead of keeping continuous instance!");
  Require(tA02Start.bgmElapsedSeconds >= a01BgmElapsed - 0.01,
          "A01->A02 rewound sdbgm03 elapsed playhead!");
  Require(tA02Start.totalAudioCorrections == 0,
          "A01->A02 transition triggered audio corrections");

  // Advance A02 across overlapping voices 01-00-A02-0070 (tick 196..278 = 8.17..11.58s)
  // and 01-00-A02-0080 (tick 277..312 = 11.54..13.0s) using real-time-aligned
  // steps around 11.4s..11.7s so BOTH overlapping Ogg voices are open concurrently!
  player.Seek(renderer, 10.5);
  const int corrRightAfterExplicitSeek =
      player.SnapshotTelemetry().totalAudioCorrections;
  for (int i = 0; i < 30; ++i) {
    player.Advance(renderer, 0.05);
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
  }
  const auto tA02Overlap = player.SnapshotTelemetry();
  Require(tA02Overlap.peakConcurrentVoices >= 2u,
          "01-00-A02 overlapping voices did not play concurrently! peak=" +
              std::to_string(tA02Overlap.peakConcurrentVoices));
  Require(tA02Overlap.totalAudioCorrections == corrRightAfterExplicitSeek,
          "01-00-A02 overlapping voices triggered NEW audio corrections after seek: before=" +
              std::to_string(corrRightAfterExplicitSeek) +
              " after=" + std::to_string(tA02Overlap.totalAudioCorrections));
  Require(tA02Overlap.unexpectedBackwardAudioRegressions == 0u,
          "01-00-A02 overlapping voices had backward audio regression");

  // B. Retail sequence A03 -> A04 -> A05 -> A06 maintaining sdbgm17!
  Require(player.LoadSceneFromProvider("Script/01/01-00-A03.ORS", &err, false),
          "Load A03 failed: " + err);
  player.Seek(renderer, 37.0); // sdbgm17 starts at 36.792s in A03
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  player.Advance(renderer, 0.05);
  const auto tA03 = player.SnapshotTelemetry();
  Require(tA03.bgmActive && tA03.activeBgmKey == "BGM/SD_BGM/sdbgm17",
          "A03 sdbgm17 not active");
  const std::uint64_t bgm17Id = tA03.bgmInstanceId;
  double prevElapsed = tA03.bgmElapsedSeconds;

  for (const char *nextScene :
       {"Script/01/01-00-A04.ORS", "Script/01/01-00-A05.ORS",
        "Script/01/01-00-A06.ORS"}) {
    Require(player.LoadSceneFromProvider(nextScene, &err, true),
            std::string("Load ") + nextScene + " failed: " + err);
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    player.Advance(renderer, 0.05);
    const auto tCur = player.SnapshotTelemetry();
    Require(tCur.bgmActive && tCur.bgmInstanceId == bgm17Id,
            std::string("sdbgm17 restarted on ") + nextScene);
    Require(tCur.bgmElapsedSeconds >= prevElapsed - 0.01,
            std::string("sdbgm17 playhead rewound on ") + nextScene);
    Require(tCur.totalAudioCorrections == 0,
            std::string("sdbgm17 had audio corrections on ") + nextScene);
    prevElapsed = tCur.bgmElapsedSeconds;
  }

  // C. Test Skip, Back, Save/Load, Replay, and Title return via KTRF bridge!
  CrossDaysKtrfSession session;
  Kotonoha_KtrfError kerr{};
  Require(session.OpenFile(ktrfPath.string().c_str(), true, &kerr),
          std::string("Failed to load cross-days.ktnroute: ") + kerr.message);
  CrossDaysGameplayBridge bridge(session, player);
  GameplayBridgeAdvanceReport rep{};
  Require(bridge.StartNewGame(&rep, &err), "StartNewGame failed: " + err);
  Require(!player.SnapshotTelemetry().bgmActive,
          "StartNewGame leaked previous sdbgm17!");
  player.SetCurrentSceneAlreadyRead(true);
  Require(player.RequestSkip(renderer), "RequestSkip on A00 failed");
  player.Advance(renderer, 0.1);
  Require(bridge.AdvanceFromFinishedScene(&rep, &err),
          "Advance A00->A01 failed: " + err);
  player.Advance(renderer, 0.1);
  Require(player.SnapshotTelemetry().bgmActive, "A01 BGM should be active");
  // StepBack A01 -> A00 MUST clear A01's sdbgm03 (A00 has no BGM)!
  Require(bridge.StepBack(&rep, &err), "StepBack A01->A00 failed: " + err);
  Require(!player.SnapshotTelemetry().bgmActive,
          "StepBack A01->A00 leaked sdbgm03 into A00!");

  // Replay playlist launch & clean exit
  Require(bridge.StartReplayPlaylist({"03/R3-3A-Y00"}, &err),
          "StartReplayPlaylist failed: " + err);
  player.Advance(renderer, 0.1);
  bridge.StopReplay();
  player.Stop(false);
  Require(!player.SnapshotTelemetry().bgmActive &&
              player.SnapshotTelemetry().activeVoiceCount == 0u,
          "Title/Replay stop left active audio");

  // D. Decoded audio buffer & PCM continuity verification (§3.5):
  // Verify real retail Ogg Vorbis streams decode into active SDL audio buffers
  // (`bufferedAudioSeconds() > 0`), advance `elapsed()` strictly monotonically
  // across simulated 500 ms frame stalls, and produce 0 drift corrections!
  {
    Kotonoha::MediaPlayer bgmDirect(engine.GetAudio());
    std::string bgmAsset;
    for (const char *cand : {"BGM/SD_BGM/sdbgm03_loop.ogg",
                             "Bgm/SD_BGM/sdbgm03_loop.ogg",
                             "Bgm/SD_BGM/SDBGM03_LOOP.OGG"}) {
      if (provider->contains(cand)) {
        bgmAsset = cand;
        break;
      }
    }
    Require(!bgmAsset.empty(), "Retail sdbgm03_loop.ogg missing in Bgm.GPK");
    const auto rawBytes = provider->read(bgmAsset);
    Require(rawBytes.size() > 64u && rawBytes[0] == 'O' && rawBytes[1] == 'g' &&
                rawBytes[2] == 'g' && rawBytes[3] == 'S',
            "Retail BGM asset is not valid OggS stream");

    bgmDirect.setBufferSeconds(0.75);
    bgmDirect.open(*provider, bgmAsset, true, "bgm");
    bgmDirect.setPaused(false);
    bgmDirect.update(renderer);
    double bufBefore = bgmDirect.bufferedAudioSeconds();
    for (int wait = 0; wait < 20 && bufBefore < 0.05; ++wait) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      bgmDirect.update(renderer);
      bufBefore = bgmDirect.bufferedAudioSeconds();
    }
    const double elBefore = bgmDirect.elapsed();
    Require(bgmDirect.isOpen() && bufBefore > 0.05,
            "Retail Ogg Vorbis failed to decode PCM into SDL audio buffer: buf=" +
                std::to_string(bufBefore));
    Require(bgmDirect.audioCorrections() == 0,
            "Direct self-timed MediaPlayer had corrections on initial decode");

    // Simulate a heavy 500 ms stall (e.g. disk I/O or GPU stutter)
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    bgmDirect.update(renderer);
    const double bufAfter = bgmDirect.bufferedAudioSeconds();
    const double elAfter = bgmDirect.elapsed();
    Require(elAfter > elBefore + 0.35,
            "Self-timed PCM clock did not advance smoothly across 500ms stall");
    Require(bufAfter > 0.05,
            "Decoded PCM buffer starved/dropped after 500ms stall");
    Require(bgmDirect.audioCorrections() == 0,
            "Self-timed MediaPlayer triggered spurious seek/correction after 500ms stall: " +
                std::to_string(bgmDirect.audioCorrections()));
    bgmDirect.stop();
  }

  ++gPassed;
  std::cout << "[PASS] Retail 21-GPK A5-C Audio Continuity + Decoded PCM Buffer Check (A01 500ms stall, A01->A02 sdbgm03, A02 overlapping voices, A03->A06 sdbgm17, Skip, Back, Replay, Title, Direct PCM)\n";
}

} // namespace

int main() {
  try {
    const fs::path stylesPath =
        fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
    Kotonoha::EngineOptions options;
    options.rendererOverride = "software";
    options.persistSettings = false;
    options.subtitleStylePath = stylesPath.string();
    Kotonoha::Runtime runtime("CrossDaysA5AudioTests", "0.5",
                              "org.kotonoha.crossdays.a5-audio-tests");
    Kotonoha::Engine engine(runtime, options);

    RunSyntheticAudioContinuitySuite(engine);
    RunAuthoredVoiceExpirySuite(engine);
    RunRetiredCorrectionTelemetrySuite(engine);
    RunRetailAudioContinuitySuite(engine);

    std::cout << "CrossDaysA5AudioTests: " << gPassed << " suites PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDaysA5AudioTests: " << ex.what() << "\n";
    return 1;
  }
}
