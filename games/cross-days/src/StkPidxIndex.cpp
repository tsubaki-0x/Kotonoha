#include <CrossDays/StkPidxIndex.hpp>

#include <algorithm>
#include <cstring>
#include <limits>
#include <zlib.h>

namespace CrossDays {
namespace {

bool SetError(StkPidxError *error, StkPidxStatus status, std::string message) {
  if (error != nullptr)
    error->Set(status, std::move(message));
  return false;
}

std::uint16_t ReadLe16(const std::uint8_t *p) {
  return static_cast<std::uint16_t>(p[0]) |
         (static_cast<std::uint16_t>(p[1]) << 8u);
}

std::uint32_t ReadLe32(const std::uint8_t *p) {
  return static_cast<std::uint32_t>(p[0]) |
         (static_cast<std::uint32_t>(p[1]) << 8u) |
         (static_cast<std::uint32_t>(p[2]) << 16u) |
         (static_cast<std::uint32_t>(p[3]) << 24u);
}

char AsciiLower(char ch) {
  if (ch >= 'A' && ch <= 'Z')
    return static_cast<char>(ch - 'A' + 'a');
  return ch;
}

void AppendUtf8(std::string &out, std::uint32_t cp) {
  if (cp <= 0x7fu) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7ffu) {
    out.push_back(static_cast<char>(0xc0u | ((cp >> 6u) & 0x1fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  } else if (cp <= 0xffffu) {
    out.push_back(static_cast<char>(0xe0u | ((cp >> 12u) & 0x0fu)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  } else {
    out.push_back(static_cast<char>(0xf0u | ((cp >> 18u) & 0x07u)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3fu)));
    out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
  }
}

bool DecodeUtf16LeStrict(const std::uint8_t *bytes, std::size_t codeUnits,
                         std::string *out, StkPidxError *error) {
  out->clear();
  out->reserve(codeUnits);
  for (std::size_t i = 0; i < codeUnits; ++i) {
    const std::uint16_t unit = ReadLe16(bytes + i * 2u);
    if (unit == 0u) {
      return SetError(error, StkPidxStatus::InvalidEntryName,
                      "Entry name contains embedded NUL");
    }
    if (unit >= 0xd800u && unit <= 0xdbffu) {
      if (i + 1u >= codeUnits) {
        return SetError(error, StkPidxStatus::InvalidEntryName,
                        "Entry name contains truncated UTF-16 surrogate");
      }
      const std::uint16_t low = ReadLe16(bytes + (i + 1u) * 2u);
      if (low < 0xdc00u || low > 0xdfffu) {
        return SetError(error, StkPidxStatus::InvalidEntryName,
                        "Entry name contains invalid UTF-16 low surrogate");
      }
      const std::uint32_t cp =
          0x10000u +
          ((static_cast<std::uint32_t>(unit - 0xd800u) << 10u) |
           static_cast<std::uint32_t>(low - 0xdc00u));
      AppendUtf8(*out, cp);
      ++i;
    } else if (unit >= 0xdc00u && unit <= 0xdfffu) {
      return SetError(error, StkPidxStatus::InvalidEntryName,
                      "Entry name contains unpaired UTF-16 low surrogate");
    } else {
      AppendUtf8(*out, unit);
    }
  }
  return true;
}

struct InflateGuard {
  z_stream stream{};
  bool initialized = false;
  ~InflateGuard() {
    if (initialized)
      inflateEnd(&stream);
  }
};

} // namespace

bool StkPidxIndex::ValidateAndNormalizePath(std::string_view raw,
                                            std::string *normalized,
                                            std::string *folded,
                                            StkPidxError *error) {
  if (error != nullptr)
    error->Clear();
  if (raw.empty()) {
    return SetError(error, StkPidxStatus::UnsafePath,
                    "Logical path must not be empty");
  }
  std::string norm;
  norm.reserve(raw.size());
  for (char ch : raw) {
    const unsigned char uch = static_cast<unsigned char>(ch);
    if (uch < 0x20u || uch == 0x7fu) {
      return SetError(error, StkPidxStatus::UnsafePath,
                      "Logical path contains control character or NUL");
    }
    if (ch == ':') {
      return SetError(error, StkPidxStatus::UnsafePath,
                      "Logical path must not contain ':'");
    }
    norm.push_back(ch == '\\' ? '/' : ch);
  }
  if (norm.front() == '/' || norm.back() == '/') {
    return SetError(error, StkPidxStatus::UnsafePath,
                    "Logical path must be relative without leading/trailing '/'");
  }

  std::size_t segStart = 0u;
  while (segStart < norm.size()) {
    const std::size_t slash = norm.find('/', segStart);
    const std::size_t segEnd = slash == std::string::npos ? norm.size() : slash;
    const std::string_view segment(norm.data() + segStart, segEnd - segStart);
    if (segment.empty() || segment == "." || segment == "..") {
      return SetError(error, StkPidxStatus::UnsafePath,
                      "Logical path contains empty, '.' or '..' segment");
    }
    if (slash == std::string::npos)
      break;
    segStart = slash + 1u;
  }

  if (folded != nullptr) {
    folded->resize(norm.size());
    for (std::size_t i = 0; i < norm.size(); ++i)
      (*folded)[i] = AsciiLower(norm[i]);
  }
  if (normalized != nullptr)
    *normalized = std::move(norm);
  return true;
}

bool StkPidxIndex::ParseTrailer(const std::uint8_t footer[kFooterSize],
                                std::uint64_t archiveSize,
                                const StkPidxFormatConfig &config,
                                std::uint32_t *encodedIndexSize,
                                std::uint64_t *pidxOffset,
                                StkPidxError *error) {
  if (error != nullptr)
    error->Clear();
  if (footer == nullptr || encodedIndexSize == nullptr ||
      pidxOffset == nullptr) {
    return SetError(error, StkPidxStatus::InvalidArgument,
                    "ParseTrailer received null pointer");
  }
  if (archiveSize <= kFooterSize) {
    return SetError(error, StkPidxStatus::Truncated,
                    "Archive is too small to contain 32-byte PIDX trailer");
  }
  if (std::memcmp(footer, config.trailerMarker.data(),
                  config.trailerMarker.size()) != 0 ||
      std::memcmp(footer + 16u, config.packMarker.data(),
                  config.packMarker.size()) != 0) {
    return SetError(error, StkPidxStatus::InvalidTrailer,
                    "Archive footer does not match STKFile0PIDX/PACKFILE");
  }
  const std::uint32_t indexSize = ReadLe32(footer + 12u);
  if (indexSize < 5u) {
    return SetError(error, StkPidxStatus::Truncated,
                    "Encoded PIDX index size is smaller than 5 bytes");
  }
  if (indexSize > config.maxCompressedIndexBytes) {
    return SetError(error, StkPidxStatus::IndexLimitExceeded,
                    "Encoded PIDX index exceeds configured compressed limit");
  }
  const std::uint64_t trailerPlusIndex =
      static_cast<std::uint64_t>(kFooterSize) + indexSize;
  if (trailerPlusIndex > archiveSize) {
    return SetError(error, StkPidxStatus::Truncated,
                    "Encoded PIDX index size exceeds archive size");
  }
  *encodedIndexSize = indexSize;
  *pidxOffset = archiveSize - trailerPlusIndex;
  return true;
}

bool StkPidxIndex::DecodeIndexBlock(const std::uint8_t *encoded,
                                    std::size_t encodedSize,
                                    const StkPidxFormatConfig &config,
                                    std::vector<std::uint8_t> *decoded,
                                    StkPidxError *error) {
  if (error != nullptr)
    error->Clear();
  if (encoded == nullptr || decoded == nullptr) {
    return SetError(error, StkPidxStatus::InvalidArgument,
                    "DecodeIndexBlock received null pointer");
  }
  decoded->clear();
  if (encodedSize < 5u) {
    return SetError(error, StkPidxStatus::Truncated,
                    "Encoded index block is shorter than 5 bytes");
  }
  if (encodedSize > config.maxCompressedIndexBytes) {
    return SetError(error, StkPidxStatus::IndexLimitExceeded,
                    "Encoded index block exceeds compressed size limit");
  }

  std::vector<std::uint8_t> unmasked(encodedSize);
  for (std::size_t i = 0; i < encodedSize; ++i)
    unmasked[i] = encoded[i] ^ config.cipherCode[i & 15u];

  const std::uint32_t expectedDecodedSize = ReadLe32(unmasked.data());
  if (expectedDecodedSize == 0u) {
    return SetError(error, StkPidxStatus::EmptyIndex,
                    "Decoded index declares zero bytes");
  }
  if (expectedDecodedSize > config.maxDecodedIndexBytes) {
    return SetError(error, StkPidxStatus::IndexLimitExceeded,
                    "Decoded index declares size above configured limit");
  }

  const std::size_t compLen = encodedSize - 4u;
  if (compLen > static_cast<std::size_t>(std::numeric_limits<uInt>::max())) {
    return SetError(error, StkPidxStatus::IndexLimitExceeded,
                    "Compressed index exceeds zlib uInt capacity");
  }

  std::vector<std::uint8_t> out(expectedDecodedSize);
  InflateGuard guard;
  if (inflateInit(&guard.stream) != Z_OK) {
    return SetError(error, StkPidxStatus::DecompressionFailed,
                    "zlib inflateInit failed for PIDX index");
  }
  guard.initialized = true;
  guard.stream.next_in = unmasked.data() + 4u;
  guard.stream.avail_in = static_cast<uInt>(compLen);

  std::size_t totalOut = 0u;
  int rc = Z_OK;
  while (rc != Z_STREAM_END) {
    const std::size_t remainOut = out.size() - totalOut;
    if (remainOut == 0u) {
      // Probe one extra byte to detect overlong output beyond expectedSize.
      std::uint8_t extra = 0u;
      guard.stream.next_out = &extra;
      guard.stream.avail_out = 1u;
      rc = inflate(&guard.stream, Z_NO_FLUSH);
      if (rc == Z_STREAM_END && guard.stream.avail_out == 1u)
        break;
      if (rc == Z_OK || guard.stream.avail_out == 0u) {
        return SetError(error, StkPidxStatus::DecodedSizeMismatch,
                        "Inflated PIDX index exceeds declared decoded length");
      }
      return SetError(error, StkPidxStatus::InvalidCipherOrCorruptIndex,
                      "PIDX zlib inflate failed (wrong key or corrupt index)");
    }
    const uInt chunk = static_cast<uInt>(
        std::min<std::size_t>(remainOut, std::numeric_limits<uInt>::max()));
    guard.stream.next_out = out.data() + totalOut;
    guard.stream.avail_out = chunk;
    rc = inflate(&guard.stream, Z_NO_FLUSH);
    totalOut += chunk - guard.stream.avail_out;
    if (rc == Z_STREAM_END)
      break;
    if (rc != Z_OK) {
      return SetError(error, StkPidxStatus::InvalidCipherOrCorruptIndex,
                      "PIDX zlib inflate failed (wrong key or corrupt index)");
    }
  }

  if (guard.stream.avail_in != 0u) {
    return SetError(error, StkPidxStatus::InvalidCipherOrCorruptIndex,
                    "PIDX zlib stream has trailing unconsumed compressed data");
  }
  if (totalOut != expectedDecodedSize) {
    return SetError(error, StkPidxStatus::DecodedSizeMismatch,
                    "Inflated PIDX index length does not match header size");
  }

  *decoded = std::move(out);
  return true;
}

bool StkPidxIndex::ParseDecoded(const std::vector<std::uint8_t> &decoded,
                                std::uint64_t physicalEnd,
                                const StkPidxFormatConfig &config,
                                StkPidxError *error) {
  if (error != nullptr)
    error->Clear();
  Clear();

  if (decoded.empty()) {
    return SetError(error, StkPidxStatus::EmptyIndex,
                    "Decoded PIDX index is empty");
  }
  if (decoded.size() > config.maxDecodedIndexBytes) {
    return SetError(error, StkPidxStatus::IndexLimitExceeded,
                    "Decoded PIDX index exceeds configured limit");
  }

  std::vector<StkPidxEntry> parsed;
  std::unordered_map<std::string, std::size_t> byKey;
  bool terminator = false;
  std::size_t rawCount = 0u;
  std::size_t deflateCount = 0u;
  std::uint64_t previousEnd = 0u;
  std::size_t cursor = 0u;

  while (cursor < decoded.size()) {
    if (decoded.size() - cursor < 2u) {
      return SetError(error, StkPidxStatus::Truncated,
                      "Truncated entry name length in PIDX index");
    }
    const std::uint16_t units = ReadLe16(decoded.data() + cursor);
    cursor += 2u;
    if (units == 0u) {
      for (std::size_t i = cursor; i < decoded.size(); ++i) {
        if (decoded[i] != 0u) {
          return SetError(error, StkPidxStatus::NonZeroAfterTerminator,
                          "Non-zero byte found after PIDX terminator");
        }
      }
      terminator = true;
      cursor = decoded.size();
      break;
    }

    const std::size_t nameBytes = static_cast<std::size_t>(units) * 2u;
    if (decoded.size() - cursor < nameBytes ||
        decoded.size() - cursor - nameBytes < 23u) {
      return SetError(error, StkPidxStatus::Truncated,
                      "Entry name or 23-byte metadata exceeds decoded index");
    }

    std::string rawName;
    if (!DecodeUtf16LeStrict(decoded.data() + cursor, units, &rawName, error))
      return false;
    cursor += nameBytes;

    std::string normalizedPath;
    std::string foldedKey;
    if (!ValidateAndNormalizePath(rawName, &normalizedPath, &foldedKey, error))
      return false;

    const std::uint8_t *meta = decoded.data() + cursor;
    cursor += 23u;

    const std::uint16_t subVersion = ReadLe16(meta + 0u);
    const std::uint16_t version = ReadLe16(meta + 2u);
    const std::uint16_t reserved = ReadLe16(meta + 4u);
    const std::uint32_t offset32 = ReadLe32(meta + 6u);
    const std::uint32_t stored32 = ReadLe32(meta + 10u);
    const std::uint8_t *modeBytes = meta + 14u;
    const std::uint32_t original32 = ReadLe32(meta + 18u);
    const std::uint8_t inlineLen = meta[22u];

    if (config.requireZeroReserved && reserved != 0u) {
      return SetError(error, StkPidxStatus::InvalidReservedField,
                      "Non-zero reserved field in PIDX entry");
    }

    StkPidxStorageMode mode = StkPidxStorageMode::Raw;
    if (std::memcmp(modeBytes, "    ", 4u) == 0) {
      mode = StkPidxStorageMode::Raw;
      if (original32 != 0u) {
        return SetError(error, StkPidxStatus::InvalidStorageMode,
                        "RAW entry declares non-zero originalLength");
      }
      ++rawCount;
    } else if (std::memcmp(modeBytes, "DFLT", 4u) == 0) {
      mode = StkPidxStorageMode::Deflate;
      if (original32 == 0u) {
        return SetError(error, StkPidxStatus::InvalidStorageMode,
                        "DFLT entry declares zero originalLength");
      }
      ++deflateCount;
    } else {
      return SetError(error, StkPidxStatus::InvalidStorageMode,
                      "Unknown storage mode in PIDX entry");
    }

    if (inlineLen > stored32) {
      return SetError(error, StkPidxStatus::InvalidInlinePrefix,
                      "inlinePrefix exceeds storedLength");
    }
    if (decoded.size() - cursor < inlineLen) {
      return SetError(error, StkPidxStatus::InvalidInlinePrefix,
                      "inlinePrefix bytes exceed decoded index buffer");
    }

    std::vector<std::uint8_t> prefix(decoded.begin() + cursor,
                                     decoded.begin() + cursor + inlineLen);
    cursor += inlineLen;

    const std::uint64_t physicalOffset = static_cast<std::uint64_t>(offset32);
    const std::uint64_t storedLength = static_cast<std::uint64_t>(stored32);
    const std::uint64_t bodyLen = storedLength - inlineLen;
    if (bodyLen > std::numeric_limits<std::uint64_t>::max() - physicalOffset) {
      return SetError(error, StkPidxStatus::ArithmeticOverflow,
                      "Entry physical end overflows 64-bit offset");
    }
    const std::uint64_t entryEnd = physicalOffset + bodyLen;
    if (config.requireMonotonicNonOverlapping && physicalOffset < previousEnd) {
      return SetError(error, StkPidxStatus::PhysicalOverlap,
                      "Entry physical range overlaps previous entry");
    }
    if (entryEnd > physicalEnd) {
      return SetError(error, StkPidxStatus::PhysicalOutOfBounds,
                      "Entry physical range exceeds PIDX index offset");
    }
    if (entryEnd > previousEnd)
      previousEnd = entryEnd;

    if (!byKey.emplace(foldedKey, parsed.size()).second) {
      return SetError(error, StkPidxStatus::DuplicateEntry,
                      "Case-insensitive duplicate entry in PIDX index: " +
                          normalizedPath);
    }

    StkPidxEntry entry;
    entry.logicalPath = std::move(normalizedPath);
    entry.foldedKey = std::move(foldedKey);
    entry.subVersion = subVersion;
    entry.version = version;
    entry.physicalOffset = physicalOffset;
    entry.storedLength = storedLength;
    entry.originalLength = static_cast<std::uint64_t>(original32);
    entry.mode = mode;
    entry.inlinePrefix = std::move(prefix);
    parsed.push_back(std::move(entry));
  }

  if (parsed.empty()) {
    return SetError(error, StkPidxStatus::EmptyIndex,
                    "PIDX index contains zero entries");
  }
  if (config.requireTerminator && !terminator) {
    return SetError(error, StkPidxStatus::MissingTerminator,
                    "PIDX index is missing required zero terminator");
  }
  if (config.requirePackedToIndexBoundary && previousEnd != physicalEnd) {
    return SetError(error, StkPidxStatus::LayoutGapAtBoundary,
                    "Last entry physical end does not meet PIDX index start");
  }

  entries_ = std::move(parsed);
  byFoldedKey_ = std::move(byKey);
  terminatorPresent_ = terminator;
  rawCount_ = rawCount;
  deflateCount_ = deflateCount;
  return true;
}

void StkPidxIndex::Clear() {
  entries_.clear();
  byFoldedKey_.clear();
  terminatorPresent_ = false;
  rawCount_ = 0u;
  deflateCount_ = 0u;
}

bool StkPidxIndex::Find(std::string_view logicalPath, std::size_t *outIndex,
                        StkPidxError *error) const {
  if (error != nullptr)
    error->Clear();
  std::string folded;
  if (!ValidateAndNormalizePath(logicalPath, nullptr, &folded, error))
    return false;
  const auto it = byFoldedKey_.find(folded);
  if (it == byFoldedKey_.end()) {
    return SetError(error, StkPidxStatus::NotFound,
                    "Asset not found in PIDX index");
  }
  if (outIndex != nullptr)
    *outIndex = it->second;
  return true;
}

std::vector<std::string>
StkPidxIndex::ListPrefix(std::string_view prefix) const {
  std::string foldedPrefix;
  if (!prefix.empty()) {
    std::string trimmed(prefix);
    for (char &ch : trimmed)
      if (ch == '\\')
        ch = '/';
    while (!trimmed.empty() && trimmed.back() == '/')
      trimmed.pop_back();
    if (!trimmed.empty()) {
      StkPidxError ignore;
      if (!ValidateAndNormalizePath(trimmed, nullptr, &foldedPrefix, &ignore))
        return {};
    }
  }
  std::vector<std::string> out;
  out.reserve(entries_.size());
  for (const auto &entry : entries_) {
    if (foldedPrefix.empty() || entry.foldedKey == foldedPrefix ||
        (entry.foldedKey.size() > foldedPrefix.size() &&
         entry.foldedKey.compare(0u, foldedPrefix.size(), foldedPrefix) == 0 &&
         entry.foldedKey[foldedPrefix.size()] == '/')) {
      out.push_back(entry.logicalPath);
    }
  }
  return out;
}

} // namespace CrossDays
