#include <CrossDays/StkPidxArchive.hpp>
#include <CrossDays/StkPidxRawAssetStream.hpp>

#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace CrossDays {

StkPidxRawAssetStream::StkPidxRawAssetStream(
    std::shared_ptr<const StkPidxArchive> owner,
    std::unique_ptr<Kotonoha::Filesystem::FileHandle> handle,
    std::vector<std::uint8_t> inlinePrefix, std::uint64_t bodyOffset,
    std::uint64_t logicalSize)
    : owner_(std::move(owner)), handle_(std::move(handle)),
      inlinePrefix_(std::move(inlinePrefix)), bodyOffset_(bodyOffset),
      logicalSize_(logicalSize) {
  if (!owner_ || !handle_) {
    throw std::invalid_argument(
        "StkPidxRawAssetStream requires valid owner and FileHandle");
  }
  if (inlinePrefix_.size() > logicalSize_) {
    throw std::invalid_argument(
        "StkPidxRawAssetStream inlinePrefix exceeds logicalSize");
  }
}

std::size_t StkPidxRawAssetStream::read(Uint8 *buffer, std::size_t size) {
  if (size == 0u || position_ >= logicalSize_)
    return 0u;
  if (buffer == nullptr) {
    throw std::invalid_argument("StkPidxRawAssetStream buffer is null");
  }

  const std::uint64_t requested =
      std::min<std::uint64_t>(static_cast<std::uint64_t>(size),
                              logicalSize_ - position_);
  std::uint64_t done = 0u;

  if (position_ < inlinePrefix_.size()) {
    const std::uint64_t prefixAvail =
        static_cast<std::uint64_t>(inlinePrefix_.size()) - position_;
    const std::uint64_t prefixCopy = std::min<std::uint64_t>(requested, prefixAvail);
    std::memcpy(buffer, inlinePrefix_.data() + static_cast<std::size_t>(position_),
                static_cast<std::size_t>(prefixCopy));
    position_ += prefixCopy;
    done += prefixCopy;
  }

  std::uint64_t remaining = requested - done;
  if (remaining == 0u)
    return static_cast<std::size_t>(done);

  const std::uint64_t bodyPosition = position_ - inlinePrefix_.size();
  if (bodyPosition > std::numeric_limits<std::uint64_t>::max() - bodyOffset_) {
    throw std::runtime_error("StkPidxRawAssetStream 64-bit offset overflow");
  }
  const std::uint64_t physical = bodyOffset_ + bodyPosition;
  if (physical >
      static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
    throw std::runtime_error("StkPidxRawAssetStream offset exceeds int64");
  }

  if (handle_->seek(static_cast<std::int64_t>(physical),
                    Kotonoha::Filesystem::SeekOrigin::Begin) !=
      static_cast<std::int64_t>(physical)) {
    throw std::runtime_error("StkPidxRawAssetStream seek failed");
  }

  while (remaining > 0u) {
    const std::size_t chunk = static_cast<std::size_t>(
        std::min<std::uint64_t>(remaining, 1024u * 1024u));
    const std::int64_t got =
        handle_->read(buffer + static_cast<std::size_t>(done), chunk);
    if (got <= 0) {
      throw std::runtime_error(
          "StkPidxRawAssetStream unexpected EOF or I/O error");
    }
    position_ += static_cast<std::uint64_t>(got);
    done += static_cast<std::uint64_t>(got);
    remaining -= static_cast<std::uint64_t>(got);
  }

  return static_cast<std::size_t>(done);
}

bool StkPidxRawAssetStream::seek(std::uint64_t position) {
  if (position > logicalSize_)
    return false;
  position_ = position;
  return true;
}

} // namespace CrossDays
