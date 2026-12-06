#pragma once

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

struct CrossDaysPatchRedirection {
  std::string retailLogicalPath;
  std::string patchEntryPath;
  std::string resourceType;
  std::string gameRole;
  std::string binaryEvidence;
};

struct CrossDaysAssetLayerResolution {
  int layer = 1; // 1 = Layer 1 Retail 21 GPKs, 2 = Layer 2 Exact Patch Ex01.gpk
  std::string sourceArchive;
  std::string sourceEntryPath;
};

// Read-only Layer 2 English patch overlay backed strictly by the owner's
// unmodified Ex01.gpk (D:\Cross Days - Retail Limpo\Packs - english\Ex01.gpk).
// Resolves ONLY the exact 33 binary-proven allowlisted UI redirections from
// SysENGMenu.dll, CrossDaysENG.exe, and Ini.gpk (fixing only the known
// SysENGMenu.dll filename typo MenuNar_Wide_Full.cmap -> MENUBAR_WIDE_FULL.CMAP).
// Never modifies any retail or patch archive on disk.
class CrossDaysEnglishPatchLayer final {
public:
  // Opens Ex01.gpk in read-only mode from either a directory containing
  // Ex01.gpk or a direct path to Ex01.gpk.
  static std::shared_ptr<CrossDaysEnglishPatchLayer>
  OpenFromPath(const std::filesystem::path &patchDirOrGpk, StkPidxError *error,
               const StkPidxFormatConfig &config = MakeCrossDaysPidxConfig());

  static std::shared_ptr<CrossDaysEnglishPatchLayer> OpenFromMount(
      std::shared_ptr<const Kotonoha::Filesystem::IMount> mount,
      std::string_view gpkRelativePath, StkPidxError *error,
      const StkPidxFormatConfig &config = MakeCrossDaysPidxConfig());

  // Auto-discovers a read-only patch directory containing Ex01.gpk next to the
  // retail Packs directory ("Packs - english") or executable ("english-patch").
  static std::filesystem::path
  DiscoverPatchPath(const std::filesystem::path &packsDir,
                    const std::filesystem::path &executableDir = {});

  // Authoritative 33-entry redirection allowlist matching
  // a5-layered-patch-manifest.json.
  static const std::vector<CrossDaysPatchRedirection> &CanonicalRedirections();

  bool IsOpen() const noexcept { return archive_ != nullptr; }
  bool IsEnabled() const noexcept { return enabled_ && archive_ != nullptr; }
  void SetEnabled(bool enabled) noexcept { enabled_ = enabled; }

  std::size_t MappedEntryCount() const noexcept { return byFoldedKey_.size(); }
  std::size_t ArchiveEntryCount() const noexcept {
    return archive_ ? archive_->Index().Entries().size() : 0u;
  }
  const std::string &SourceArchiveLabel() const noexcept {
    return sourceArchiveLabel_;
  }

  // Returns true iff Layer 2 is enabled and the logical path maps to an exact
  // entry present in Ex01.gpk.
  bool HasMappedEntry(std::string_view logicalPath,
                      std::string *outPatchEntryPath = nullptr) const;

  // Reads exact unmodified bytes from Ex01.gpk (zero decoding/re-encoding).
  bool Read(std::string_view logicalPath, std::vector<std::uint8_t> *out,
            StkPidxError *error) const;

  bool ReadRange(std::string_view logicalPath, std::uint64_t offset,
                 std::size_t count, std::vector<std::uint8_t> *out,
                 StkPidxError *error) const;

  std::unique_ptr<Kotonoha::AssetStream>
  OpenStream(std::string_view logicalPath, StkPidxError *error = nullptr) const;

private:
  struct MappedTarget {
    std::size_t entryIndex = 0u;
    std::string canonicalPatchEntry;
  };

  bool BuildIndex(std::shared_ptr<StkPidxArchive> archive,
                  std::string sourceLabel, StkPidxError *error);
  bool LookupMapped(std::string_view logicalPath,
                    MappedTarget *outTarget) const;

  std::shared_ptr<StkPidxArchive> archive_;
  std::string sourceArchiveLabel_;
  std::unordered_map<std::string, MappedTarget> byFoldedKey_;
  bool enabled_ = true;
};

} // namespace CrossDays
