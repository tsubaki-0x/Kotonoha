#include <CrossDays/CrossDaysAbcMouth.hpp>
#include <Kotonoha/media/upscaling/Upscaler.hpp>

#include <Kotonoha/media/MediaDecoder.hpp>

#include <algorithm>
#include <cctype>
#include <exception>
#include <stdexcept>
#include <Kotonoha/core/Log.hpp>

namespace CrossDays {
namespace {

std::string UpperAscii(std::string_view s) {
  std::string out(s);
  for (char &c : out) {
    if (c >= 'a' && c <= 'z')
      c = static_cast<char>(c - 'a' + 'A');
  }
  return out;
}

std::string ResolveCaseInsensitiveAsset(const Kotonoha::AssetProvider &assets,
                                        std::string_view stem,
                                        std::string_view suffix) {
  const std::string base(stem);
  const std::string suf(suffix);
  const std::string upSuf = UpperAscii(suf);
  std::string lowSuf = upSuf;
  for (char &c : lowSuf) {
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  }
  for (const std::string &cand :
       {base + upSuf, base + lowSuf, UpperAscii(base) + upSuf,
        UpperAscii(base) + lowSuf}) {
    if (assets.contains(cand))
      return cand;
  }
  return {};
}

} // namespace

std::string
CrossDaysAbcMouthController::StripImageExtension(std::string_view assetId) {
  std::string s(assetId);
  for (char &c : s) {
    if (c == '\\')
      c = '/';
  }
  const std::string up = UpperAscii(s);
  for (const char *ext : {".PNG", ".BMP", ".JPG", ".JPEG"}) {
    const std::string e(ext);
    if (up.size() > e.size() &&
        up.compare(up.size() - e.size(), e.size(), e) == 0) {
      return s.substr(0u, s.size() - e.size());
    }
  }
  return s;
}

std::string
CrossDaysAbcMouthController::NormalizeSpeakerCode(std::string_view speakerCode) {
  std::string out;
  out.reserve(speakerCode.size());
  for (unsigned char c : speakerCode) {
    if (std::isalnum(c) || c == '_') {
      out.push_back(static_cast<char>(std::toupper(c)));
    }
  }
  return out;
}

std::vector<std::uint8_t>
CrossDaysAbcMouthController::BuildActivityEnvelopeFromPcm(
    const std::vector<std::int16_t> &monoPcm, int sampleRateHz) {
  std::vector<std::uint8_t> ticks;
  if (monoPcm.empty() || sampleRateHz <= 0)
    return ticks;

  const std::uint64_t totalSamples = monoPcm.size();
  const std::uint64_t rate = static_cast<std::uint64_t>(sampleRateHz);
  const std::uint64_t totalTicks =
      (totalSamples * static_cast<std::uint64_t>(kFilmTicksPerSecond) + rate -
       1u) /
      rate;
  ticks.reserve(static_cast<std::size_t>(totalTicks));

  for (std::uint64_t k = 0u; k < totalTicks; ++k) {
    const std::uint64_t sampleIdx =
        (k * rate) / static_cast<std::uint64_t>(kFilmTicksPerSecond);
    if (sampleIdx >= totalSamples)
      break;
    const std::int16_t s = monoPcm[static_cast<std::size_t>(sampleIdx)];
    ticks.push_back(IsPcmSampleActive(s) ? 1u : 0u);
  }
  return ticks;
}

AbcMouthTriple CrossDaysAbcMouthController::DiscoverTriple(
    const Kotonoha::AssetProvider &assets, std::string_view baseBgStem,
    std::string_view speakerCode) {
  AbcMouthTriple result;
  const std::string code = NormalizeSpeakerCode(speakerCode);
  if (baseBgStem.empty() || code.empty())
    return result;

  result.speakerCode = code;
  const std::string prefix = std::string(baseBgStem) + code;
  const std::string a = ResolveCaseInsensitiveAsset(assets, prefix, ".A.PNG");
  const std::string b = ResolveCaseInsensitiveAsset(assets, prefix, ".B.PNG");
  const std::string c = ResolveCaseInsensitiveAsset(assets, prefix, ".C.PNG");
  // Exact CrossDays.exe FUN_004259d0: requires ALL THREE (.A, .B, .C) PNGs!
  if (a.empty() || b.empty() || c.empty())
    return result;

  result.assetIds = {a, b, c};
  result.valid = true;
  return result;
}

void CrossDaysAbcMouthController::Reset() {
  ResetComposition();
  baseBgStem_.clear();
  slots_.clear();
  negativeCache_.clear();
  lastEvaluatedTick_ = -1;
}

void CrossDaysAbcMouthController::SetActiveBackground(
    std::string_view bgAssetId) {
  ResetComposition();
  baseBgStem_ = StripImageExtension(bgAssetId);
  slots_.clear();
  negativeCache_.clear();
  lastEvaluatedTick_ = -1;
}

const std::vector<std::uint8_t> *
CrossDaysAbcMouthController::GetOrDecodeEnvelope(
    const Kotonoha::AssetProvider &assets, std::string_view voiceAssetId) {
  const std::string key = UpperAscii(voiceAssetId);
  const auto it = envelopeCache_.find(key);
  if (it != envelopeCache_.end())
    return &it->second;

  std::vector<std::uint8_t> env;
  try {
    if (assets.contains(std::string(voiceAssetId))) {
      const auto bytes = assets.read(std::string(voiceAssetId));
      std::vector<std::int16_t> pcm;
      if (Kotonoha::MediaDecoder::decodeMonoS16At44100(bytes, pcm, nullptr,
                                                       180000u)) {
        env = BuildActivityEnvelopeFromPcm(pcm, 44100);
      }
    }
  } catch (const std::exception &) {
    env.clear();
  }
  // Keep cache bounded so long sessions never accumulate unbounded memory.
  if (envelopeCache_.size() >= 256u) {
    envelopeCache_.clear();
  }
  auto [inserted, _] = envelopeCache_.emplace(key, std::move(env));
  return &inserted->second;
}

bool CrossDaysAbcMouthController::BindVoice(
    const Kotonoha::AssetProvider &assets, std::string_view speakerCode,
    std::string_view voiceAssetId, std::int64_t voiceStartTick) {
  const std::string code = NormalizeSpeakerCode(speakerCode);
  if (baseBgStem_.empty() || code.empty())
    return false;
  if (negativeCache_.find(code) != negativeCache_.end())
    return false;

  // Check if speaker already has a slot on this BG (FUN_00425590 wcscmp match).
  for (auto &slot : slots_) {
    if (slot.speakerCode == code) {
      const auto *env = GetOrDecodeEnvelope(assets, voiceAssetId);
      slot.voiceAssetId = std::string(voiceAssetId);
      slot.pcmActivityTicks = (env != nullptr) ? *env : std::vector<std::uint8_t>{};
      slot.voiceStartTick = voiceStartTick;
      slot.voiceBound = true;
      return true;
    }
  }
  if (slots_.size() >= kMaxSpeakerSlots)
    return false;

  const AbcMouthTriple triple = DiscoverTriple(assets, baseBgStem_, code);
  if (!triple.valid) {
    negativeCache_.insert(code);
    return false;
  }
  const auto *env = GetOrDecodeEnvelope(assets, voiceAssetId);
  AbcMouthSpeakerState slot;
  slot.speakerCode = code;
  slot.voiceAssetId = std::string(voiceAssetId);
  slot.triple = triple;
  slot.pcmActivityTicks = (env != nullptr) ? *env : std::vector<std::uint8_t>{};
  slot.voiceStartTick = voiceStartTick;
  slot.voiceBound = true;
  slot.phaseCounter = 0u;
  slot.currentFrame = AbcMouthFrame::A;
  slots_.push_back(std::move(slot));
  return true;
}

bool CrossDaysAbcMouthController::BindVoiceWithEnvelope(
    const Kotonoha::AssetProvider &assets, std::string_view speakerCode,
    std::string_view voiceAssetId, std::int64_t voiceStartTick,
    std::vector<std::uint8_t> activityTicks) {
  const std::string code = NormalizeSpeakerCode(speakerCode);
  if (baseBgStem_.empty() || code.empty())
    return false;
  if (negativeCache_.find(code) != negativeCache_.end())
    return false;

  for (auto &slot : slots_) {
    if (slot.speakerCode == code) {
      slot.voiceAssetId = std::string(voiceAssetId);
      slot.pcmActivityTicks = std::move(activityTicks);
      slot.voiceStartTick = voiceStartTick;
      slot.voiceBound = true;
      return true;
    }
  }
  if (slots_.size() >= kMaxSpeakerSlots)
    return false;

  const AbcMouthTriple triple = DiscoverTriple(assets, baseBgStem_, code);
  if (!triple.valid) {
    negativeCache_.insert(code);
    return false;
  }
  AbcMouthSpeakerState slot;
  slot.speakerCode = code;
  slot.voiceAssetId = std::string(voiceAssetId);
  slot.triple = triple;
  slot.pcmActivityTicks = std::move(activityTicks);
  slot.voiceStartTick = voiceStartTick;
  slot.voiceBound = true;
  slot.phaseCounter = 0u;
  slot.currentFrame = AbcMouthFrame::A;
  slots_.push_back(std::move(slot));
  return true;
}

void CrossDaysAbcMouthController::UnbindVoice(std::string_view speakerCode) {
  const std::string code = NormalizeSpeakerCode(speakerCode);
  for (auto &slot : slots_) {
    if (slot.speakerCode == code) {
      slot.voiceBound = false;
      if (slot.phaseCounter != 0u || slot.currentFrame != AbcMouthFrame::A) {
        slot.phaseCounter = 0u;
        slot.currentFrame = AbcMouthFrame::A;
        ++slot.transitionCount;
      }
    }
  }
}

void CrossDaysAbcMouthController::UnbindAllVoices() {
  for (auto &slot : slots_) {
    slot.voiceBound = false;
    if (slot.phaseCounter != 0u || slot.currentFrame != AbcMouthFrame::A) {
      slot.phaseCounter = 0u;
      slot.currentFrame = AbcMouthFrame::A;
      ++slot.transitionCount;
    }
  }
}

void CrossDaysAbcMouthController::StepSingleTick(std::int64_t tick) {
  if (tick < 0)
    return;
  // Exact CrossDays.exe FUN_004240e0 per-slot tick logic.
  for (auto &slot : slots_) {
    if (!slot.triple.valid)
      continue;
    if (!slot.voiceBound) {
      if (slot.phaseCounter != 0u || slot.currentFrame != AbcMouthFrame::A) {
        slot.phaseCounter = 0u;
        slot.currentFrame = AbcMouthFrame::A;
        ++slot.transitionCount;
      }
      continue;
    }
    const std::int64_t relTick = tick - slot.voiceStartTick;
    const bool active =
        (relTick >= 0) &&
        (static_cast<std::size_t>(relTick) < slot.pcmActivityTicks.size()) &&
        (slot.pcmActivityTicks[static_cast<std::size_t>(relTick)] != 0u);

    if (active) {
      if ((tick % kTickDivisor) == 0) {
        ++slot.phaseCounter;
      }
      const auto nextFrame =
          static_cast<AbcMouthFrame>(slot.phaseCounter % 3u);
      if (slot.currentFrame != nextFrame) {
        slot.currentFrame = nextFrame;
        ++slot.transitionCount;
      }
    } else if (slot.currentFrame != AbcMouthFrame::A) {
      // Exact FUN_004240e0 silence tail: finish closing cycle back to A (0).
      if ((tick % kTickDivisor) == 0) {
        ++slot.phaseCounter;
      }
      const auto nextFrame =
          static_cast<AbcMouthFrame>(slot.phaseCounter % 3u);
      if (slot.currentFrame != nextFrame) {
        slot.currentFrame = nextFrame;
        ++slot.transitionCount;
      }
    }
  }
}

void CrossDaysAbcMouthController::Update(std::int64_t masterTick, bool paused,
                                         double playbackRate) {
  // Exact CrossDays.exe FUN_004247f0: skip FUN_004240e0 when paused OR
  // playbackRate >= 12.0 (x16 / x32 fast-forward freezes mouth cleanly).
  if (paused || playbackRate >= kFreezePlaybackRate - 1e-6) {
    lastEvaluatedTick_ = masterTick;
    return;
  }
  if (masterTick < 0)
    return;
  if (masterTick < lastEvaluatedTick_) {
    lastEvaluatedTick_ = masterTick - 1;
  }
  // Guard against huge seek jumps causing unnecessary loops.
  const std::int64_t startTick =
      std::max<std::int64_t>(lastEvaluatedTick_ + 1,
                             std::max<std::int64_t>(0, masterTick - 240));
  for (std::int64_t t = startTick; t <= masterTick; ++t) {
    StepSingleTick(t);
  }
  lastEvaluatedTick_ = masterTick;
}

std::vector<SDL_Texture *> CrossDaysAbcMouthController::ResolveLayers(
    Kotonoha::RendererRef renderer, Kotonoha::AssetProvider &assets) const {
  std::vector<SDL_Texture *> layers;
  for (const auto &slot : slots_) {
    if (!slot.triple.valid) continue;
    const auto idx = static_cast<std::size_t>(slot.currentFrame);
    if (idx >= slot.triple.assetIds.size() || slot.triple.assetIds[idx].empty())
      continue;
    try {
      auto &tex = assets.texture(renderer, slot.triple.assetIds[idx]);
      if (!SDL_SetTextureBlendMode(&tex, SDL_BLENDMODE_BLEND) ||
          !SDL_SetTextureScaleMode(&tex, SDL_SCALEMODE_LINEAR))
        throw std::runtime_error(SDL_GetError());
      layers.push_back(&tex);
    } catch (const std::exception &error) {
      SDL_LogWarn(Kotonoha::LogUI, "ABC layer unavailable: %s", error.what());
    }
  }
  return layers;
}

void CrossDaysAbcMouthController::Render(Kotonoha::RendererRef renderer,
                                         Kotonoha::AssetProvider &assets,
                                         const SDL_FRect &dstRect) const {
  for (auto *layer : ResolveLayers(renderer, assets))
    SDL_RenderTexture(&renderer, layer, nullptr, &dstRect);
}

void CrossDaysAbcMouthController::ResetComposition() {
  composite_.reset();
  compositeRenderer_ = nullptr;
  compositeKey_.clear();
  ++compositeSerial_;
}

void CrossDaysAbcMouthController::RenderBackground(
    Kotonoha::RendererRef renderer, Kotonoha::AssetProvider &assets,
    const std::string &baseId, const SDL_FRect &dstRect,
    Kotonoha::Upscaling &upscaling) {
  auto &base = assets.texture(renderer, baseId);
  auto layers = ResolveLayers(renderer, assets);
  const auto raw = [&] {
    if (!SDL_RenderTexture(&renderer, &base, nullptr, &dstRect))
      throw std::runtime_error(SDL_GetError());
    for (auto *layer : layers)
      if (!SDL_RenderTexture(&renderer, layer, nullptr, &dstRect))
        throw std::runtime_error(SDL_GetError());
  };
  // Preserve the original direct drawing path when upscale is disabled.
  if (!upscaling.getSettings().enabled()) {
    raw();
    return;
  }
  try {
    std::vector<SDL_PropertiesID> key{SDL_GetTextureProperties(&base)};
    for (auto *layer : layers) key.push_back(SDL_GetTextureProperties(layer));
    if (std::find(key.begin(), key.end(), 0) != key.end())
      throw std::runtime_error("ABC source has no texture identity");
    const int w = base.w, h = base.h;
    if (!composite_ || compositeRenderer_ != &renderer ||
        composite_->w != w || composite_->h != h) {
      ResetComposition();
      composite_.reset(SDL_CreateTexture(&renderer, SDL_PIXELFORMAT_RGBA32,
                                        SDL_TEXTUREACCESS_TARGET, w, h));
      if (!composite_ ||
          !SDL_SetTextureBlendMode(composite_.get(), SDL_BLENDMODE_NONE) ||
          !SDL_SetTextureScaleMode(composite_.get(), SDL_SCALEMODE_LINEAR))
        throw std::runtime_error(SDL_GetError());
      compositeRenderer_ = &renderer;
    }
    if (compositeKey_ != key) {
      // Guard every renderer state, including the 4:3 viewport and alpha
      // blend mode. Restore before calling the engine's GPU backend.
      struct Restore {
        SDL_Renderer *r;
        SDL_Texture *target;
        SDL_Rect viewport{},clip{};
        bool hasViewport, hasClip;
        float sx=1, sy=1;
        int lw=0,lh=0;
        SDL_RendererLogicalPresentation presentation=SDL_LOGICAL_PRESENTATION_DISABLED;
        SDL_BlendMode blend=SDL_BLENDMODE_NONE;
        Uint8 red=0,green=0,blue=0,alpha=255;
        explicit Restore(SDL_Renderer *renderer)
            : r(renderer),target(SDL_GetRenderTarget(r)),
              hasViewport(SDL_RenderViewportSet(r)),hasClip(SDL_RenderClipEnabled(r)) {
          if (!SDL_GetRenderViewport(r,&viewport) ||
              !SDL_GetRenderClipRect(r,&clip) ||
              !SDL_GetRenderScale(r,&sx,&sy) ||
              !SDL_GetRenderLogicalPresentation(r,&lw,&lh,&presentation) ||
              !SDL_GetRenderDrawColor(r,&red,&green,&blue,&alpha) ||
              !SDL_GetRenderDrawBlendMode(r,&blend))
            throw std::runtime_error(SDL_GetError());
        }
        ~Restore() {
          SDL_SetRenderTarget(r,target);
          SDL_SetRenderLogicalPresentation(r,lw,lh,presentation);
          SDL_SetRenderScale(r,sx,sy);
          SDL_SetRenderViewport(r,hasViewport?&viewport:nullptr);
          SDL_SetRenderClipRect(r,hasClip?&clip:nullptr);
          SDL_SetRenderDrawBlendMode(r,blend);
          SDL_SetRenderDrawColor(r,red,green,blue,alpha);
        }
      } restore(&renderer);
      const auto require=[](bool ok) {
        if (!ok) throw std::runtime_error(SDL_GetError());
      };
      require(SDL_SetRenderTarget(&renderer,composite_.get()));
      require(SDL_SetRenderLogicalPresentation(&renderer,0,0,SDL_LOGICAL_PRESENTATION_DISABLED));
      require(SDL_SetRenderScale(&renderer,1,1));
      require(SDL_SetRenderViewport(&renderer,nullptr));
      require(SDL_SetRenderClipRect(&renderer,nullptr));
      require(SDL_SetRenderDrawBlendMode(&renderer,SDL_BLENDMODE_NONE));
      require(SDL_SetRenderDrawColor(&renderer,0,0,0,0));
      require(SDL_RenderClear(&renderer));
      require(SDL_RenderTexture(&renderer,&base,nullptr,nullptr));
      for (auto *layer : layers)
        require(SDL_RenderTexture(&renderer,layer,nullptr,nullptr));
      compositeKey_ = std::move(key);
      ++compositeSerial_;
    }
    auto &presented=upscaling.process(*composite_,compositeSerial_);
    if (!SDL_SetTextureBlendMode(&presented,SDL_BLENDMODE_NONE) ||
        !SDL_RenderTexture(&renderer,&presented,nullptr,&dstRect))
      throw std::runtime_error(SDL_GetError());
  } catch (const std::exception &error) {
    // Never lose the active background just because the optional GPU pipeline
    // or intermediate target failed.
    SDL_LogWarn(Kotonoha::LogUpscaler,"ABC composite fallback: %s",error.what());
    ResetComposition();
    raw();
  }
}

AbcMouthTelemetry
CrossDaysAbcMouthController::SnapshotTelemetry(double playbackRate) const {
  AbcMouthTelemetry t;
  t.baseBgStem = baseBgStem_;
  t.boundSpeakerCount = slots_.size();
  t.negativeCacheCount = negativeCache_.size();
  t.frozenBySpeed = (playbackRate >= kFreezePlaybackRate - 1e-6);
  for (const auto &slot : slots_) {
    if (slot.voiceBound)
      ++t.activeSpeakingCount;
    t.speakerFrames.emplace_back(slot.speakerCode, slot.currentFrame);
    t.totalFrameTransitions += slot.transitionCount;
  }
  return t;
}

} // namespace CrossDays
