#include <CrossDays/CrossDaysGpkCatalog.hpp>

#include <algorithm>

namespace CrossDays {
namespace {

std::string FoldAscii(std::string_view input) {
  std::string out(input);
  for (char &ch : out) {
    if (ch >= 'A' && ch <= 'Z')
      ch = static_cast<char>(ch - 'A' + 'a');
  }
  return out;
}

std::string BasenameOf(std::string_view path) {
  const std::size_t slash = path.find_last_of("/\\");
  return slash == std::string_view::npos ? std::string(path)
                                         : std::string(path.substr(slash + 1u));
}

} // namespace

const std::array<CrossDaysGpkDescriptor, CrossDaysGpkCatalog::kRetailPackCount>
    &CrossDaysGpkCatalog::RetailPacks() {
  static const std::array<CrossDaysGpkDescriptor, kRetailPackCount> kPacks = {{
      {"BGM.GPK", "BGM", true},
      {"Event01.GPK", "Event01", true},
      {"Event02.GPK", "Event02", true},
      {"Event03.GPK", "Event03", true},
      {"Event04.GPK", "Event04", true},
      {"Ini.GPK", "Ini", true},
      {"Movie01.GPK", "Movie01", true},
      {"Movie02.GPK", "Movie02", true},
      {"Movie03.GPK", "Movie03", true},
      {"Movie04.GPK", "Movie04", true},
      {"Script.GPK", "Script", true},
      {"Se.GPK", "Se", true},
      {"Se01.GPK", "Se01", true},
      {"Se02.GPK", "Se02", true},
      {"Se03.GPK", "Se03", true},
      {"Se04.GPK", "Se04", true},
      {"System.GPK", "System", true},
      {"Voice01.GPK", "Voice01", true},
      {"Voice02.GPK", "Voice02", true},
      {"Voice03.GPK", "Voice03", true},
      {"Voice04.GPK", "Voice04", true},
  }};
  return kPacks;
}

std::vector<CrossDaysGpkDescriptor> CrossDaysGpkCatalog::RetailPackList() {
  const auto &packs = RetailPacks();
  return std::vector<CrossDaysGpkDescriptor>(packs.begin(), packs.end());
}

bool CrossDaysGpkCatalog::ResolvePackInMount(
    const Kotonoha::Filesystem::IMount &mount, std::string_view baseDirectory,
    std::string_view expectedFilename, std::string *resolvedPath,
    StkPidxError *error) {
  if (error != nullptr)
    error->Clear();
  if (resolvedPath == nullptr || expectedFilename.empty()) {
    if (error != nullptr) {
      error->Set(StkPidxStatus::InvalidArgument,
                 "ResolvePackInMount requires valid output and filename");
    }
    return false;
  }
  resolvedPath->clear();

  const std::string targetFolded = FoldAscii(expectedFilename);
  std::vector<Kotonoha::Filesystem::FileInfo> listing;
  try {
    listing = mount.list(baseDirectory);
  } catch (const std::exception &ex) {
    if (error != nullptr) {
      error->Set(StkPidxStatus::IoError,
                 "Cannot list GPK mount directory: " + std::string(ex.what()));
    }
    return false;
  }

  std::string matched;
  for (const auto &info : listing) {
    if (info.type != Kotonoha::Filesystem::FileType::Regular)
      continue;
    if (FoldAscii(BasenameOf(info.path)) != targetFolded)
      continue;
    if (!matched.empty()) {
      if (error != nullptr) {
        error->Set(StkPidxStatus::Collision,
                   "Ambiguous case-colliding GPK files for " +
                       std::string(expectedFilename));
      }
      return false;
    }
    matched = info.path;
  }

  if (matched.empty()) {
    if (error != nullptr) {
      error->Set(StkPidxStatus::MissingRequiredPack,
                 "Required retail GPK not found: " +
                     std::string(expectedFilename));
    }
    return false;
  }

  *resolvedPath = std::move(matched);
  return true;
}

} // namespace CrossDays
