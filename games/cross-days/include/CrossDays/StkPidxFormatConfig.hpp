#pragma once

#include <array>
#include <cstdint>

namespace CrossDays {

// Generic, parameterizable STKFile0PIDX archive configuration.
// Keeps format limits and cipher parameters data-driven so the reader can be
// validated independently now and extracted to a neutral module later.
struct StkPidxFormatConfig {
  std::array<std::uint8_t, 16> cipherCode{};
  std::array<char, 12> trailerMarker{'S', 'T', 'K', 'F', 'i', 'l',
                                     'e', '0', 'P', 'I', 'D', 'X'};
  std::array<char, 16> packMarker{'S', 'T', 'K', 'F', 'i', 'l', 'e', '0',
                                  'P', 'A', 'C', 'K', 'F', 'I', 'L', 'E'};
  // Aligned with games/cross-days/tools/inspect_cross_days_index.py.
  std::uint32_t maxCompressedIndexBytes = 16u * 1024u * 1024u;
  std::uint32_t maxDecodedIndexBytes = 32u * 1024u * 1024u;
  // Upper bound for full in-memory materialization; larger RAW assets must be
  // accessed via ReadEntryRange() or OpenRawStream().
  std::uint64_t maxEntryReadBytes = 256ull * 1024u * 1024u;
  bool requireTerminator = true;
  bool requireZeroReserved = true;
  bool requireMonotonicNonOverlapping = true;
  bool requirePackedToIndexBoundary = true;
};

// Cross Days retail CIPHERCODE verified statically from CrossDays.exe (L1/A2).
inline constexpr std::array<std::uint8_t, 16> kCrossDaysCipherCode = {
    0x56, 0x7c, 0x1b, 0x90, 0xb6, 0xfe, 0x3f, 0xdb,
    0xb6, 0x06, 0x79, 0xea, 0xcc, 0x11, 0xa0, 0x4f};

inline StkPidxFormatConfig MakeCrossDaysPidxConfig() {
  StkPidxFormatConfig config;
  config.cipherCode = kCrossDaysCipherCode;
  return config;
}

} // namespace CrossDays
