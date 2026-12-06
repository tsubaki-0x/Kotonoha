#pragma once

#include <CrossDays/CrossDaysGpkCatalog.hpp>
#include <CrossDays/StkPidxArchive.hpp>
#include <Kotonoha/Filesystem/IMount.hpp>
#include <Kotonoha/core/AssetProvider.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace CrossDays {

struct CrossDaysMountedPack {
  CrossDaysGpkDescriptor descriptor;
  std::string resolvedMountPath;
  std::shared_ptr<StkPidxArchive> archive;
};

struct CrossDaysAssetLocation {
  std::size_t packIndex = 0;
  std::size_t entryIndex = 0;
  std::string canonicalLogicalPath;
};

// Read-only mounted store across the 21 original Cross Days GPK archives (or a
// custom catalog for synthetic tests). Immutable after Open*(), safe for
// concurrent reads and streaming from multiple threads.
class CrossDaysGpkStore final {
public:
  bool OpenRetailDirectory(const std::filesystem::path &gameOrPacksRoot,
                           StkPidxError *error,
                           const StkPidxFormatConfig &config =
                               MakeCrossDaysPidxConfig());

  bool OpenRetailMount(std::shared_ptr<const Kotonoha::Filesystem::IMount> mount,
                       std::string_view packsDirectory, StkPidxError *error,
                       const StkPidxFormatConfig &config =
                           MakeCrossDaysPidxConfig());

  bool OpenCatalogFromMount(
      std::shared_ptr<const Kotonoha::Filesystem::IMount> mount,
      std::string_view packsDirectory,
      const std::vector<CrossDaysGpkDescriptor> &catalog,
      const StkPidxFormatConfig &config, StkPidxError *error);

  void Close();

  bool IsOpen() const noexcept { return !packs_.empty(); }
  std::size_t PackCount() const noexcept { return packs_.size(); }
  std::size_t TotalEntryCount() const noexcept { return totalEntryCount_; }
  const std::vector<CrossDaysMountedPack> &Packs() const noexcept {
    return packs_;
  }

  bool Lookup(std::string_view logicalPath, CrossDaysAssetLocation *outLocation,
              StkPidxError *error = nullptr) const;

  bool Read(std::string_view logicalPath, std::vector<std::uint8_t> *out,
            StkPidxError *error) const;

  bool ReadRange(std::string_view logicalPath, std::uint64_t offset,
                 std::size_t count, std::vector<std::uint8_t> *out,
                 StkPidxError *error) const;

  std::unique_ptr<Kotonoha::AssetStream>
  OpenStream(std::string_view logicalPath, StkPidxError *error = nullptr) const;

  std::vector<std::string> List(std::string_view prefix = {}) const;

private:
  std::vector<CrossDaysMountedPack> packs_;
  std::unordered_map<std::string, CrossDaysAssetLocation> byFoldedPath_;
  std::size_t totalEntryCount_ = 0;
};

} // namespace CrossDays
