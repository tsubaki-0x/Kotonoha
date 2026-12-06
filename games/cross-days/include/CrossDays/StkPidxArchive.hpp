#pragma once

#include <CrossDays/StkPidxFormatConfig.hpp>
#include <CrossDays/StkPidxIndex.hpp>
#include <Kotonoha/Filesystem/FileHandle.hpp>
#include <Kotonoha/Filesystem/IMount.hpp>
#include <Kotonoha/core/AssetProvider.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace CrossDays {

// Read-only STKFile0PIDX archive backed by either a Kotonoha::Filesystem::IMount
// (Windows DirectoryMount, Android SAF mount, or virtual test mount) or a local
// file opened through Kotonoha::Filesystem::SDLFileSource.
//
// Thread safety: immutable after Open*(). Every Read*()/OpenRawStream() call
// opens an independent FileHandle, allowing lock-free concurrent reads.
class StkPidxArchive final
    : public std::enable_shared_from_this<StkPidxArchive> {
public:
  static std::shared_ptr<StkPidxArchive>
  OpenFromMount(std::shared_ptr<const Kotonoha::Filesystem::IMount> mount,
                std::string mountRelativePath,
                const StkPidxFormatConfig &config, StkPidxError *error);

  static std::shared_ptr<StkPidxArchive>
  OpenFromPath(const std::filesystem::path &path,
               const StkPidxFormatConfig &config, StkPidxError *error);

  const StkPidxFormatConfig &Config() const noexcept { return config_; }
  const StkPidxIndex &Index() const noexcept { return index_; }
  const std::string &SourceLabel() const noexcept { return sourceLabel_; }
  std::uint64_t ArchiveSize() const noexcept { return archiveSize_; }
  std::uint64_t PidxOffset() const noexcept { return pidxOffset_; }
  std::uint32_t EncodedIndexBytes() const noexcept {
    return encodedIndexBytes_;
  }
  std::uint32_t DecodedIndexBytes() const noexcept {
    return decodedIndexBytes_;
  }

  std::unique_ptr<Kotonoha::Filesystem::FileHandle>
  OpenHandle(StkPidxError *error) const;

  bool ReadEntry(std::size_t entryIndex, std::vector<std::uint8_t> *out,
                 StkPidxError *error) const;

  bool ReadEntryRange(std::size_t entryIndex, std::uint64_t offset,
                      std::size_t count, std::vector<std::uint8_t> *out,
                      StkPidxError *error) const;

  std::unique_ptr<Kotonoha::AssetStream>
  OpenRawStream(std::size_t entryIndex, StkPidxError *error) const;

private:
  StkPidxArchive() = default;
  bool Initialize(StkPidxError *error);
  bool ReadPhysicalSlice(std::uint64_t physicalOffset, std::size_t count,
                         std::uint8_t *destination, StkPidxError *error) const;

  std::shared_ptr<const Kotonoha::Filesystem::IMount> mount_;
  std::string mountRelativePath_;
  std::filesystem::path localPath_;
  std::string sourceLabel_;
  StkPidxFormatConfig config_;
  StkPidxIndex index_;
  std::uint64_t archiveSize_ = 0;
  std::uint64_t pidxOffset_ = 0;
  std::uint32_t encodedIndexBytes_ = 0;
  std::uint32_t decodedIndexBytes_ = 0;
};

} // namespace CrossDays
