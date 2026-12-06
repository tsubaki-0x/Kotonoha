#include <Kotonoha/media/PcmDiagnosticTap.hpp>

#if defined(KOTONOHA_ENABLE_PCM_DIAGNOSTICS) &&                                \
    !defined(KOTONOHA_DISTRIBUTION_BUILD)

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>

namespace Kotonoha {

namespace {

std::atomic<bool> gEnabled{false};
std::atomic<std::uint64_t> gNextStreamId{1};

std::uint64_t SaturatingAdd(std::uint64_t current,
                            std::uint64_t amount) noexcept {
  const auto max = std::numeric_limits<std::uint64_t>::max();
  return amount > max - current ? max : current + amount;
}

struct SpinLock {
  std::atomic_flag flag = ATOMIC_FLAG_INIT;

  void lock() noexcept {
    while (flag.test_and_set(std::memory_order_acquire)) {
      // Control thread only; producers never call lock().
    }
  }

  bool try_lock() noexcept { return !flag.test_and_set(std::memory_order_acquire); }

  void unlock() noexcept { flag.clear(std::memory_order_release); }
};

struct SpinGuard {
  SpinLock &lk;
  explicit SpinGuard(SpinLock &l) noexcept : lk(l) { lk.lock(); }
  ~SpinGuard() noexcept { lk.unlock(); }
};

struct TrySpinGuard {
  SpinLock &lk;
  const bool owns;
  explicit TrySpinGuard(SpinLock &l) noexcept : lk(l), owns(l.try_lock()) {}
  ~TrySpinGuard() noexcept { if (owns) lk.unlock(); }
};

struct RingState {
  SpinLock lock;
  std::vector<PcmSubmissionRecord> records;
  std::vector<float> samples;
  std::size_t recordCapacity = 0;
  std::size_t sampleCapacity = 0;
  std::size_t recordWriteIdx = 0;
  std::size_t recordCount = 0;
  std::size_t sampleWriteIdx = 0;
  std::size_t sampleCount = 0;
  std::uint64_t nextSequence = 1;
  std::uint64_t lastTimestampNs = 0;
  std::uint64_t cumulativeSamplesWritten = 0;
  std::uint64_t totalAttempts = 0;
  std::uint64_t totalSucceeded = 0;
  std::uint64_t totalFailed = 0;
  std::uint64_t totalSamplesSubmitted = 0;
  std::uint64_t totalSamplesCaptured = 0;
  std::uint64_t totalSamplesDropped = 0;
  std::atomic<std::uint64_t> contentionDroppedAttempts{0};
  std::atomic<std::uint64_t> contentionDroppedSamples{0};
  std::uint64_t invalidInputAttempts = 0;
  std::uint64_t recordOverflowCount = 0;
  std::uint64_t sampleOverflowCount = 0;
};

RingState &GlobalState() noexcept {
  static RingState state;
  return state;
}

void CopyStreamLabel(char (&dst)[64], const char *src) noexcept {
  std::memset(dst, 0, sizeof(dst));
  if (!src)
    return;
  std::size_t i = 0;
  for (; i + 1 < sizeof(dst) && src[i] != '\0'; ++i) {
    dst[i] = src[i];
  }
  dst[i] = '\0';
}

template <typename SampleReader>
void RecordImpl(std::uint64_t streamId, const char *streamLabel,
                PcmSourceFormat fmt, int sampleRateHz, int channels, float gain,
                std::size_t sampleCount, bool succeeded,
                bool validInput, SampleReader &&readSample) noexcept {
  if (!PcmDiagnosticTap::IsEnabled())
    return;

  auto &st = GlobalState();
  TrySpinGuard guard(st.lock);
  if (!guard.owns) {
    // One atomic operation per counter: even the contention path never spins.
    st.contentionDroppedAttempts.fetch_add(1, std::memory_order_relaxed);
    st.contentionDroppedSamples.fetch_add(
        static_cast<std::uint64_t>(sampleCount), std::memory_order_relaxed);
    return;
  }
  if (!PcmDiagnosticTap::IsEnabled())
    return;
  const std::uint64_t tsNs =
      std::max(SDL_GetTicksNS(), st.lastTimestampNs);
  st.lastTimestampNs = tsNs;

  bool inputValid = validInput && sampleRateHz > 0 && channels > 0 &&
                    std::isfinite(gain) && gain >= 0.0f &&
                    sampleCount <= std::numeric_limits<std::uint32_t>::max();

  st.totalAttempts = SaturatingAdd(st.totalAttempts, 1);
  if (succeeded) {
    st.totalSucceeded = SaturatingAdd(st.totalSucceeded, 1);
  } else {
    st.totalFailed = SaturatingAdd(st.totalFailed, 1);
  }
  st.totalSamplesSubmitted = SaturatingAdd(
      st.totalSamplesSubmitted, static_cast<std::uint64_t>(sampleCount));

  std::size_t toCapture = 0;
  std::size_t startOffsetInInput = 0;
  bool sampleValuesInvalid = false;
  if (succeeded && inputValid && sampleCount > 0 && st.sampleCapacity > 0) {
    if (sampleCount > st.sampleCapacity) {
      // Retain the newest tail that fits inside the bounded ring.
      const std::size_t dropped = sampleCount - st.sampleCapacity;
      st.totalSamplesDropped = SaturatingAdd(
          st.totalSamplesDropped, static_cast<std::uint64_t>(dropped));
      st.sampleOverflowCount = SaturatingAdd(st.sampleOverflowCount, 1);
      startOffsetInInput = dropped;
      toCapture = st.sampleCapacity;
    } else {
      toCapture = sampleCount;
    }

    // Validate only the bounded portion that can actually be retained. This
    // keeps the producer's validation work capped by the ring's hard limit.
    for (std::size_t i = 0; i < toCapture; ++i) {
      if (!std::isfinite(readSample(startOffsetInInput + i))) {
        inputValid = false;
        sampleValuesInvalid = true;
        st.totalSamplesDropped = SaturatingAdd(
            st.totalSamplesDropped, static_cast<std::uint64_t>(toCapture));
        toCapture = 0;
        break;
      }
    }
  }

  if (!inputValid) {
    st.invalidInputAttempts = SaturatingAdd(st.invalidInputAttempts, 1);
    if (succeeded && !sampleValuesInvalid && sampleCount > 0 &&
        st.sampleCapacity > 0) {
      st.totalSamplesDropped = SaturatingAdd(
          st.totalSamplesDropped, static_cast<std::uint64_t>(sampleCount));
    }
  }

  const std::uint64_t sampleStartOffset = st.cumulativeSamplesWritten;
  if (toCapture > 0) {
    if (st.sampleCount + toCapture > st.sampleCapacity) {
      const std::size_t evicted =
          (st.sampleCount + toCapture) - st.sampleCapacity;
      st.totalSamplesDropped = SaturatingAdd(
          st.totalSamplesDropped, static_cast<std::uint64_t>(evicted));
      st.sampleOverflowCount = SaturatingAdd(st.sampleOverflowCount, 1);
    }
    for (std::size_t i = 0; i < toCapture; ++i) {
      st.samples[st.sampleWriteIdx] = readSample(startOffsetInInput + i);
      st.sampleWriteIdx = (st.sampleWriteIdx + 1) % st.sampleCapacity;
    }
    st.sampleCount = std::min(st.sampleCapacity, st.sampleCount + toCapture);
    st.cumulativeSamplesWritten = SaturatingAdd(
        st.cumulativeSamplesWritten, static_cast<std::uint64_t>(toCapture));
    st.totalSamplesCaptured = SaturatingAdd(
        st.totalSamplesCaptured, static_cast<std::uint64_t>(toCapture));
  }

  if (st.recordCapacity > 0) {
    if (st.recordCount == st.recordCapacity) {
      st.recordOverflowCount = SaturatingAdd(st.recordOverflowCount, 1);
    }
    PcmSubmissionRecord rec;
    rec.sequenceNumber = st.nextSequence++;
    rec.timestampNs = tsNs;
    rec.streamId = streamId;
    CopyStreamLabel(rec.streamLabel, streamLabel);
    rec.sourceFormat = fmt;
    rec.sampleRateHz = sampleRateHz;
    rec.channels = channels;
    const auto maxRecordCount =
        static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max());
    rec.frameCount = channels > 0
                         ? static_cast<std::uint32_t>(std::min(
                               sampleCount / static_cast<std::size_t>(channels),
                               maxRecordCount))
                         : 0u;
    rec.sampleCount = static_cast<std::uint32_t>(
        std::min(sampleCount, maxRecordCount));
    rec.capturedSampleCount = static_cast<std::uint32_t>(toCapture);
    rec.cumulativeSampleStart = sampleStartOffset;
    rec.gain = gain;
    rec.attempted = true;
    rec.succeeded = succeeded;

    st.records[st.recordWriteIdx] = rec;
    st.recordWriteIdx = (st.recordWriteIdx + 1) % st.recordCapacity;
    st.recordCount = std::min(st.recordCapacity, st.recordCount + 1);
  }
}

std::string EscapeJson(const char *s) {
  std::string out;
  if (!s)
    return out;
  for (const char *p = s; *p != '\0'; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    if (c == '"' || c == '\\') {
      out.push_back('\\');
      out.push_back(static_cast<char>(c));
    } else if (c >= 0x20 && c < 0x7f) {
      out.push_back(static_cast<char>(c));
    }
  }
  return out;
}

} // namespace

bool PcmDiagnosticTap::IsEnabled() noexcept {
  return gEnabled.load(std::memory_order_acquire);
}

std::uint64_t PcmDiagnosticTap::AllocateStreamId() noexcept {
  return gNextStreamId.fetch_add(1, std::memory_order_relaxed);
}

void PcmDiagnosticTap::Enable(const PcmDiagnosticConfig &config) {
  const std::size_t recCap = std::clamp<std::size_t>(config.maxRecords, 1, 8192);
  const std::size_t smpCap = std::clamp<std::size_t>(config.maxSamples, 1, 1048576);

  // Pre-allocate outside the spinlock on the control thread.
  std::vector<PcmSubmissionRecord> newRecords(recCap);
  std::vector<float> newSamples(smpCap, 0.0f);

  // Disable briefly while swapping storage so no producer races with swap.
  gEnabled.store(false, std::memory_order_release);
  auto &st = GlobalState();
  {
    SpinGuard guard(st.lock);
    st.records.swap(newRecords);
    st.samples.swap(newSamples);
    st.recordCapacity = recCap;
    st.sampleCapacity = smpCap;
    st.recordWriteIdx = 0;
    st.recordCount = 0;
    st.sampleWriteIdx = 0;
    st.sampleCount = 0;
    st.nextSequence = 1;
    st.lastTimestampNs = 0;
    st.cumulativeSamplesWritten = 0;
    st.totalAttempts = 0;
    st.totalSucceeded = 0;
    st.totalFailed = 0;
    st.totalSamplesSubmitted = 0;
    st.totalSamplesCaptured = 0;
    st.totalSamplesDropped = 0;
    st.contentionDroppedAttempts.store(0);
    st.contentionDroppedSamples.store(0);
    st.invalidInputAttempts = 0;
    st.recordOverflowCount = 0;
    st.sampleOverflowCount = 0;
  }
  gEnabled.store(true, std::memory_order_release);
}

void PcmDiagnosticTap::Disable() noexcept {
  gEnabled.store(false, std::memory_order_release);
}

void PcmDiagnosticTap::Reset() noexcept {
  auto &st = GlobalState();
  SpinGuard guard(st.lock);
  st.recordWriteIdx = 0;
  st.recordCount = 0;
  st.sampleWriteIdx = 0;
  st.sampleCount = 0;
  st.nextSequence = 1;
  st.lastTimestampNs = 0;
  st.cumulativeSamplesWritten = 0;
  st.totalAttempts = 0;
  st.totalSucceeded = 0;
  st.totalFailed = 0;
  st.totalSamplesSubmitted = 0;
  st.totalSamplesCaptured = 0;
  st.totalSamplesDropped = 0;
  st.contentionDroppedAttempts.store(0);
  st.contentionDroppedSamples.store(0);
  st.invalidInputAttempts = 0;
  st.recordOverflowCount = 0;
  st.sampleOverflowCount = 0;
}

void PcmDiagnosticTap::RecordFloat32(std::uint64_t streamId,
                                     const char *streamLabel, int sampleRateHz,
                                     int channels, float gain,
                                     const float *interleavedSamples,
                                     std::size_t sampleCount,
                                     bool succeeded) noexcept {
  if (!IsEnabled())
    return;
  RecordImpl(streamId, streamLabel, PcmSourceFormat::Float32, sampleRateHz,
             channels, gain, sampleCount, succeeded,
             interleavedSamples != nullptr || sampleCount == 0,
             [interleavedSamples](std::size_t i) noexcept -> float {
               return interleavedSamples ? interleavedSamples[i] : 0.0f;
             });
}

void PcmDiagnosticTap::RecordInt16(std::uint64_t streamId,
                                   const char *streamLabel, int sampleRateHz,
                                   int channels, float gain,
                                   const std::int16_t *interleavedSamples,
                                   std::size_t sampleCount,
                                   bool succeeded) noexcept {
  if (!IsEnabled())
    return;
  RecordImpl(streamId, streamLabel, PcmSourceFormat::Int16, sampleRateHz,
             channels, gain, sampleCount, succeeded,
             interleavedSamples != nullptr || sampleCount == 0,
             [interleavedSamples](std::size_t i) noexcept -> float {
               if (!interleavedSamples)
                 return 0.0f;
               return static_cast<float>(interleavedSamples[i]) / 32768.0f;
             });
}

PcmDiagnosticStats PcmDiagnosticTap::SnapshotStats() noexcept {
  auto &st = GlobalState();
  SpinGuard guard(st.lock);
  PcmDiagnosticStats out;
  out.compiledIn = true;
  out.enabled = gEnabled.load(std::memory_order_relaxed);
  out.totalAttempts = st.totalAttempts;
  out.totalSucceeded = st.totalSucceeded;
  out.totalFailed = st.totalFailed;
  out.totalSamplesSubmitted = st.totalSamplesSubmitted;
  out.totalSamplesCaptured = st.totalSamplesCaptured;
  out.totalSamplesDropped = st.totalSamplesDropped;
  out.contentionDroppedAttempts = st.contentionDroppedAttempts.load();
  out.contentionDroppedSamples = st.contentionDroppedSamples.load();
  out.invalidInputAttempts = st.invalidInputAttempts;
  out.recordOverflowCount = st.recordOverflowCount;
  out.sampleOverflowCount = st.sampleOverflowCount;
  out.recordCapacity = static_cast<std::uint64_t>(st.recordCapacity);
  out.sampleCapacity = static_cast<std::uint64_t>(st.sampleCapacity);
  return out;
}

PcmDiagnosticSnapshot PcmDiagnosticTap::CaptureSnapshot(bool clearAfterCapture) {
  auto &st = GlobalState();
  PcmDiagnosticSnapshot snap;
  SpinGuard guard(st.lock);

  snap.stats.compiledIn = true;
  snap.stats.enabled = gEnabled.load(std::memory_order_relaxed);
  snap.stats.totalAttempts = st.totalAttempts;
  snap.stats.totalSucceeded = st.totalSucceeded;
  snap.stats.totalFailed = st.totalFailed;
  snap.stats.totalSamplesSubmitted = st.totalSamplesSubmitted;
  snap.stats.totalSamplesCaptured = st.totalSamplesCaptured;
  snap.stats.totalSamplesDropped = st.totalSamplesDropped;
  snap.stats.contentionDroppedAttempts = st.contentionDroppedAttempts.load();
  snap.stats.contentionDroppedSamples = st.contentionDroppedSamples.load();
  snap.stats.invalidInputAttempts = st.invalidInputAttempts;
  snap.stats.recordOverflowCount = st.recordOverflowCount;
  snap.stats.sampleOverflowCount = st.sampleOverflowCount;
  snap.stats.recordCapacity = static_cast<std::uint64_t>(st.recordCapacity);
  snap.stats.sampleCapacity = static_cast<std::uint64_t>(st.sampleCapacity);

  if (st.recordCount > 0 && st.recordCapacity > 0) {
    snap.records.resize(st.recordCount);
    const std::size_t oldestRec =
        (st.recordWriteIdx + st.recordCapacity - st.recordCount) %
        st.recordCapacity;
    for (std::size_t i = 0; i < st.recordCount; ++i) {
      snap.records[i] = st.records[(oldestRec + i) % st.recordCapacity];
    }
  }

  snap.oldestRetainedSampleOffset =
      st.cumulativeSamplesWritten - static_cast<std::uint64_t>(st.sampleCount);
  if (st.sampleCount > 0 && st.sampleCapacity > 0) {
    snap.samples.resize(st.sampleCount);
    const std::size_t oldestSmp =
        (st.sampleWriteIdx + st.sampleCapacity - st.sampleCount) %
        st.sampleCapacity;
    for (std::size_t i = 0; i < st.sampleCount; ++i) {
      snap.samples[i] = st.samples[(oldestSmp + i) % st.sampleCapacity];
    }
  }

  if (clearAfterCapture) {
    st.recordWriteIdx = 0;
    st.recordCount = 0;
    st.sampleWriteIdx = 0;
    st.sampleCount = 0;
    // Do not reuse offsets when streaming successive snapshots to an analyst.
  }

  return snap;
}

bool PcmDiagnosticTap::ExtractRecordSamples(
    const PcmDiagnosticSnapshot &snapshot, const PcmSubmissionRecord &record,
    std::vector<float> &outSamples) {
  outSamples.clear();
  if (!record.succeeded || record.capturedSampleCount == 0)
    return false;
  if (record.cumulativeSampleStart < snapshot.oldestRetainedSampleOffset)
    return false;
  const std::uint64_t relStart =
      record.cumulativeSampleStart - snapshot.oldestRetainedSampleOffset;
  if (relStart > snapshot.samples.size() ||
      record.capturedSampleCount > snapshot.samples.size() - relStart)
    return false;
  outSamples.assign(
      snapshot.samples.begin() + static_cast<std::ptrdiff_t>(relStart),
      snapshot.samples.begin() +
          static_cast<std::ptrdiff_t>(relStart + record.capturedSampleCount));
  return true;
}

bool PcmDiagnosticTap::WriteSummaryJson(
    const std::filesystem::path &outputPath,
    const PcmDiagnosticSnapshot &snapshot) {
  std::error_code ec;
  if (outputPath.has_parent_path()) {
    std::filesystem::create_directories(outputPath.parent_path(), ec);
  }
  std::ostringstream out;

  struct StreamAgg {
    std::string label;
    int sampleRateHz = 0;
    int channels = 0;
    std::uint64_t attempts = 0;
    std::uint64_t succeeded = 0;
    std::uint64_t failed = 0;
    std::uint64_t samples = 0;
    double sumSquares = 0.0;
    std::uint64_t rmsSamples = 0;
    float peakAbs = 0.0f;
  };
  std::map<std::uint64_t, StreamAgg> perStream;
  std::vector<float> tmp;
  for (const auto &r : snapshot.records) {
    auto &agg = perStream[r.streamId];
    if (agg.label.empty())
      agg.label = r.streamLabel;
    agg.sampleRateHz = r.sampleRateHz;
    agg.channels = r.channels;
    agg.attempts += 1;
    if (r.succeeded)
      agg.succeeded += 1;
    else
      agg.failed += 1;
    agg.samples += r.sampleCount;
    if (ExtractRecordSamples(snapshot, r, tmp)) {
      for (float v : tmp) {
        if (!std::isfinite(v)) continue;
        ++agg.rmsSamples;
        const float a = std::fabs(v);
        if (a > agg.peakAbs)
          agg.peakAbs = a;
        agg.sumSquares += static_cast<double>(v) * static_cast<double>(v);
      }

    }
  }

  out << "{\n";
  out << "  \"capture_point\": \"pre_mix_sdl_put_audio_stream_data\",\n";
  out << "  \"compiled_in\": " << (snapshot.stats.compiledIn ? "true" : "false")
      << ",\n";
  out << "  \"enabled\": " << (snapshot.stats.enabled ? "true" : "false")
      << ",\n";
  out << "  \"stats\": {\n";
  out << "    \"total_attempts\": " << snapshot.stats.totalAttempts << ",\n";
  out << "    \"total_succeeded\": " << snapshot.stats.totalSucceeded << ",\n";
  out << "    \"total_failed\": " << snapshot.stats.totalFailed << ",\n";
  out << "    \"total_samples_submitted\": "
      << snapshot.stats.totalSamplesSubmitted << ",\n";
  out << "    \"total_samples_captured\": "
      << snapshot.stats.totalSamplesCaptured << ",\n";
  out << "    \"total_samples_dropped\": " << snapshot.stats.totalSamplesDropped
      << ",\n";
  out << "    \"contention_dropped_attempts\": " << snapshot.stats.contentionDroppedAttempts << ",\n";
  out << "    \"contention_dropped_samples\": " << snapshot.stats.contentionDroppedSamples << ",\n";
  out << "    \"invalid_input_attempts\": " << snapshot.stats.invalidInputAttempts << ",\n";
  out << "    \"record_overflow_count\": " << snapshot.stats.recordOverflowCount
      << ",\n";
  out << "    \"sample_overflow_count\": " << snapshot.stats.sampleOverflowCount
      << ",\n";
  out << "    \"retained_records\": " << snapshot.records.size() << ",\n";
  out << "    \"retained_samples\": " << snapshot.samples.size() << ",\n";
  out << "    \"record_capacity\": " << snapshot.stats.recordCapacity << ",\n";
  out << "    \"sample_capacity\": " << snapshot.stats.sampleCapacity << "\n";
  out << "  },\n";
  out << "  \"streams\": [\n";
  std::size_t idx = 0;
  for (const auto &kv : perStream) {
    const auto &agg = kv.second;
    const double rms = (agg.rmsSamples > 0)
                           ? std::sqrt(agg.sumSquares /
                                       static_cast<double>(agg.rmsSamples))
                           : 0.0;
    out << "    {\n";
    out << "      \"stream_id\": " << kv.first << ",\n";
    out << "      \"label\": \"" << EscapeJson(agg.label.c_str()) << "\",\n";
    out << "      \"sample_rate_hz\": " << agg.sampleRateHz << ",\n";
    out << "      \"channels\": " << agg.channels << ",\n";
    out << "      \"attempts\": " << agg.attempts << ",\n";
    out << "      \"succeeded\": " << agg.succeeded << ",\n";
    out << "      \"failed\": " << agg.failed << ",\n";
    out << "      \"samples_submitted\": " << agg.samples << ",\n";
    out << std::fixed << std::setprecision(6);
    out << "      \"peak_abs\": " << agg.peakAbs << ",\n";
    out << "      \"rms\": " << rms << "\n";
    out << "    }" << (++idx < perStream.size() ? "," : "") << "\n";
  }
  out << "  ]\n";
  out << "}\n";
  if (!out.good())
    return false;
  const std::string payload = out.str();
  return SDL_SaveFile(outputPath.string().c_str(), payload.data(),
                      payload.size());
}

} // namespace Kotonoha

#endif
