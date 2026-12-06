#include <CrossDays/CrossDaysGpkStore.hpp>
#include <Kotonoha/Filesystem/Mounts/DirectoryMount.hpp>

#include <algorithm>
#include <system_error>

namespace CrossDays {
namespace {

bool SetError(StkPidxError *error, StkPidxStatus status, std::string message) {
  if (error != nullptr)
    error->Set(status, std::move(message));
  return false;
}

bool HasPackInDirectory(const Kotonoha::Filesystem::IMount &mount,
                        std::string_view dir, std::string_view filename) {
  std::string resolved;
  StkPidxError ignore;
  return CrossDaysGpkCatalog::ResolvePackInMount(mount, dir, filename,
                                                 &resolved, &ignore);
}

} // namespace

bool CrossDaysGpkStore::OpenRetailDirectory(
    const std::filesystem::path &gameOrPacksRoot, StkPidxError *error,
    const StkPidxFormatConfig &config) {
  if (error != nullptr)
    error->Clear();
  if (gameOrPacksRoot.empty()) {
    return SetError(error, StkPidxStatus::InvalidArgument,
                    "Retail root directory path is empty");
  }
  std::error_code ec;
  const auto status = std::filesystem::symlink_status(gameOrPacksRoot, ec);
  if (ec || std::filesystem::is_symlink(status) ||
      !std::filesystem::is_directory(status)) {
    return SetError(error, StkPidxStatus::IoError,
                    "Retail root must be a regular directory (no symlinks)");
  }

  std::shared_ptr<Kotonoha::Filesystem::DirectoryMount> mount;
  try {
    mount =
        std::make_shared<Kotonoha::Filesystem::DirectoryMount>(gameOrPacksRoot);
  } catch (const std::exception &ex) {
    return SetError(error, StkPidxStatus::IoError,
                    "Cannot mount retail directory: " + std::string(ex.what()));
  }

  std::string packsDir;
  if (!HasPackInDirectory(*mount, "", "BGM.GPK") &&
      mount->exists("Packs") &&
      mount->stat("Packs").type == Kotonoha::Filesystem::FileType::Directory) {
    packsDir = "Packs";
  }

  return OpenRetailMount(std::move(mount), packsDir, error, config);
}

bool CrossDaysGpkStore::OpenRetailMount(
    std::shared_ptr<const Kotonoha::Filesystem::IMount> mount,
    std::string_view packsDirectory, StkPidxError *error,
    const StkPidxFormatConfig &config) {
  return OpenCatalogFromMount(std::move(mount), packsDirectory,
                              CrossDaysGpkCatalog::RetailPackList(), config,
                              error);
}

bool CrossDaysGpkStore::OpenCatalogFromMount(
    std::shared_ptr<const Kotonoha::Filesystem::IMount> mount,
    std::string_view packsDirectory,
    const std::vector<CrossDaysGpkDescriptor> &catalog,
    const StkPidxFormatConfig &config, StkPidxError *error) {
  if (error != nullptr)
    error->Clear();
  Close();

  if (!mount || catalog.empty()) {
    return SetError(error, StkPidxStatus::InvalidArgument,
                    "OpenCatalogFromMount requires valid mount and catalog");
  }

  std::vector<CrossDaysMountedPack> mountedPacks;
  mountedPacks.reserve(catalog.size());
  std::unordered_map<std::string, CrossDaysAssetLocation> byKey;
  std::size_t totalEntries = 0u;

  for (const auto &desc : catalog) {
    std::string resolvedPath;
    StkPidxError resolveError;
    if (!CrossDaysGpkCatalog::ResolvePackInMount(
            *mount, packsDirectory, desc.filename, &resolvedPath,
            &resolveError)) {
      if (!desc.required &&
          resolveError.status == StkPidxStatus::MissingRequiredPack) {
        continue;
      }
      if (error != nullptr)
        *error = std::move(resolveError);
      return false;
    }

    auto archive =
        StkPidxArchive::OpenFromMount(mount, resolvedPath, config, error);
    if (!archive)
      return false;

    const std::size_t packIdx = mountedPacks.size();
    const auto &entries = archive->Index().Entries();
    byKey.reserve(byKey.size() + entries.size());

    for (std::size_t entryIdx = 0; entryIdx < entries.size(); ++entryIdx) {
      const auto &entry = entries[entryIdx];
      std::string combined = desc.logicalRoot.empty()
                                 ? entry.logicalPath
                                 : (desc.logicalRoot + "/" + entry.logicalPath);
      std::string canonical;
      std::string folded;
      if (!StkPidxIndex::ValidateAndNormalizePath(combined, &canonical, &folded,
                                                  error)) {
        return false;
      }
      CrossDaysAssetLocation loc{packIdx, entryIdx, std::move(canonical)};
      if (!byKey.emplace(std::move(folded), std::move(loc)).second) {
        return SetError(error, StkPidxStatus::Collision,
                        "Cross-pack case-insensitive logical path collision: " +
                            combined);
      }
    }

    totalEntries += entries.size();
    mountedPacks.push_back(
        CrossDaysMountedPack{desc, std::move(resolvedPath), std::move(archive)});
  }

  if (mountedPacks.empty()) {
    return SetError(error, StkPidxStatus::MissingRequiredPack,
                    "No GPK archives were mounted");
  }

  packs_ = std::move(mountedPacks);
  byFoldedPath_ = std::move(byKey);
  totalEntryCount_ = totalEntries;
  return true;
}

void CrossDaysGpkStore::Close() {
  packs_.clear();
  byFoldedPath_.clear();
  totalEntryCount_ = 0u;
}

bool CrossDaysGpkStore::Lookup(std::string_view logicalPath,
                               CrossDaysAssetLocation *outLocation,
                               StkPidxError *error) const {
  if (error != nullptr)
    error->Clear();
  std::string folded;
  if (!StkPidxIndex::ValidateAndNormalizePath(logicalPath, nullptr, &folded,
                                              error)) {
    return false;
  }
  const auto it = byFoldedPath_.find(folded);
  if (it == byFoldedPath_.end()) {
    return SetError(error, StkPidxStatus::NotFound,
                    "Asset not found in Cross Days GPK store: " +
                        std::string(logicalPath));
  }
  if (outLocation != nullptr)
    *outLocation = it->second;
  return true;
}

bool CrossDaysGpkStore::Read(std::string_view logicalPath,
                             std::vector<std::uint8_t> *out,
                             StkPidxError *error) const {
  CrossDaysAssetLocation loc;
  if (!Lookup(logicalPath, &loc, error))
    return false;
  return packs_[loc.packIndex].archive->ReadEntry(loc.entryIndex, out, error);
}

bool CrossDaysGpkStore::ReadRange(std::string_view logicalPath,
                                  std::uint64_t offset, std::size_t count,
                                  std::vector<std::uint8_t> *out,
                                  StkPidxError *error) const {
  CrossDaysAssetLocation loc;
  if (!Lookup(logicalPath, &loc, error))
    return false;
  return packs_[loc.packIndex].archive->ReadEntryRange(loc.entryIndex, offset,
                                                       count, out, error);
}

std::unique_ptr<Kotonoha::AssetStream>
CrossDaysGpkStore::OpenStream(std::string_view logicalPath,
                              StkPidxError *error) const {
  CrossDaysAssetLocation loc;
  if (!Lookup(logicalPath, &loc, error))
    return {};
  return packs_[loc.packIndex].archive->OpenRawStream(loc.entryIndex, error);
}

std::vector<std::string>
CrossDaysGpkStore::List(std::string_view prefix) const {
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
      if (!StkPidxIndex::ValidateAndNormalizePath(trimmed, nullptr,
                                                  &foldedPrefix, &ignore)) {
        return {};
      }
    }
  }

  std::vector<std::string> result;
  result.reserve(foldedPrefix.empty() ? totalEntryCount_ : 128u);
  for (const auto &[folded, loc] : byFoldedPath_) {
    if (foldedPrefix.empty() || folded == foldedPrefix ||
        (folded.size() > foldedPrefix.size() &&
         folded.compare(0u, foldedPrefix.size(), foldedPrefix) == 0 &&
         folded[foldedPrefix.size()] == '/')) {
      result.push_back(loc.canonicalLogicalPath);
    }
  }
  std::sort(result.begin(), result.end());
  return result;
}

} // namespace CrossDays
