#pragma once

#include <Kotonoha/Filesystem/FileHandle.hpp>
#include <Kotonoha/core/AssetProvider.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace CrossDays {

class StkPidxArchive;

// Random-access Kotonoha::AssetStream over a single RAW entry in an
// StkPidxArchive. Owns an independent read-only FileHandle and pins the parent
// archive lifetime so multiple streams can read concurrently without locks.
class StkPidxRawAssetStream final : public Kotonoha::AssetStream {
public:
  StkPidxRawAssetStream(std::shared_ptr<const StkPidxArchive> owner,
                        std::unique_ptr<Kotonoha::Filesystem::FileHandle> handle,
                        std::vector<std::uint8_t> inlinePrefix,
                        std::uint64_t bodyOffset, std::uint64_t logicalSize);

  std::uint64_t size() const override { return logicalSize_; }
  std::uint64_t tell() const override { return position_; }
  std::size_t read(Uint8 *buffer, std::size_t size) override;
  bool seek(std::uint64_t position) override;

private:
  std::shared_ptr<const StkPidxArchive> owner_;
  std::unique_ptr<Kotonoha::Filesystem::FileHandle> handle_;
  std::vector<std::uint8_t> inlinePrefix_;
  std::uint64_t bodyOffset_ = 0;
  std::uint64_t logicalSize_ = 0;
  std::uint64_t position_ = 0;
};

} // namespace CrossDays
