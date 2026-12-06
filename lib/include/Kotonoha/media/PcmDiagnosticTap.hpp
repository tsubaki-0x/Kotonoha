#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace Kotonoha {

enum class PcmSourceFormat : std::uint8_t {
  Float32 = 0,
  Int16 = 1,
};

struct PcmDiagnosticConfig {
  // Maximum submission metadata entries retained in the bounded ring.
  std::size_t maxRecords = 4096;
  // Maximum normalized float32 interleaved samples retained in the bounded ring.
  // Default: 262,144 floats (~1 MiB, ~2.73 s of 48 kHz stereo).
  std::size_t maxSamples = 262144;
};

struct PcmSubmissionRecord {
  std::uint64_t sequenceNumber = 0;
  std::uint64_t timestampNs = 0;
  std::uint64_t streamId = 0;
  char streamLabel[64] = {};
  PcmSourceFormat sourceFormat = PcmSourceFormat::Float32;
  int sampleRateHz = 0;
  int channels = 0;
  std::uint32_t frameCount = 0;
  std::uint32_t sampleCount = 0;
  std::uint32_t capturedSampleCount = 0;
  std::uint64_t cumulativeSampleStart = 0;
  float gain = 1.0f;
  bool attempted = false;
  bool succeeded = false;
};

struct PcmDiagnosticStats {
  bool compiledIn = false;
  bool enabled = false;
  std::uint64_t totalAttempts = 0;
  std::uint64_t totalSucceeded = 0;
  std::uint64_t totalFailed = 0;
  std::uint64_t totalSamplesSubmitted = 0;
  std::uint64_t totalSamplesCaptured = 0;
  std::uint64_t totalSamplesDropped = 0;
  // Attempts discarded rather than blocking an audio producer.
  std::uint64_t contentionDroppedAttempts = 0;
  std::uint64_t contentionDroppedSamples = 0;
  std::uint64_t invalidInputAttempts = 0;
  std::uint64_t recordOverflowCount = 0;
  std::uint64_t sampleOverflowCount = 0;
  std::uint64_t recordCapacity = 0;
  std::uint64_t sampleCapacity = 0;
};

struct PcmDiagnosticSnapshot {
  PcmDiagnosticStats stats;
  std::vector<PcmSubmissionRecord> records;
  // Flat contiguous copy of retained float32 samples in chronological order.
  // The first retained sample corresponds to oldestRetainedSampleOffset.
  std::uint64_t oldestRetainedSampleOffset = 0;
  std::vector<float> samples;
};

// Generic, opt-in, DEV-only pre-mix PCM diagnostic ring-tap.
//
// Captures pre-mix PCM buffers submitted to SDL audio streams
// (SDL_PutAudioStreamData) without performing heap allocations, blocking
// mutex waits, or file I/O on producer / audio callback threads.
//
// Multi-producer safe: concurrent calls from multiple audio players or
// SDL audio callbacks try-acquire pre-allocated bounded ring storage once.
// Contended submissions are counted separately and never wait.
// Enable/Reset and final snapshots should be called with producers quiesced.
//
// Compile-time isolated behind KOTONOHA_ENABLE_PCM_DIAGNOSTICS (default OFF)
// and forcibly compiled out when KOTONOHA_DISTRIBUTION_BUILD is defined.
class PcmDiagnosticTap {
public:
  static constexpr bool IsCompiledIn() noexcept {
#if defined(KOTONOHA_ENABLE_PCM_DIAGNOSTICS) &&                                \
    !defined(KOTONOHA_DISTRIBUTION_BUILD)
    return true;
#else
    return false;
#endif
  }

  // Fast atomic check for producer hot paths. Always false when compiled out.
#if defined(KOTONOHA_ENABLE_PCM_DIAGNOSTICS) &&                                \
    !defined(KOTONOHA_DISTRIBUTION_BUILD)
  static bool IsEnabled() noexcept;
#else
  static constexpr bool IsEnabled() noexcept { return false; }
#endif

#if defined(KOTONOHA_ENABLE_PCM_DIAGNOSTICS) &&                                \
    !defined(KOTONOHA_DISTRIBUTION_BUILD)
  // Allocate once per opened stream, even if capture is currently disabled.
  // Never identify a stream by a recyclable SDL pointer or reset this counter
  // when draining the diagnostic ring.
  static std::uint64_t AllocateStreamId() noexcept;

  // Configure and enable capture. Allocates bounded ring buffers on the caller
  // (control/main) thread BEFORE audio producers write into them.
  static void Enable(const PcmDiagnosticConfig &config = {});

  // Disable capture. Retained samples remain readable until Reset() or next
  // Enable().
  static void Disable() noexcept;

  // Clear counters and retained ring contents without reallocating.
  static void Reset() noexcept;

  // Record a pre-mix Float32 submission immediately around
  // SDL_PutAudioStreamData. Real-time safe: zero heap allocations, zero file
  // I/O.
  static void RecordFloat32(std::uint64_t streamId, const char *streamLabel,
                            int sampleRateHz, int channels, float gain,
                            const float *interleavedSamples,
                            std::size_t sampleCount, bool succeeded) noexcept;

  // Record a pre-mix Int16 submission immediately around
  // SDL_PutAudioStreamData (converted inline to normalized [-1, 1] float32 in
  // the pre-allocated ring). Real-time safe: zero heap allocations, zero file
  // I/O.
  static void RecordInt16(std::uint64_t streamId, const char *streamLabel,
                          int sampleRateHz, int channels, float gain,
                          const std::int16_t *interleavedSamples,
                          std::size_t sampleCount, bool succeeded) noexcept;

  // Copy statistics only (control/test thread).
  static PcmDiagnosticStats SnapshotStats() noexcept;

  // Copy chronological records and retained samples (control/test thread).
  // Draining retains monotonically increasing captured-sample offsets and
  // sequence numbers until explicit Reset/Enable.
  static PcmDiagnosticSnapshot CaptureSnapshot(bool clearAfterCapture = false);

  // Extract the retained float32 samples belonging to a specific record inside
  // a snapshot. Returns false if those samples were already evicted by ring
  // wraparound or not captured.
  static bool ExtractRecordSamples(const PcmDiagnosticSnapshot &snapshot,
                                   const PcmSubmissionRecord &record,
                                   std::vector<float> &outSamples);

  // Write a structured JSON summary (metadata + stats + per-stream summary) on
  // the control/test thread. Never call from an audio callback thread.
  static bool WriteSummaryJson(const std::filesystem::path &outputPath,
                               const PcmDiagnosticSnapshot &snapshot);
#else
  static constexpr std::uint64_t AllocateStreamId() noexcept { return 0; }
  static void Enable(const PcmDiagnosticConfig & = {}) noexcept {}
  static void Disable() noexcept {}
  static void Reset() noexcept {}
  static void RecordFloat32(std::uint64_t, const char *, int, int, float,
                            const float *, std::size_t, bool) noexcept {}
  static void RecordInt16(std::uint64_t, const char *, int, int, float,
                          const std::int16_t *, std::size_t, bool) noexcept {}
  static PcmDiagnosticStats SnapshotStats() noexcept { return {}; }
  static PcmDiagnosticSnapshot CaptureSnapshot(bool = false) { return {}; }
  static bool ExtractRecordSamples(const PcmDiagnosticSnapshot &,
                                   const PcmSubmissionRecord &,
                                   std::vector<float> &outSamples) {
    outSamples.clear();
    return false;
  }
  static bool WriteSummaryJson(const std::filesystem::path &,
                               const PcmDiagnosticSnapshot &) {
    return false;
  }
#endif
};

} // namespace Kotonoha
