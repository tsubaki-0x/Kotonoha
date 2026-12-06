#pragma once

#include <Kotonoha/core/AssetProvider.hpp>
#include <Kotonoha/core/SDL.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace CrossDays {

// Exact CrossDays.exe ImageChar ABC mouth overlay frame index
// (FUN_00424200: 0 -> ".A.png", 1 -> ".B.png", 2 -> ".C.png").
enum class AbcMouthFrame : std::uint8_t { A = 0, B = 1, C = 2 };

struct AbcMouthTriple {
  std::string speakerCode;
  std::array<std::string, 3> assetIds; // [0]=A, [1]=B, [2]=C
  bool valid = false;
};

struct AbcMouthSpeakerState {
  std::string speakerCode;
  std::string voiceAssetId;
  AbcMouthTriple triple;
  std::vector<std::uint8_t> pcmActivityTicks; // 1 byte/tick at 24 Hz (0 or 1)
  std::int64_t voiceStartTick = 0;
  bool voiceBound = false;
  std::uint32_t phaseCounter = 0u; // ImageChar slot +0x28
  AbcMouthFrame currentFrame = AbcMouthFrame::A; // ImageChar slot +0x2c
  std::uint64_t transitionCount = 0u;
};

struct AbcMouthTelemetry {
  std::string baseBgStem;
  std::size_t boundSpeakerCount = 0u;
  std::size_t activeSpeakingCount = 0u;
  std::size_t negativeCacheCount = 0u;
  bool frozenBySpeed = false;
  std::vector<std::pair<std::string, AbcMouthFrame>> speakerFrames;
  std::uint64_t totalFrameTransitions = 0u;
};

// Faithful implementation of CrossDays.exe's original ImageChar + Voice ABC
// mouth animation pipeline (Ghidra 12.2 verified on REF-EXE-JP-585K):
//  - FUN_004259d0 + FUN_00424200: discovers <baseStem><SPEAKER>.{A,B,C}.PNG
//    requiring ALL 3 assets and negative-caching missing speaker triples.
//  - FUN_00425590: manages up to 10 concurrent speaker slots per CreateBG.
//  - FUN_0040e7b0 + FUN_0040d4c0 + FUN_00429cf0: 16-bit PCM voice activity
//    at 24 Hz using exact signed threshold (sample >= 61 || sample <= -60).
//  - FUN_004247f0: updates only when !paused && playbackRate < 12.0.
//  - FUN_004240e0: steps phaseCounter on (tick % 3 == 0) -> frame = phase % 3;
//    on silence, finishes closing cycle back to A (0) and holds closed; on
//    voice unbind, resets immediately to A (0).
//  - FUN_00423fc0: composites active mouth PNG cleanly over base CreateBG.
class CrossDaysAbcMouthController final {
public:
  static constexpr std::size_t kMaxSpeakerSlots = 10u;
  static constexpr int kFilmTicksPerSecond = 24;
  static constexpr std::int16_t kPcmThresholdPositive = 61;
  static constexpr std::int16_t kPcmThresholdNegative = -60;
  static constexpr double kFreezePlaybackRate = 12.0;
  static constexpr int kTickDivisor = 3;

  // Pure static helpers for independent unit / differential testing.
  static std::string StripImageExtension(std::string_view assetId);
  static std::string NormalizeSpeakerCode(std::string_view speakerCode);
  static bool IsPcmSampleActive(std::int16_t sample) noexcept {
    return sample >= kPcmThresholdPositive || sample <= kPcmThresholdNegative;
  }
  static std::vector<std::uint8_t>
  BuildActivityEnvelopeFromPcm(const std::vector<std::int16_t> &monoPcm,
                               int sampleRateHz = 44100);
  static AbcMouthTriple DiscoverTriple(const Kotonoha::AssetProvider &assets,
                                       std::string_view baseBgStem,
                                       std::string_view speakerCode);

  void Reset();

  // Called on [CreateBG]: sets the active base BG stem and clears per-BG slots
  // and negative cache (matching ImageChar construction + Load).
  void SetActiveBackground(std::string_view bgAssetId);

  // Called on [PlayVoice] (and for already-active voices when CreateBG fires):
  // registers speaker triple if present, decodes/caches PCM envelope, and binds
  // voiceStartTick into one of the 10 speaker slots.
  bool BindVoice(const Kotonoha::AssetProvider &assets,
                 std::string_view speakerCode, std::string_view voiceAssetId,
                 std::int64_t voiceStartTick);

  // Variant accepting a precomputed activity envelope (ideal for deterministic
  // synthetic tests without OGG files).
  bool BindVoiceWithEnvelope(const Kotonoha::AssetProvider &assets,
                             std::string_view speakerCode,
                             std::string_view voiceAssetId,
                             std::int64_t voiceStartTick,
                             std::vector<std::uint8_t> activityTicks);

  // Called when a voice finishes or stops (FUN_00425590 with param_1 == 0).
  void UnbindVoice(std::string_view speakerCode);
  void UnbindAllVoices();

  // Advances exact FUN_004247f0 + FUN_004240e0 state machine up to masterTick.
  void Update(std::int64_t masterTick, bool paused, double playbackRate);

  // Re-anchors evaluation tick after an explicit Seek().
  void ResetEvaluationTick(std::int64_t masterTick) noexcept {
    lastEvaluatedTick_ = masterTick - 1;
  }

  // Renders all bound speaker mouth overlays over base CreateBG.
  void Render(Kotonoha::RendererRef renderer, Kotonoha::AssetProvider &assets,
              const SDL_FRect &dstRect) const;

  // Render base plus all active ABC frames at source resolution before upscale.
  void RenderBackground(Kotonoha::RendererRef renderer,
                        Kotonoha::AssetProvider &assets,
                        const std::string &baseId, const SDL_FRect &dstRect,
                        Kotonoha::Upscaling &upscaling);
  Uint64 CompositionSerial() const noexcept { return compositeSerial_; }

  const std::vector<AbcMouthSpeakerState> &Slots() const noexcept {
    return slots_;
  }
  AbcMouthTelemetry SnapshotTelemetry(double playbackRate) const;

private:
  const std::vector<std::uint8_t> *
  GetOrDecodeEnvelope(const Kotonoha::AssetProvider &assets,
                      std::string_view voiceAssetId);
  void StepSingleTick(std::int64_t tick);

  std::vector<SDL_Texture *> ResolveLayers(Kotonoha::RendererRef renderer,
                                        Kotonoha::AssetProvider &assets) const;
  void ResetComposition();
  Kotonoha::TexturePtr composite_;
  SDL_Renderer *compositeRenderer_ = nullptr;
  std::vector<SDL_PropertiesID> compositeKey_;
  Uint64 compositeSerial_ = 0;
  std::string baseBgStem_;
  std::vector<AbcMouthSpeakerState> slots_;
  std::set<std::string> negativeCache_;
  std::map<std::string, std::vector<std::uint8_t>> envelopeCache_;
  std::int64_t lastEvaluatedTick_ = -1;
};

} // namespace CrossDays
