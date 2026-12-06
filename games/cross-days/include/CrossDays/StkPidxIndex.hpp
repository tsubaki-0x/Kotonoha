#pragma once

#include <CrossDays/StkPidxFormatConfig.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace CrossDays {

enum class StkPidxStatus : std::uint8_t {
  Ok = 0,
  InvalidArgument,
  IoError,
  InvalidTrailer,
  Truncated,
  InvalidCipherOrCorruptIndex,
  IndexLimitExceeded,
  DecodedSizeMismatch,
  MissingTerminator,
  NonZeroAfterTerminator,
  InvalidEntryName,
  UnsafePath,
  DuplicateEntry,
  InvalidReservedField,
  InvalidStorageMode,
  InvalidInlinePrefix,
  ArithmeticOverflow,
  PhysicalOverlap,
  PhysicalOutOfBounds,
  LayoutGapAtBoundary,
  EmptyIndex,
  NotFound,
  Collision,
  DecompressionFailed,
  EntryTooLarge,
  MissingRequiredPack,
  UnsupportedOperation
};

struct StkPidxError {
  StkPidxStatus status = StkPidxStatus::Ok;
  std::string message;

  bool Ok() const noexcept { return status == StkPidxStatus::Ok; }
  void Clear() {
    status = StkPidxStatus::Ok;
    message.clear();
  }
  void Set(StkPidxStatus code, std::string text) {
    status = code;
    message = std::move(text);
  }
};

enum class StkPidxStorageMode : std::uint8_t { Raw = 0, Deflate = 1 };

struct StkPidxEntry {
  std::string logicalPath;
  std::string foldedKey;
  std::uint16_t subVersion = 0;
  std::uint16_t version = 0;
  std::uint64_t physicalOffset = 0;
  std::uint64_t storedLength = 0;
  std::uint64_t originalLength = 0;
  StkPidxStorageMode mode = StkPidxStorageMode::Raw;
  std::vector<std::uint8_t> inlinePrefix;

  bool IsRaw() const noexcept { return mode == StkPidxStorageMode::Raw; }
  bool IsDeflate() const noexcept {
    return mode == StkPidxStorageMode::Deflate;
  }
  std::uint64_t PhysicalBodyLength() const noexcept {
    return storedLength >= inlinePrefix.size()
               ? storedLength - inlinePrefix.size()
               : 0u;
  }
  std::uint64_t LogicalLength() const noexcept {
    return IsDeflate() ? originalLength : storedLength;
  }
};

class StkPidxIndex final {
public:
  static constexpr std::size_t kFooterSize = 32u;

  static bool ValidateAndNormalizePath(std::string_view raw,
                                       std::string *normalized,
                                       std::string *folded,
                                       StkPidxError *error);

  static bool ParseTrailer(const std::uint8_t footer[kFooterSize],
                           std::uint64_t archiveSize,
                           const StkPidxFormatConfig &config,
                           std::uint32_t *encodedIndexSize,
                           std::uint64_t *pidxOffset, StkPidxError *error);

  static bool DecodeIndexBlock(const std::uint8_t *encoded,
                               std::size_t encodedSize,
                               const StkPidxFormatConfig &config,
                               std::vector<std::uint8_t> *decoded,
                               StkPidxError *error);

  bool ParseDecoded(const std::vector<std::uint8_t> &decoded,
                    std::uint64_t physicalEnd,
                    const StkPidxFormatConfig &config, StkPidxError *error);

  void Clear();

  const std::vector<StkPidxEntry> &Entries() const noexcept { return entries_; }
  std::size_t Size() const noexcept { return entries_.size(); }
  bool Empty() const noexcept { return entries_.empty(); }
  bool TerminatorPresent() const noexcept { return terminatorPresent_; }
  std::size_t RawCount() const noexcept { return rawCount_; }
  std::size_t DeflateCount() const noexcept { return deflateCount_; }

  bool Find(std::string_view logicalPath, std::size_t *outIndex,
            StkPidxError *error = nullptr) const;
  std::vector<std::string> ListPrefix(std::string_view prefix = {}) const;

private:
  std::vector<StkPidxEntry> entries_;
  std::unordered_map<std::string, std::size_t> byFoldedKey_;
  bool terminatorPresent_ = false;
  std::size_t rawCount_ = 0;
  std::size_t deflateCount_ = 0;
};

} // namespace CrossDays
