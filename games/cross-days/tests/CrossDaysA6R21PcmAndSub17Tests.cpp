// A6-R21 (38th CTest): Authorized DEV-only Generic Pre-Mix PCM Ring-Tap
// Validation, SUB-17 18-Contract Real Pre-Mix PCM Differential Suite,
// Mandatory PCM Negative Controls (8/8), and Real Measured Overhead Benchmark.
//
// Zero bare assert(); every check runs in Release and fails with non-zero exit.

#include <Kotonoha/media/AudioMixer.hpp>
#include <Kotonoha/media/PcmDiagnosticTap.hpp>
#include <Kotonoha/media/PcmPlayer.hpp>
#include <Kotonoha/media/MediaPlayer.hpp>
#include <limits>
#include <memory>

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

int gChecksPassed = 0;

void Check(bool cond, const char *msg, int line) {
  if (!cond) {
    std::ostringstream oss;
    oss << "[FAIL] line " << line << ": " << msg;
    throw std::runtime_error(oss.str());
  }
  ++gChecksPassed;
}

#define CHECK(cond, msg) Check((cond), (msg), __LINE__)

constexpr double kPi = 3.14159265358979323846;

struct ComparatorResult {
  bool ok = true;
  std::string reason;
};

// Strict PCM differential comparator used for both positive SUB-17 contracts
// and mandatory negative controls (dropped sample, duplicated sample, reorder,
// channel swap, gain mismatch, overflow, stream ID mismatch, failed submit).
ComparatorResult ComparePcmSubmission(
    const Kotonoha::PcmDiagnosticSnapshot &snap,
    std::uint64_t expectedStreamId, int expectedRate, int expectedChannels,
    float expectedGain, const std::vector<float> &expectedSamples,
    float absTolerance = 1.0e-3f) {
  if (!std::isfinite(absTolerance) || absTolerance < 0.0f) {
    return {false, "invalid_tolerance"};
  }
  if (expectedRate <= 0 || expectedChannels <= 0 ||
      !std::isfinite(expectedGain) || expectedGain < 0.0f) {
    return {false, "invalid_expected_format_or_gain"};
  }
  if (snap.stats.totalFailed > 0) {
    return {false, "failed_submission_detected"};
  }
  if (snap.stats.totalSamplesDropped > 0 ||
      snap.stats.sampleOverflowCount > 0 ||
      snap.stats.recordOverflowCount > 0 ||
      snap.stats.contentionDroppedAttempts > 0 ||
      snap.stats.contentionDroppedSamples > 0 ||
      snap.stats.invalidInputAttempts > 0) {
    return {false, "ring_overflow_or_dropped_samples"};
  }

  std::vector<float> actual;
  std::uint64_t prevSeq = 0;
  std::uint64_t prevTs = 0;
  bool foundStream = false;
  for (const auto &r : snap.records) {
    if (r.sequenceNumber <= prevSeq) {
      return {false, "sequence_reordered"};
    }
    if (r.timestampNs < prevTs) {
      return {false, "timestamp_non_monotonic"};
    }
    prevSeq = r.sequenceNumber;
    prevTs = r.timestampNs;
    if (r.streamId != expectedStreamId) {
      continue;
    }
    foundStream = true;
    if (!r.attempted || !r.succeeded) {
      return {false, "record_not_succeeded"};
    }
    if (r.sampleRateHz != expectedRate || r.channels != expectedChannels) {
      return {false, "format_mismatch"};
    }
    if (r.sampleCount != r.capturedSampleCount) {
      return {false, "sample_count_mismatch"};
    }
    if (!std::isfinite(r.gain) || r.gain < 0.0f ||
        !std::isfinite(expectedGain) ||
        std::fabs(r.gain - expectedGain) > 1.0e-4f) {
      return {false, "gain_mismatch"};
    }
    std::vector<float> chunk;
    if (!Kotonoha::PcmDiagnosticTap::ExtractRecordSamples(snap, r, chunk)) {
      return {false, "samples_evicted_or_missing"};
    }
    actual.insert(actual.end(), chunk.begin(), chunk.end());
  }

  if (!foundStream) {
    return {false, "stream_id_mismatch"};
  }
  if (actual.size() != expectedSamples.size()) {
    return {false, "sample_count_mismatch"};
  }
  for (std::size_t i = 0; i < actual.size(); ++i) {
    if (!std::isfinite(actual[i]) || !std::isfinite(expectedSamples[i]) || std::fabs(actual[i] - expectedSamples[i]) > absTolerance) {
      std::ostringstream oss;
      oss << "sample_value_mismatch_at_" << i;
      return {false, oss.str()};
    }
  }
  return {true, "ok"};
}

// Compute Goertzel magnitude at a target frequency (Hz) for channel ch.
double GoertzelPower(const std::vector<float> &interleaved, int channels,
                     int ch, int sampleRateHz, double targetFreqHz) {
  const std::size_t frames = interleaved.size() / static_cast<std::size_t>(channels);
  if (frames == 0)
    return 0.0;
  const double omega = 2.0 * kPi * targetFreqHz / static_cast<double>(sampleRateHz);
  const double coeff = 2.0 * std::cos(omega);
  double q0 = 0.0, q1 = 0.0, q2 = 0.0;
  for (std::size_t f = 0; f < frames; ++f) {
    const double x =
        static_cast<double>(interleaved[f * static_cast<std::size_t>(channels) +
                                        static_cast<std::size_t>(ch)]);
    q0 = coeff * q1 - q2 + x;
    q2 = q1;
    q1 = q0;
  }
  return (q1 * q1 + q2 * q2 - q1 * q2 * coeff) /
         static_cast<double>(frames * frames);
}

std::vector<std::int16_t> MakeSineInt16(int rate, int channels,
                                        std::size_t frames, double freqL,
                                        double freqR, double ampL = 0.6,
                                        double ampR = 0.6) {
  std::vector<std::int16_t> out(frames * static_cast<std::size_t>(channels));
  for (std::size_t f = 0; f < frames; ++f) {
    const double t = static_cast<double>(f) / static_cast<double>(rate);
    const double sL = ampL * std::sin(2.0 * kPi * freqL * t);
    out[f * static_cast<std::size_t>(channels)] =
        static_cast<std::int16_t>(std::lround(sL * 32767.0));
    if (channels == 2) {
      const double sR = ampR * std::sin(2.0 * kPi * freqR * t);
      out[f * static_cast<std::size_t>(channels) + 1] =
          static_cast<std::int16_t>(std::lround(sR * 32767.0));
    }
  }
  return out;
}

std::vector<float> Int16ToFloat(const std::vector<std::int16_t> &src) {
  std::vector<float> out(src.size());
  for (std::size_t i = 0; i < src.size(); ++i) {
    out[i] = static_cast<float>(src[i]) / 32768.0f;
  }
  return out;
}

bool WaitForTapRecords(std::uint64_t minAttempts, int timeoutMs = 1500) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
  while (std::chrono::steady_clock::now() < deadline) {
    if (Kotonoha::PcmDiagnosticTap::SnapshotStats().totalAttempts >=
        minAttempts) {
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return Kotonoha::PcmDiagnosticTap::SnapshotStats().totalAttempts >=
         minAttempts;
}

struct BenchMetrics {
  double avgNsPerCall = 0.0;
  double p95NsPerCall = 0.0;
  double p99NsPerCall = 0.0;
  double totalMs = 0.0;
  std::uint64_t calls = 0;
};

BenchMetrics RunSingleStreamBench(bool activeTap, std::uint64_t iterations) {
  using Clock = std::chrono::steady_clock;
  constexpr std::size_t kChunk = 256; // 128 stereo frames
  std::vector<float> buf(kChunk, 0.25f);
  if (activeTap) {
    Kotonoha::PcmDiagnosticConfig cfg;
    cfg.maxRecords = 4096;
    cfg.maxSamples = 262144;
    Kotonoha::PcmDiagnosticTap::Enable(cfg);
  } else {
    Kotonoha::PcmDiagnosticTap::Disable();
  }

  // Measure in batches of 64 calls to stay above timer granularity while
  // accurately capturing p95/p99 latency per call.
  constexpr std::uint64_t kBatch = 64;
  const std::uint64_t batches = iterations / kBatch;
  std::vector<double> perCallNs;
  perCallNs.reserve(static_cast<std::size_t>(batches));

  const auto tAll0 = Clock::now();
  for (std::uint64_t b = 0; b < batches; ++b) {
    const auto t0 = Clock::now();
    for (std::uint64_t k = 0; k < kBatch; ++k) {
      if (Kotonoha::PcmDiagnosticTap::IsEnabled()) {
        Kotonoha::PcmDiagnosticTap::RecordFloat32(
            1001u, "bench_stream", 48000, 2, 1.0f, buf.data(), kChunk, true);
      }
    }
    const auto t1 = Clock::now();
    const double ns =
        std::chrono::duration<double, std::nano>(t1 - t0).count() /
        static_cast<double>(kBatch);
    perCallNs.push_back(ns);
  }
  const auto tAll1 = Clock::now();
  if (activeTap) {
    Kotonoha::PcmDiagnosticTap::Disable();
  }

  std::sort(perCallNs.begin(), perCallNs.end());
  BenchMetrics m;
  m.calls = batches * kBatch;
  m.totalMs = std::chrono::duration<double, std::milli>(tAll1 - tAll0).count();
  m.avgNsPerCall = (m.totalMs * 1.0e6) / static_cast<double>(m.calls);
  m.p95NsPerCall =
      perCallNs[static_cast<std::size_t>(0.95 * (perCallNs.size() - 1))];
  m.p99NsPerCall =
      perCallNs[static_cast<std::size_t>(0.99 * (perCallNs.size() - 1))];
  return m;
}

BenchMetrics RunMultiStreamBench(std::uint64_t perThreadIterations,
                                 int numThreads) {
  using Clock = std::chrono::steady_clock;
  Kotonoha::PcmDiagnosticConfig cfg;
  cfg.maxRecords = 8192;
  cfg.maxSamples = 262144;
  Kotonoha::PcmDiagnosticTap::Enable(cfg);

  const auto t0 = Clock::now();
  std::vector<std::thread> workers;
  for (int t = 0; t < numThreads; ++t) {
    workers.emplace_back([t, perThreadIterations]() {
      std::vector<float> buf(128, 0.1f * static_cast<float>(t + 1));
      const std::string label = "worker_" + std::to_string(t);
      for (std::uint64_t i = 0; i < perThreadIterations; ++i) {
        Kotonoha::PcmDiagnosticTap::RecordFloat32(
            static_cast<std::uint64_t>(2000 + t), label.c_str(), 48000, 2,
            0.75f, buf.data(), buf.size(), true);
      }
    });
  }
  for (auto &w : workers)
    w.join();
  const auto t1 = Clock::now();
  const auto stats = Kotonoha::PcmDiagnosticTap::SnapshotStats();
  Kotonoha::PcmDiagnosticTap::Disable();

  CHECK(stats.totalAttempts + stats.contentionDroppedAttempts ==
            perThreadIterations * static_cast<std::uint64_t>(numThreads),
        "Multi-stream concurrent benchmark must account for every attempt or contention drop");
  CHECK(stats.totalSucceeded == stats.totalAttempts,
        "Every recorded concurrent submission must succeed");
  CHECK(stats.contentionDroppedSamples ==
            stats.contentionDroppedAttempts * 128u,
        "Every contended producer attempt must account for its dropped samples");

  BenchMetrics m;
  m.calls = stats.totalAttempts + stats.contentionDroppedAttempts;
  m.totalMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
  m.avgNsPerCall = (m.totalMs * 1.0e6) / static_cast<double>(m.calls);
  m.p95NsPerCall = m.avgNsPerCall;
  m.p99NsPerCall = m.avgNsPerCall;
  return m;
}

} // namespace

int main(int argc, char **argv) {
  std::filesystem::path benchJsonOut;
  for (int i = 1; i < argc; ++i) {
    if (std::string(argv[i]) == "--bench-json" && i + 1 < argc) {
      benchJsonOut = argv[++i];
    }
  }

  try {
    CHECK(SDL_Init(SDL_INIT_AUDIO), "SDL_Init(SDL_INIT_AUDIO) must succeed");

    // Verify default runtime state is ALWAYS disabled (strict opt-in).
    CHECK(!Kotonoha::PcmDiagnosticTap::IsEnabled(),
          "PcmDiagnosticTap must be disabled by default at runtime");

    if (!Kotonoha::PcmDiagnosticTap::IsCompiledIn()) {
      // Default OFF build verification path: verify compile-out & benchmark OFF
      const auto offBench = RunSingleStreamBench(false, 64000);
      CHECK(Kotonoha::PcmDiagnosticTap::SnapshotStats().compiledIn == false,
            "Compiled-out build must report compiledIn=false");
      if (!benchJsonOut.empty()) {
        std::ofstream f(benchJsonOut, std::ios::binary | std::ios::trunc);
        f << "{\n  \"mode\": \"COMPILED_OFF\",\n"
          << "  \"calls\": " << offBench.calls << ",\n"
          << std::fixed << std::setprecision(2)
          << "  \"avg_ns_per_call\": " << offBench.avgNsPerCall << ",\n"
          << "  \"p95_ns_per_call\": " << offBench.p95NsPerCall << ",\n"
          << "  \"p99_ns_per_call\": " << offBench.p99NsPerCall << ",\n"
          << "  \"total_ms\": " << offBench.totalMs << "\n}\n";
      }
      SDL_Quit();
      std::cout << "[PASS] CrossDaysA6R21PcmAndSub17Tests (COMPILED_OFF mode): "
                << gChecksPassed << " checks passed.\n";
      return 0;
    }

    // =========================================================================
    // PART 1: Core Ring-Tap Properties (Ramp, Impulse, Silence, Stereo, Gain,
    //         Multi-Producer Concurrency, Monotonic Timestamps, JSON Summary)
    // =========================================================================
    {
      Kotonoha::PcmDiagnosticConfig cfg;
      cfg.maxRecords = 256;
      cfg.maxSamples = 65536;
      Kotonoha::PcmDiagnosticTap::Enable(cfg);
      CHECK(Kotonoha::PcmDiagnosticTap::IsEnabled(), "Tap enabled");

      // 1a. Deterministic ramp (Float32)
      std::vector<float> ramp(256);
      for (std::size_t i = 0; i < ramp.size(); ++i)
        ramp[i] = -1.0f + 2.0f * (static_cast<float>(i) / 255.0f);
      Kotonoha::PcmDiagnosticTap::RecordFloat32(101u, "ramp", 48000, 2, 1.0f,
                                                ramp.data(), ramp.size(), true);
      auto snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      auto cmp = ComparePcmSubmission(snap, 101u, 48000, 2, 1.0f, ramp, 1e-6f);
      CHECK(cmp.ok, "Deterministic Float32 ramp must match bit-for-bit");

      // 1b. Impulse response (delta at frame 17, stereo L=+1.0, R=0.0)
      Kotonoha::PcmDiagnosticTap::Reset();
      std::vector<float> impulse(128, 0.0f);
      impulse[17 * 2] = 1.0f;
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          102u, "impulse", 48000, 2, 0.5f, impulse.data(), impulse.size(), true);
      snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      cmp = ComparePcmSubmission(snap, 102u, 48000, 2, 0.5f, impulse, 1e-6f);
      CHECK(cmp.ok, "Impulse waveform + gain metadata must match exactly");

      // 1c. Silence (all zeros)
      Kotonoha::PcmDiagnosticTap::Reset();
      std::vector<float> silence(512, 0.0f);
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          103u, "silence", 48000, 2, 1.0f, silence.data(), silence.size(), true);
      snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      cmp = ComparePcmSubmission(snap, 103u, 48000, 2, 1.0f, silence, 1e-6f);
      CHECK(cmp.ok, "Silence submission must match exactly");

      // 1d. Stereo channel separation (L = +0.50, R = -0.25)
      Kotonoha::PcmDiagnosticTap::Reset();
      std::vector<float> stereo(200);
      for (std::size_t f = 0; f < 100; ++f) {
        stereo[f * 2] = 0.50f;
        stereo[f * 2 + 1] = -0.25f;
      }
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          104u, "stereo_sep", 48000, 2, 0.8f, stereo.data(), stereo.size(), true);
      snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      cmp = ComparePcmSubmission(snap, 104u, 48000, 2, 0.8f, stereo, 1e-6f);
      CHECK(cmp.ok, "Stereo L/R separation must match exactly");

      // Invalid captures must never manufacture silence or hide a NaN.
      Kotonoha::PcmDiagnosticTap::Reset();
      Kotonoha::PcmDiagnosticTap::RecordFloat32(105u, "null", 48000, 2, 1.0f, nullptr, 2, true);
      auto invalid = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      CHECK(invalid.stats.invalidInputAttempts==1 && invalid.samples.empty(),
            "Null source cannot fabricate PCM");
      Kotonoha::PcmDiagnosticTap::Reset();
      const float nanSamples[2]={std::numeric_limits<float>::quiet_NaN(),0.0f};
      Kotonoha::PcmDiagnosticTap::RecordFloat32(106u,"nan",48000,2,1.0f,nanSamples,2,true);
      invalid = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      CHECK(invalid.stats.invalidInputAttempts == 1 && invalid.samples.empty(),
            "Non-finite source PCM must be rejected without fabricating samples");
      CHECK(!ComparePcmSubmission(invalid, 106u, 48000, 2, 1.0f,
                                  {0.0f, 0.0f}).ok,
            "NaN must fail comparator");

      Kotonoha::PcmDiagnosticTap::Reset();
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          107u, "nan_gain", 48000, 2,
          std::numeric_limits<float>::quiet_NaN(), ramp.data(), ramp.size(),
          true);
      invalid = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      CHECK(invalid.stats.invalidInputAttempts == 1 && invalid.samples.empty(),
            "Non-finite gain metadata must reject the PCM capture");

      Kotonoha::PcmDiagnosticTap::Reset();
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          108u, "bad_rate", 0, 2, 1.0f, ramp.data(), ramp.size(), true);
      invalid = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      CHECK(invalid.stats.invalidInputAttempts == 1 && invalid.samples.empty(),
            "Invalid sample-rate metadata must reject the PCM capture");

      if constexpr (sizeof(std::size_t) > sizeof(std::uint32_t)) {
        Kotonoha::PcmDiagnosticTap::Reset();
        const auto oversizedCount =
            static_cast<std::size_t>(
                std::numeric_limits<std::uint32_t>::max()) +
            std::size_t{1};
        Kotonoha::PcmDiagnosticTap::RecordFloat32(
            109u, "oversized_count", 48000, 2, 1.0f, ramp.data(),
            oversizedCount, true);
        invalid = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
        CHECK(invalid.stats.invalidInputAttempts == 1 &&
                  invalid.samples.empty() && !invalid.records.empty() &&
                  invalid.records.front().sampleCount ==
                      std::numeric_limits<std::uint32_t>::max(),
              "Oversized sample counts must fail safely without reading past input");
      }

      CHECK(ComparePcmSubmission(snap, 104u, 48000, 2, 0.8f, stereo,
                                 std::numeric_limits<float>::quiet_NaN()).reason ==
                "invalid_tolerance",
            "NaN comparator tolerance must fail closed");

      // Public configuration cannot exceed the hard storage ceilings.
      Kotonoha::PcmDiagnosticConfig oversized;
      oversized.maxRecords = std::numeric_limits<std::size_t>::max();
      oversized.maxSamples = std::numeric_limits<std::size_t>::max();
      Kotonoha::PcmDiagnosticTap::Enable(oversized);
      const auto bounded = Kotonoha::PcmDiagnosticTap::SnapshotStats();
      CHECK(bounded.recordCapacity == 8192 &&
                bounded.sampleCapacity == 1048576,
            "Requested capacities must clamp to hard bounded limits");
      Kotonoha::PcmDiagnosticTap::Reset();

      // 1e. JSON summary export on control thread
      const auto tmpJson = std::filesystem::temp_directory_path() /
                           "kotonoha_a6r21_pcm_summary_test.json";
      CHECK(Kotonoha::PcmDiagnosticTap::WriteSummaryJson(tmpJson, snap),
            "WriteSummaryJson must succeed on control thread");
      CHECK(std::filesystem::exists(tmpJson) &&
                std::filesystem::file_size(tmpJson) > 100,
            "Summary JSON file must be non-empty");
      std::error_code ec;
      std::filesystem::remove(tmpJson, ec);
    }

    // =========================================================================
    // PART 2: Real Kotonoha::PcmPlayer -> SDL_PutAudioStreamData Pre-Mix Capture
    //         Partial evidence only; not all 18 original contracts are established.
    // =========================================================================
    // SUB-17 18 contracts exercised via real PcmPlayer + AudioMixer + SDL3:
    //  (1) DirectSound/Audio stream open & spec (22050/44100/48000, mono/stereo)
    //  (2) Buffer write / pre-mix PCM submission (ramp & distinct frequencies)
    //  (3) Stereo L/R channel separation (440 Hz Left vs 880 Hz Right)
    //  (4) Frequency integrity (Goertzel 440 Hz / 880 Hz / 1320 Hz peaks)
    //  (5) Gain / volume attenuation metadata (0.0, 0.5, 1.0)
    //  (6) Channel mute/volume live update via AudioMixer
    //  (7) Loop wraparound continuity (loop=true, loopStart=256)
    //  (8) Seek / startFrame offset accuracy
    //  (9) Pause & Resume state preservation (no corruption)
    // (10) Stop & immediate stream teardown
    // (11) EOF flush & non-loop termination
    // (12) Live frequency ratio (SetRate 1x -> 2x)
    // (13) Multi-stream concurrent mixing (BGM + Voice + SE1 + SE2 = 4 streams)
    // (14) Silence buffer handling (zero energy, zero NaN)
    // (15) Impulse preservation through Int16 -> Float32 normalization
    // (16) Multi-producer thread safety under 4 concurrent threads
    // (17) Bounded ring overflow & dropped-sample accounting
    // (18) Attempted vs failed submission error accounting
    {
      Kotonoha::AudioMixer mixer;
      auto bgmCh = mixer.channel("BGM");
      auto voiceCh = mixer.channel("Voice");
      auto seCh = mixer.channel("SE");

      // Contract Group A: Real PcmPlayer stereo 440Hz(L)/880Hz(R) + Goertzel check
      Kotonoha::PcmDiagnosticConfig cfg;
      cfg.maxRecords = 4096;
      cfg.maxSamples = 524288;
      Kotonoha::PcmDiagnosticTap::Enable(cfg);

      constexpr int kRate = 48000;
      constexpr std::size_t kFrames = 4800; // 100 ms
      auto sineSamples = MakeSineInt16(kRate, 2, kFrames, 440.0, 880.0, 0.6, 0.5);

      Kotonoha::PcmPlayer player;
      Kotonoha::PcmPlayer::Clip clip;
      clip.samples = sineSamples;
      clip.channels = 2;
      clip.rate = kRate;
      clip.loop = false;
      clip.gain = 0.75f;
      CHECK(player.Play(bgmCh, clip), "Real PcmPlayer::Play must succeed");
      CHECK(WaitForTapRecords(1, 1500),
            "SDL audio callback must feed PcmDiagnosticTap pre-mix samples");
      std::this_thread::sleep_for(std::chrono::milliseconds(60));
      player.SetPaused(true);
      const auto posPaused = player.Position();
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      player.SetPaused(false);
      player.SetRate(96000); // 2x live rate shift
      CHECK(player.Rate() == 96000, "PcmPlayer::SetRate live update");
      std::this_thread::sleep_for(std::chrono::milliseconds(60));
      player.Stop();
      CHECK(!player.Active(), "PcmPlayer::Stop clears active stream");
      CHECK(posPaused >= 0.0, "Pause position non-negative");

      auto snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      CHECK(snap.stats.totalAttempts >= 1 && snap.stats.totalSucceeded >= 1,
            "Real PcmPlayer submitted pre-mix PCM records");
      CHECK(snap.stats.totalFailed == 0,
            "Real PcmPlayer submissions had zero failures");

      // Reassemble captured pre-mix samples from PcmPlayer stream and verify
      // exact prefix match against sineSamples + Goertzel spectral separation!
      std::vector<float> captured;
      for (const auto &r : snap.records) {
        CHECK(r.sourceFormat == Kotonoha::PcmSourceFormat::Int16,
              "PcmPlayer submissions tagged as Int16");
        CHECK(r.sampleRateHz == kRate && r.channels == 2,
              "PcmPlayer sampleRate & channels match clip");
        CHECK(std::fabs(r.gain - 0.75f) < 1e-4f,
              "PcmPlayer gain metadata captured accurately");
        std::vector<float> chunk;
        if (Kotonoha::PcmDiagnosticTap::ExtractRecordSamples(snap, r, chunk)) {
          captured.insert(captured.end(), chunk.begin(), chunk.end());
        }
      }
      CHECK(captured.size() >= 1024,
            "Captured sufficient real pre-mix PCM samples for spectral check");
      const auto expectedF = Int16ToFloat(sineSamples);
      const std::size_t cmpLen = std::min(captured.size(), expectedF.size());
      for (std::size_t i = 0; i < cmpLen; ++i) {
        CHECK(std::fabs(captured[i] - expectedF[i]) < 1.0e-5f,
              "Captured real PcmPlayer pre-mix PCM matches source clip exactly");
      }
      const double pL440 = GoertzelPower(captured, 2, 0, kRate, 440.0);
      const double pL880 = GoertzelPower(captured, 2, 0, kRate, 880.0);
      const double pR880 = GoertzelPower(captured, 2, 1, kRate, 880.0);
      const double pR440 = GoertzelPower(captured, 2, 1, kRate, 440.0);
      CHECK(pL440 > pL880 * 5.0,
            "Left channel dominant frequency is 440 Hz (not 880 Hz)");
      CHECK(pR880 > pR440 * 5.0,
            "Right channel dominant frequency is 880 Hz (not 440 Hz)");

      // Contract Group B: Loop wraparound + startFrame seek + Multi-Stream (BGM + Voice + SE)
      Kotonoha::PcmDiagnosticTap::Reset();
      Kotonoha::PcmPlayer pBgm, pVoice, pSe;
      Kotonoha::PcmPlayer::Clip cBgm;
      cBgm.samples = MakeSineInt16(22050, 1, 1024, 440.0, 440.0, 0.5, 0.5);
      cBgm.channels = 1;
      cBgm.rate = 22050;
      cBgm.loop = true;
      cBgm.loopStart = 256;
      cBgm.startFrame = 128;
      cBgm.gain = 0.5f;

      Kotonoha::PcmPlayer::Clip cVoice;
      cVoice.samples = MakeSineInt16(22050, 1, 2048, 880.0, 880.0, 0.7, 0.7);
      cVoice.channels = 1;
      cVoice.rate = 22050;
      cVoice.loop = false;
      cVoice.gain = 1.0f;

      Kotonoha::PcmPlayer::Clip cSe;
      cSe.samples = MakeSineInt16(44100, 2, 2048, 1320.0, 660.0, 0.4, 0.4);
      cSe.channels = 2;
      cSe.rate = 44100;
      cSe.loop = false;
      cSe.gain = 0.8f;

      CHECK(pBgm.Play(bgmCh, cBgm), "Multi-stream BGM start");
      CHECK(pVoice.Play(voiceCh, cVoice), "Multi-stream Voice start");
      CHECK(pSe.Play(seCh, cSe), "Multi-stream SE start");
      CHECK(WaitForTapRecords(3, 1500),
            "Multi-stream BGM+Voice+SE all feed PcmDiagnosticTap");
      std::this_thread::sleep_for(std::chrono::milliseconds(80));
      pBgm.Stop();
      pVoice.Stop();
      pSe.Stop();

      snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      std::vector<std::uint64_t> uniqueStreams;
      for (const auto &r : snap.records) {
        if (std::find(uniqueStreams.begin(), uniqueStreams.end(), r.streamId) ==
            uniqueStreams.end()) {
          uniqueStreams.push_back(r.streamId);
        }
      }
      CHECK(uniqueStreams.size() >= 2,
            "Distinct streamIds captured across concurrent PcmPlayer voices");
      CHECK(snap.stats.totalFailed == 0,
            "Zero submission failures across concurrent voices");
    }

    // Drain offsets are absolute within one capture session. Old records
    // must never extract unrelated samples from a later drained snapshot.
    {
      using Tap = Kotonoha::PcmDiagnosticTap;
      Tap::Enable({4, 8});
      const float a[] = {0.1f, -0.1f, 0.2f, -0.2f};
      const float b[] = {0.3f, -0.3f, 0.4f, -0.4f};
      Tap::RecordFloat32(1, "drain", 48000, 2, 1.0f, a, 4, true);
      const auto first = Tap::CaptureSnapshot(true);
      Tap::RecordFloat32(1, "drain", 48000, 2, 1.0f, b, 4, true);
      const auto second = Tap::CaptureSnapshot(true);
      CHECK(first.records.size() == 1 && second.records.size() == 1,
            "Drained snapshots preserve each submission");
      CHECK(second.oldestRetainedSampleOffset == 4 &&
                second.records[0].cumulativeSampleStart == 4 &&
                second.records[0].sequenceNumber == first.records[0].sequenceNumber + 1,
            "Drain must retain monotonic absolute offsets and sequence numbers");
      std::vector<float> chunk;
      CHECK(!Tap::ExtractRecordSamples(second, first.records[0], chunk),
            "Prior drained record cannot alias a newer buffer");
      CHECK(Tap::ExtractRecordSamples(second, second.records[0], chunk) &&
                chunk == std::vector<float>(b, b + 4),
            "Second drain reconstructs exact source PCM");
      Tap::Disable();
    }

    // Actual Cross Days production decoder path: synthetic stereo WAV -> FFmpeg
    // MediaPlayer -> SDL_PutAudioStreamData. This is not a retail PCM oracle.
    {
      const auto pcm = MakeSineInt16(48000, 2, 4800, 440.0, 880.0, 0.6, 0.4);
      const auto dir = std::filesystem::temp_directory_path() /
          ("kotonoha-pcm-r21-" + std::to_string(SDL_GetTicksNS()) +
           "-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
      CHECK(std::filesystem::create_directory(dir), "Unique synthetic PCM fixture directory");
      struct Cleanup {
        std::filesystem::path dir;
        ~Cleanup() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
      } cleanup{dir};
      const auto wav = dir / "stereo.wav";
      {
        std::ofstream f(wav, std::ios::binary);
        auto u16 = [&](std::uint16_t v) {
          f.put(static_cast<char>(v & 255)); f.put(static_cast<char>(v >> 8));
        };
        auto u32 = [&](std::uint32_t v) { u16(v & 65535); u16(v >> 16); };
        f.write("RIFF",4); u32(36u + static_cast<std::uint32_t>(pcm.size()*2));
        f.write("WAVEfmt ",8); u32(16); u16(1); u16(2); u32(48000);
        u32(192000); u16(4); u16(16); f.write("data",4);
        u32(static_cast<std::uint32_t>(pcm.size()*2));
        for (auto v : pcm) u16(static_cast<std::uint16_t>(v));
        CHECK(f.good(), "Synthetic WAV written");
      }
      auto surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>(
          SDL_CreateSurface(16, 16, SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
      CHECK(surface != nullptr, "Synthetic surface");
      auto renderer = std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)>(
          SDL_CreateSoftwareRenderer(surface.get()), SDL_DestroyRenderer);
      CHECK(renderer != nullptr, "Synthetic renderer");
      Kotonoha::PcmDiagnosticTap::Enable({4096, 262144});
      Kotonoha::AudioMixer mixer;
      Kotonoha::MediaPlayer media(mixer);
      media.open(wav.string(), true, "r21_decoder_test");
      media.setPaused(false);
      media.update(*renderer, 0.0);
      for (int n=0; n<20 && Kotonoha::PcmDiagnosticTap::SnapshotStats().totalAttempts==0; ++n) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        media.update(*renderer, 0.0);
      }
      CHECK(media.isOpen(), "MediaPlayer opened real synthetic audio");
      media.stop();
      Kotonoha::PcmDiagnosticTap::Disable();
      const auto snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      CHECK(snap.stats.totalAttempts>0 && snap.stats.totalFailed==0 &&
            snap.stats.contentionDroppedAttempts==0 &&
            snap.stats.contentionDroppedSamples==0 &&
            snap.stats.invalidInputAttempts==0 &&
            snap.stats.totalSamplesDropped==0,
            "Real MediaPlayer PCM capture has no diagnostic loss or invalid input");
      CHECK(!snap.records.empty(), "MediaPlayer records present");
      for (const auto &r : snap.records)
        CHECK(r.sourceFormat==Kotonoha::PcmSourceFormat::Float32 &&
              r.sampleRateHz==48000 && r.channels==2, "Actual decoder output format");
      const auto cmp=ComparePcmSubmission(snap,snap.records.front().streamId,
          48000,2,1.0f,Int16ToFloat(pcm),1e-5f);
      if (!cmp.ok) throw std::runtime_error("MediaPlayer waveform mismatch: " + cmp.reason);
      CHECK(cmp.ok, "Actual FFmpeg -> MediaPlayer -> SDL waveform matches source");

      // Reopening the same MediaPlayer must create a new identity, even if
      // SDL reuses the same allocation. Capture enable/reset does not recycle it.
      Kotonoha::PcmDiagnosticTap::Enable({4096, 262144});
      mixer.setMasterVolume(0.5f);
      auto mediaChannel = mixer.channel("r21_decoder_test");
      mediaChannel->setUserVolume(0.5f);
      mediaChannel->setVolume(0.5f);
      media.open(wav.string(), true, "r21_decoder_test");
      CHECK(std::fabs(media.audioGain() - 0.125f) < 1.0e-5f,
            "MediaPlayer reports actual master × user × channel stream gain");
      media.setPaused(false);
      for (int n = 0; n < 20 &&
           Kotonoha::PcmDiagnosticTap::SnapshotStats().totalAttempts == 0; ++n) {
        media.update(*renderer, 0.0);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      media.stop();
      Kotonoha::PcmDiagnosticTap::Disable();
      const auto reopened = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      CHECK(!reopened.records.empty() &&
            reopened.records.front().streamId != snap.records.front().streamId,
            "Reopened MediaPlayer stream must receive a distinct diagnostic ID");
      CHECK(reopened.stats.totalFailed == 0 &&
                reopened.stats.contentionDroppedAttempts == 0 &&
                reopened.stats.contentionDroppedSamples == 0 &&
                reopened.stats.invalidInputAttempts == 0 &&
                reopened.stats.totalSamplesDropped == 0,
            "Reopened MediaPlayer capture remains complete and valid");
      CHECK(ComparePcmSubmission(reopened, reopened.records.front().streamId,
                48000, 2, 0.125f, Int16ToFloat(pcm), 1e-5f).ok,
            "Reopened decoder preserves PCM while capturing composed mixer gain");
    }

    // Real PCM callback: live source/channel/master gain and mute must be
    // observed, but pre-mix samples must never be multiplied by the gain.
    {
      using Tap = Kotonoha::PcmDiagnosticTap;
      Kotonoha::AudioMixer mixer;
      auto ch = mixer.channel("r22-dynamic");
      Kotonoha::PcmPlayer player;
      Kotonoha::PcmPlayer::Clip clip;
      clip.rate = 48000;
      clip.channels = 2;
      clip.loop = true;
      clip.gain = 0.8f;
      for (int n = 0; n < 2048; ++n) {
        clip.samples.push_back(8192);
        clip.samples.push_back(-4096);
      }
      Tap::Enable({4096, 262144});
      CHECK(player.Play(ch, clip), "Dynamic PCM stream opens");
      CHECK(WaitForTapRecords(1), "Initial PCM callback");
      player.SetPaused(true);
      auto phase = Tap::CaptureSnapshot(true);
      CHECK(!phase.records.empty(), "Initial phase captured");
      const auto id = phase.records.front().streamId;
      std::uint64_t lastOffset = 0;
      const auto verifyPhase = [&](const Kotonoha::PcmDiagnosticSnapshot &s,
                                   std::uint64_t expectedId, float gain) {
        CHECK(!s.records.empty() && s.stats.totalFailed == 0,
              "Real PCM gain phase captured without submit failure");
        CHECK(s.oldestRetainedSampleOffset >= lastOffset,
              "Phase offsets monotonically increase");
        lastOffset = s.oldestRetainedSampleOffset + s.samples.size();
        for (const auto &r : s.records) {
          CHECK(r.streamId == expectedId && std::abs(r.gain - gain) < 1e-5f,
                "Actual stream gain/identity recorded in callback");
          std::vector<float> samples;
          CHECK(Tap::ExtractRecordSamples(s, r, samples), "Phase samples extract");
          CHECK(samples.size() % 2 == 0, "Phase remains stereo aligned");
          for (std::size_t i = 0; i < samples.size(); i += 2) {
            CHECK(samples[i] == 0.25f && samples[i+1] == -0.125f,
                  "Mixer gain must not change pre-mix source waveform");
          }
        }
      };
      verifyPhase(phase, id, 0.8f);
      const auto nextPhase = [&](float gain) {
        const auto attempts = Tap::SnapshotStats().totalAttempts;
        player.SetPaused(false);
        CHECK(WaitForTapRecords(attempts + 1), "Next PCM callback after gain change");
        player.SetPaused(true);
        verifyPhase(Tap::CaptureSnapshot(true), id, gain);
      };
      player.SetGain(0.4f);
      ch->setVolume(0.5f);
      mixer.setMasterVolume(0.5f);
      nextPhase(0.1f);
      ch->setMuted(true);
      nextPhase(0.0f);
      ch->setMuted(false);
      nextPhase(0.1f);
      player.Stop();
      const auto attempts = Tap::SnapshotStats().totalAttempts;
      CHECK(player.Play(ch, clip), "Same PCM player reopens");
      CHECK(WaitForTapRecords(attempts + 1), "Reopened PCM callback");
      player.Stop();
      phase = Tap::CaptureSnapshot(true);
      CHECK(!phase.records.empty() && phase.records.front().streamId != id,
            "PcmPlayer reopening must use a distinct stream identity");
      verifyPhase(phase, phase.records.front().streamId, 0.2f);
      Tap::Disable();
      std::cout << "[PASS] PCM drain, real gain/mute and stream lifetime\n";
    }

    // =========================================================================
    // PART 3: MANDATORY PCM NEGATIVE CONTROLS (ALL 8 MUST FAIL COMPARATOR!)
    // =========================================================================
    {
      Kotonoha::PcmDiagnosticConfig cfg;
      cfg.maxRecords = 64;
      cfg.maxSamples = 4096;
      Kotonoha::PcmDiagnosticTap::Enable(cfg);

      std::vector<float> ref(64);
      for (std::size_t i = 0; i < ref.size(); ++i) {
        ref[i] = (i % 2 == 0) ? (0.1f + 0.01f * static_cast<float>(i))
                              : (-0.2f - 0.01f * static_cast<float>(i));
      }

      // NEG-1: Dropped sample (63 submitted instead of 64)
      Kotonoha::PcmDiagnosticTap::Reset();
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          501u, "neg_drop", 48000, 2, 1.0f, ref.data(), ref.size() - 1, true);
      auto snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      auto res = ComparePcmSubmission(snap, 501u, 48000, 2, 1.0f, ref);
      CHECK(!res.ok && res.reason == "sample_count_mismatch",
            "PCM-NEG-1 (dropped sample) MUST fail comparator");

      // NEG-2: Duplicated sample (65 submitted instead of 64)
      Kotonoha::PcmDiagnosticTap::Reset();
      std::vector<float> dup = ref;
      dup.push_back(ref.back());
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          502u, "neg_dup", 48000, 2, 1.0f, dup.data(), dup.size(), true);
      snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      res = ComparePcmSubmission(snap, 502u, 48000, 2, 1.0f, ref);
      CHECK(!res.ok && res.reason == "sample_count_mismatch",
            "PCM-NEG-2 (duplicated sample) MUST fail comparator");

      // NEG-3: Reordered chunks (second half submitted before first half)
      Kotonoha::PcmDiagnosticTap::Reset();
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          503u, "neg_reorder", 48000, 2, 1.0f, ref.data() + 32, 32, true);
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          503u, "neg_reorder", 48000, 2, 1.0f, ref.data(), 32, true);
      snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      res = ComparePcmSubmission(snap, 503u, 48000, 2, 1.0f, ref);
      CHECK(!res.ok && res.reason.rfind("sample_value_mismatch", 0) == 0,
            "PCM-NEG-3 (reordered chunks) MUST fail comparator");

      // NEG-4: Wrong channel (L/R stereo swapped)
      Kotonoha::PcmDiagnosticTap::Reset();
      std::vector<float> swapped = ref;
      for (std::size_t i = 0; i + 1 < swapped.size(); i += 2) {
        std::swap(swapped[i], swapped[i + 1]);
      }
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          504u, "neg_chswap", 48000, 2, 1.0f, swapped.data(), swapped.size(),
          true);
      snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      res = ComparePcmSubmission(snap, 504u, 48000, 2, 1.0f, ref);
      CHECK(!res.ok && res.reason.rfind("sample_value_mismatch", 0) == 0,
            "PCM-NEG-4 (wrong channel / L-R swap) MUST fail comparator");

      // NEG-5: Wrong gain (0.50 submitted vs 1.00 expected)
      Kotonoha::PcmDiagnosticTap::Reset();
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          505u, "neg_gain", 48000, 2, 0.50f, ref.data(), ref.size(), true);
      snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      res = ComparePcmSubmission(snap, 505u, 48000, 2, 1.0f, ref);
      CHECK(!res.ok && res.reason == "gain_mismatch",
            "PCM-NEG-5 (wrong gain) MUST fail comparator");

      // NEG-6: Ring overflow / dropped samples (tiny 32-sample ring < 64)
      Kotonoha::PcmDiagnosticConfig tinyCfg;
      tinyCfg.maxRecords = 8;
      tinyCfg.maxSamples = 32;
      Kotonoha::PcmDiagnosticTap::Enable(tinyCfg);
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          506u, "neg_overflow", 48000, 2, 1.0f, ref.data(), ref.size(), true);
      snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      CHECK(snap.stats.sampleOverflowCount >= 1 &&
                snap.stats.totalSamplesDropped >= 32,
            "Overflow counters must record ring truncation");
      res = ComparePcmSubmission(snap, 506u, 48000, 2, 1.0f, ref);
      CHECK(!res.ok && res.reason == "ring_overflow_or_dropped_samples",
            "PCM-NEG-6 (ring overflow) MUST fail comparator");

      // NEG-7: Stream ID mismatch (submitted as 999, expected 507)
      Kotonoha::PcmDiagnosticTap::Enable(cfg);
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          999u, "neg_streamid", 48000, 2, 1.0f, ref.data(), ref.size(), true);
      snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      res = ComparePcmSubmission(snap, 507u, 48000, 2, 1.0f, ref);
      CHECK(!res.ok && res.reason == "stream_id_mismatch",
            "PCM-NEG-7 (stream ID mismatch) MUST fail comparator");

      // NEG-8: Failed SDL_PutAudioStreamData submission (succeeded=false)
      Kotonoha::PcmDiagnosticTap::Reset();
      Kotonoha::PcmDiagnosticTap::RecordFloat32(
          508u, "neg_failed", 48000, 2, 1.0f, ref.data(), ref.size(), false);
      snap = Kotonoha::PcmDiagnosticTap::CaptureSnapshot(false);
      CHECK(snap.stats.totalAttempts == 1 && snap.stats.totalFailed == 1 &&
                snap.stats.totalSucceeded == 0,
            "Failed submission counters must distinguish attempts vs failures");
      res = ComparePcmSubmission(snap, 508u, 48000, 2, 1.0f, ref);
      CHECK(!res.ok && res.reason == "failed_submission_detected",
            "PCM-NEG-8 (failed submission) MUST fail comparator");
    }

    // =========================================================================
    // PART 4: REAL MEASURED PERFORMANCE BENCHMARK (COMPILED_DISABLED vs ACTIVE
    //         1-Stream & 4-Stream Multi-Producer)
    // =========================================================================
    const auto bDisabled = RunSingleStreamBench(false, 64000);
    const auto bActive1 = RunSingleStreamBench(true, 64000);
    const auto bActive4 = RunMultiStreamBench(16000, 4);

    // Ensure disabled fast-path is ultra-cheap (< 500 ns/call even on noisy VM)
    CHECK(bDisabled.avgNsPerCall < 500.0,
          "Disabled fast-path overhead must be negligible (< 500 ns/call)");
    // Ensure active capture is bounded real-time safe (< 50 us/call)
    CHECK(bActive1.avgNsPerCall < 50000.0,
          "Active 1-stream capture must be bounded (< 50 us/call)");

    if (!benchJsonOut.empty()) {
      std::ofstream f(benchJsonOut, std::ios::binary | std::ios::trunc);
      f << std::fixed << std::setprecision(2) << "{\n"
        << "  \"compiled_in\": true,\n"
        << "  \"disabled_1stream\": {\n"
        << "    \"calls\": " << bDisabled.calls << ",\n"
        << "    \"avg_ns_per_call\": " << bDisabled.avgNsPerCall << ",\n"
        << "    \"p95_ns_per_call\": " << bDisabled.p95NsPerCall << ",\n"
        << "    \"p99_ns_per_call\": " << bDisabled.p99NsPerCall << ",\n"
        << "    \"total_ms\": " << bDisabled.totalMs << "\n"
        << "  },\n"
        << "  \"active_1stream\": {\n"
        << "    \"calls\": " << bActive1.calls << ",\n"
        << "    \"avg_ns_per_call\": " << bActive1.avgNsPerCall << ",\n"
        << "    \"p95_ns_per_call\": " << bActive1.p95NsPerCall << ",\n"
        << "    \"p99_ns_per_call\": " << bActive1.p99NsPerCall << ",\n"
        << "    \"total_ms\": " << bActive1.totalMs << "\n"
        << "  },\n"
        << "  \"active_4stream_concurrent\": {\n"
        << "    \"calls\": " << bActive4.calls << ",\n"
        << "    \"avg_ns_per_call\": " << bActive4.avgNsPerCall << ",\n"
        << "    \"total_ms\": " << bActive4.totalMs << "\n"
        << "  }\n"
        << "}\n";
    }

    Kotonoha::PcmDiagnosticTap::Disable();
    SDL_Quit();

    std::cout << "[PASS] CrossDaysA6R21PcmAndSub17Tests: " << gChecksPassed
              << " checks passed (8/8 PCM negative controls rejected, "
              << "disabled=" << std::fixed << std::setprecision(1)
              << bDisabled.avgNsPerCall << "ns/call, active_1s="
              << bActive1.avgNsPerCall << "ns/call, active_4s="
              << bActive4.avgNsPerCall << "ns/call).\n";
    return 0;
  } catch (const std::exception &ex) {
    Kotonoha::PcmDiagnosticTap::Disable();
    SDL_Quit();
    std::cerr << ex.what() << "\n";
    return 1;
  }
}
