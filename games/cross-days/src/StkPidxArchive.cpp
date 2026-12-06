#include <CrossDays/StkPidxArchive.hpp>
#include <CrossDays/StkPidxRawAssetStream.hpp>
#include <Kotonoha/Filesystem/Sources/SDLFileSource.hpp>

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

bool ReadExact(Kotonoha::Filesystem::FileHandle &handle, std::uint64_t offset,
               std::size_t count, std::uint8_t *destination,
               StkPidxError *error) {
  if (count == 0u)
    return true;
  if (destination == nullptr) {
    return SetError(error, StkPidxStatus::InvalidArgument,
                    "ReadExact destination is null");
  }
  if (offset >
      static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
    return SetError(error, StkPidxStatus::ArithmeticOverflow,
                    "64-bit seek offset exceeds signed int64 FileHandle limit");
  }
  const std::int64_t target = static_cast<std::int64_t>(offset);
  if (handle.seek(target, Kotonoha::Filesystem::SeekOrigin::Begin) != target) {
    return SetError(error, StkPidxStatus::IoError,
                    "FileHandle seek failed on PIDX archive");
  }
  std::size_t done = 0u;
  while (done < count) {
    const std::size_t chunk =
        std::min<std::size_t>(count - done, 1024u * 1024u);
    const std::int64_t got = handle.read(destination + done, chunk);
    if (got < 0) {
      return SetError(error, StkPidxStatus::IoError,
                      "FileHandle read error on PIDX archive");
    }
    if (got == 0) {
      return SetError(error, StkPidxStatus::Truncated,
                      "Unexpected EOF while reading PIDX archive");
    }
    done += static_cast<std::size_t>(got);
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

bool InflateStrictFull(const std::vector<std::uint8_t> &compressed,
                       std::uint64_t expectedSize,
                       std::vector<std::uint8_t> *out, StkPidxError *error) {
  out->clear();
  if (compressed.size() >
          static_cast<std::size_t>(std::numeric_limits<uInt>::max()) ||
      expectedSize > std::numeric_limits<std::size_t>::max()) {
    return SetError(error, StkPidxStatus::EntryTooLarge,
                    "DFLT entry exceeds host buffer limits");
  }
  std::vector<std::uint8_t> result(static_cast<std::size_t>(expectedSize));
  InflateGuard guard;
  if (inflateInit(&guard.stream) != Z_OK) {
    return SetError(error, StkPidxStatus::DecompressionFailed,
                    "zlib inflateInit failed for DFLT entry");
  }
  guard.initialized = true;
  guard.stream.next_in =
      const_cast<Bytef *>(reinterpret_cast<const Bytef *>(compressed.data()));
  guard.stream.avail_in = static_cast<uInt>(compressed.size());

  std::size_t totalOut = 0u;
  int rc = Z_OK;
  while (rc != Z_STREAM_END) {
    const std::size_t remainOut = result.size() - totalOut;
    if (remainOut == 0u) {
      std::uint8_t extra = 0u;
      guard.stream.next_out = &extra;
      guard.stream.avail_out = 1u;
      rc = inflate(&guard.stream, Z_NO_FLUSH);
      if (rc == Z_STREAM_END && guard.stream.avail_out == 1u)
        break;
      return SetError(error, StkPidxStatus::DecompressionFailed,
                      "DFLT entry output exceeds declared originalLength");
    }
    const uInt chunk = static_cast<uInt>(
        std::min<std::size_t>(remainOut, std::numeric_limits<uInt>::max()));
    guard.stream.next_out = result.data() + totalOut;
    guard.stream.avail_out = chunk;
    rc = inflate(&guard.stream, Z_NO_FLUSH);
    totalOut += chunk - guard.stream.avail_out;
    if (rc == Z_STREAM_END)
      break;
    if (rc != Z_OK) {
      return SetError(error, StkPidxStatus::DecompressionFailed,
                      "DFLT entry zlib decompression failed");
    }
  }
  if (guard.stream.avail_in != 0u) {
    return SetError(error, StkPidxStatus::DecompressionFailed,
                    "DFLT entry has trailing unconsumed compressed bytes");
  }
  if (totalOut != static_cast<std::size_t>(expectedSize)) {
    return SetError(error, StkPidxStatus::DecompressionFailed,
                    "DFLT entry decompressed size mismatch");
  }
  *out = std::move(result);
  return true;
}

bool InflateStrictRange(const std::vector<std::uint8_t> &compressed,
                        std::uint64_t expectedFullSize, std::uint64_t offset,
                        std::size_t count, std::vector<std::uint8_t> *out,
                        StkPidxError *error) {
  out->clear();
  if (compressed.size() >
      static_cast<std::size_t>(std::numeric_limits<uInt>::max())) {
    return SetError(error, StkPidxStatus::EntryTooLarge,
                    "DFLT entry compressed payload exceeds zlib uInt limit");
  }
  out->reserve(count);
  InflateGuard guard;
  if (inflateInit(&guard.stream) != Z_OK) {
    return SetError(error, StkPidxStatus::DecompressionFailed,
                    "zlib inflateInit failed for DFLT range read");
  }
  guard.initialized = true;
  guard.stream.next_in =
      const_cast<Bytef *>(reinterpret_cast<const Bytef *>(compressed.data()));
  guard.stream.avail_in = static_cast<uInt>(compressed.size());

  std::vector<std::uint8_t> scratch(64u * 1024u);
  const std::uint64_t endTarget = offset + count;
  std::uint64_t produced = 0u;
  int rc = Z_OK;

  while (rc != Z_STREAM_END) {
    guard.stream.next_out = scratch.data();
    guard.stream.avail_out = static_cast<uInt>(scratch.size());
    rc = inflate(&guard.stream, Z_NO_FLUSH);
    const std::size_t got = scratch.size() - guard.stream.avail_out;
    if (got > 0u) {
      if (produced > expectedFullSize || got > expectedFullSize - produced) {
        out->clear();
        return SetError(error, StkPidxStatus::DecompressionFailed,
                        "DFLT stream exceeded declared originalLength");
      }
      const std::uint64_t chunkStart = produced;
      const std::uint64_t chunkEnd = produced + got;
      if (chunkEnd > offset && chunkStart < endTarget) {
        const std::uint64_t copyBegin = std::max(chunkStart, offset);
        const std::uint64_t copyEnd = std::min(chunkEnd, endTarget);
        const std::size_t localBegin =
            static_cast<std::size_t>(copyBegin - chunkStart);
        const std::size_t localLen =
            static_cast<std::size_t>(copyEnd - copyBegin);
        out->insert(out->end(), scratch.begin() + localBegin,
                    scratch.begin() + localBegin + localLen);
      }
      produced = chunkEnd;
    }
    if (rc == Z_STREAM_END)
      break;
    if (rc != Z_OK) {
      out->clear();
      return SetError(error, StkPidxStatus::DecompressionFailed,
                      "DFLT range zlib decompression failed");
    }
    // Stop early once we have captured the requested slice if caller asked
    // strictly for a partial prefix, otherwise verify stream end cleanly.
    if (produced >= endTarget && endTarget < expectedFullSize)
      return out->size() == count;
  }

  if (guard.stream.avail_in != 0u || produced != expectedFullSize) {
    out->clear();
    return SetError(error, StkPidxStatus::DecompressionFailed,
                    "DFLT range stream ended with size or trailing mismatch");
  }
  return out->size() == count;
}

} // namespace

std::shared_ptr<StkPidxArchive> StkPidxArchive::OpenFromMount(
    std::shared_ptr<const Kotonoha::Filesystem::IMount> mount,
    std::string mountRelativePath, const StkPidxFormatConfig &config,
    StkPidxError *error) {
  if (error != nullptr)
    error->Clear();
  if (!mount || mountRelativePath.empty()) {
    SetError(error, StkPidxStatus::InvalidArgument,
             "OpenFromMount requires valid mount and path");
    return {};
  }
  std::shared_ptr<StkPidxArchive> archive(new StkPidxArchive());
  archive->mount_ = std::move(mount);
  archive->mountRelativePath_ = std::move(mountRelativePath);
  archive->sourceLabel_ = archive->mountRelativePath_;
  archive->config_ = config;
  if (!archive->Initialize(error))
    return {};
  return archive;
}

std::shared_ptr<StkPidxArchive>
StkPidxArchive::OpenFromPath(const std::filesystem::path &path,
                             const StkPidxFormatConfig &config,
                             StkPidxError *error) {
  if (error != nullptr)
    error->Clear();
  if (path.empty()) {
    SetError(error, StkPidxStatus::InvalidArgument,
             "OpenFromPath requires non-empty path");
    return {};
  }
  std::error_code ec;
  const auto status = std::filesystem::symlink_status(path, ec);
  if (ec || std::filesystem::is_symlink(status) ||
      !std::filesystem::is_regular_file(status)) {
    SetError(error, StkPidxStatus::IoError,
             "Archive path must be an ordinary regular file (no symlinks)");
    return {};
  }
  std::shared_ptr<StkPidxArchive> archive(new StkPidxArchive());
  archive->localPath_ = path;
  archive->sourceLabel_ = path.filename().u8string();
  archive->config_ = config;
  if (!archive->Initialize(error))
    return {};
  return archive;
}

std::unique_ptr<Kotonoha::Filesystem::FileHandle>
StkPidxArchive::OpenHandle(StkPidxError *error) const {
  if (error != nullptr)
    error->Clear();
  try {
    if (mount_) {
      auto handle = mount_->open(mountRelativePath_);
      if (!handle) {
        SetError(error, StkPidxStatus::IoError,
                 "IMount::open returned null for " + sourceLabel_);
      }
      return handle;
    }
    return std::make_unique<Kotonoha::Filesystem::SDLFileSource>(localPath_);
  } catch (const std::exception &ex) {
    SetError(error, StkPidxStatus::IoError,
             "Cannot open PIDX archive handle: " + std::string(ex.what()));
    return {};
  }
}

bool StkPidxArchive::Initialize(StkPidxError *error) {
  auto handle = OpenHandle(error);
  if (!handle)
    return false;

  const std::int64_t signedSize = handle->size();
  if (signedSize < 0) {
    return SetError(error, StkPidxStatus::IoError,
                    "Failed to query archive size for " + sourceLabel_);
  }
  archiveSize_ = static_cast<std::uint64_t>(signedSize);
  if (archiveSize_ <= StkPidxIndex::kFooterSize) {
    return SetError(error, StkPidxStatus::Truncated,
                    "Archive is too small for PIDX trailer: " + sourceLabel_);
  }

  std::uint8_t footer[StkPidxIndex::kFooterSize]{};
  if (!ReadExact(*handle, archiveSize_ - StkPidxIndex::kFooterSize,
                 StkPidxIndex::kFooterSize, footer, error)) {
    return false;
  }

  if (!StkPidxIndex::ParseTrailer(footer, archiveSize_, config_,
                                  &encodedIndexBytes_, &pidxOffset_, error)) {
    return false;
  }

  std::vector<std::uint8_t> encoded(encodedIndexBytes_);
  if (!ReadExact(*handle, pidxOffset_, encoded.size(), encoded.data(), error))
    return false;

  std::vector<std::uint8_t> decoded;
  if (!StkPidxIndex::DecodeIndexBlock(encoded.data(), encoded.size(), config_,
                                      &decoded, error)) {
    return false;
  }
  decodedIndexBytes_ = static_cast<std::uint32_t>(decoded.size());

  return index_.ParseDecoded(decoded, pidxOffset_, config_, error);
}

bool StkPidxArchive::ReadPhysicalSlice(std::uint64_t physicalOffset,
                                       std::size_t count,
                                       std::uint8_t *destination,
                                       StkPidxError *error) const {
  if (count == 0u)
    return true;
  if (count > pidxOffset_ || physicalOffset > pidxOffset_ - count) {
    return SetError(error, StkPidxStatus::PhysicalOutOfBounds,
                    "Physical read slice exceeds archive body bounds");
  }
  auto handle = OpenHandle(error);
  if (!handle)
    return false;
  return ReadExact(*handle, physicalOffset, count, destination, error);
}

bool StkPidxArchive::ReadEntry(std::size_t entryIndex,
                               std::vector<std::uint8_t> *out,
                               StkPidxError *error) const {
  if (error != nullptr)
    error->Clear();
  if (out == nullptr) {
    return SetError(error, StkPidxStatus::InvalidArgument,
                    "ReadEntry output vector is null");
  }
  out->clear();
  if (entryIndex >= index_.Size()) {
    return SetError(error, StkPidxStatus::NotFound,
                    "Entry index out of range");
  }
  const auto &entry = index_.Entries()[entryIndex];
  const std::uint64_t logicalSize = entry.LogicalLength();
  if (logicalSize > config_.maxEntryReadBytes ||
      entry.storedLength > config_.maxEntryReadBytes) {
    return SetError(error, StkPidxStatus::EntryTooLarge,
                    "Entry exceeds maxEntryReadBytes; use streaming/range API");
  }

  std::vector<std::uint8_t> stored(
      static_cast<std::size_t>(entry.storedLength));
  if (!entry.inlinePrefix.empty()) {
    std::memcpy(stored.data(), entry.inlinePrefix.data(),
                entry.inlinePrefix.size());
  }
  const std::uint64_t bodyLen = entry.PhysicalBodyLength();
  if (bodyLen > 0u) {
    if (!ReadPhysicalSlice(entry.physicalOffset,
                           static_cast<std::size_t>(bodyLen),
                           stored.data() + entry.inlinePrefix.size(), error)) {
      return false;
    }
  }

  if (entry.IsRaw()) {
    *out = std::move(stored);
    return true;
  }

  return InflateStrictFull(stored, entry.originalLength, out, error);
}

bool StkPidxArchive::ReadEntryRange(std::size_t entryIndex,
                                    std::uint64_t offset, std::size_t count,
                                    std::vector<std::uint8_t> *out,
                                    StkPidxError *error) const {
  if (error != nullptr)
    error->Clear();
  if (out == nullptr) {
    return SetError(error, StkPidxStatus::InvalidArgument,
                    "ReadEntryRange output vector is null");
  }
  out->clear();
  if (entryIndex >= index_.Size()) {
    return SetError(error, StkPidxStatus::NotFound,
                    "Entry index out of range");
  }
  const auto &entry = index_.Entries()[entryIndex];
  const std::uint64_t logicalSize = entry.LogicalLength();
  if (offset > logicalSize || count > logicalSize - offset) {
    return SetError(error, StkPidxStatus::InvalidArgument,
                    "Requested byte range exceeds entry logical size");
  }
  if (count == 0u)
    return true;
  if (count > config_.maxEntryReadBytes) {
    return SetError(error, StkPidxStatus::EntryTooLarge,
                    "Requested range exceeds maxEntryReadBytes");
  }

  if (entry.IsRaw()) {
    std::vector<std::uint8_t> result(count);
    std::size_t done = 0u;
    const std::uint64_t prefixSize = entry.inlinePrefix.size();
    if (offset < prefixSize) {
      const std::size_t prefixCopy = static_cast<std::size_t>(
          std::min<std::uint64_t>(count, prefixSize - offset));
      std::memcpy(result.data(),
                  entry.inlinePrefix.data() + static_cast<std::size_t>(offset),
                  prefixCopy);
      done += prefixCopy;
    }
    const std::size_t remaining = count - done;
    if (remaining > 0u) {
      const std::uint64_t bodyOffsetInEntry = (offset + done) - prefixSize;
      if (bodyOffsetInEntry >
          std::numeric_limits<std::uint64_t>::max() - entry.physicalOffset) {
        return SetError(error, StkPidxStatus::ArithmeticOverflow,
                        "Physical range offset overflows 64-bit integer");
      }
      const std::uint64_t physical = entry.physicalOffset + bodyOffsetInEntry;
      if (!ReadPhysicalSlice(physical, remaining, result.data() + done, error))
        return false;
    }
    *out = std::move(result);
    return true;
  }

  // DFLT range read: read compressed buffer (bounded) and stream-inflate slice.
  if (entry.storedLength > config_.maxEntryReadBytes) {
    return SetError(error, StkPidxStatus::EntryTooLarge,
                    "DFLT compressed payload exceeds maxEntryReadBytes");
  }
  std::vector<std::uint8_t> compressed(
      static_cast<std::size_t>(entry.storedLength));
  if (!entry.inlinePrefix.empty()) {
    std::memcpy(compressed.data(), entry.inlinePrefix.data(),
                entry.inlinePrefix.size());
  }
  const std::uint64_t bodyLen = entry.PhysicalBodyLength();
  if (bodyLen > 0u) {
    if (!ReadPhysicalSlice(entry.physicalOffset,
                           static_cast<std::size_t>(bodyLen),
                           compressed.data() + entry.inlinePrefix.size(),
                           error)) {
      return false;
    }
  }
  return InflateStrictRange(compressed, entry.originalLength, offset, count,
                            out, error);
}

std::unique_ptr<Kotonoha::AssetStream>
StkPidxArchive::OpenRawStream(std::size_t entryIndex,
                              StkPidxError *error) const {
  if (error != nullptr)
    error->Clear();
  if (entryIndex >= index_.Size()) {
    SetError(error, StkPidxStatus::NotFound, "Entry index out of range");
    return {};
  }
  const auto &entry = index_.Entries()[entryIndex];
  if (!entry.IsRaw()) {
    SetError(error, StkPidxStatus::UnsupportedOperation,
             "OpenRawStream supports only RAW entries");
    return {};
  }
  const std::uint64_t bodyLen = entry.PhysicalBodyLength();
  if (bodyLen > pidxOffset_ || entry.physicalOffset > pidxOffset_ - bodyLen) {
    SetError(error, StkPidxStatus::PhysicalOutOfBounds,
             "RAW stream physical range exceeds PIDX boundary");
    return {};
  }
  auto handle = OpenHandle(error);
  if (!handle)
    return {};
  return std::make_unique<StkPidxRawAssetStream>(
      shared_from_this(), std::move(handle), entry.inlinePrefix,
      entry.physicalOffset, entry.storedLength);
}

} // namespace CrossDays
