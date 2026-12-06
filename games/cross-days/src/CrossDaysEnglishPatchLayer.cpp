#include <CrossDays/CrossDaysEnglishPatchLayer.hpp>
#include <CrossDays/CrossDaysGpkCatalog.hpp>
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

std::string FoldKey(std::string_view raw) {
  std::string folded;
  StkPidxError ignore;
  if (!StkPidxIndex::ValidateAndNormalizePath(raw, nullptr, &folded, &ignore)) {
    return {};
  }
  return folded;
}

} // namespace

const std::vector<CrossDaysPatchRedirection> &
CrossDaysEnglishPatchLayer::CanonicalRedirections() {
  static const std::vector<CrossDaysPatchRedirection> kRedirs = {
      {"SYSTEM/TITLE/TITLE.PNG", "ENG/IMG/TITLE.PNG", "PNG",
       "Title screen overlay (preserves patch layout)",
       "SysENGMenu.dll .rdata 0x10018a5c"},
      {"SYSTEM/TITLE/TITLE_CHIP.PNG", "ENG/IMG/TITLE_CHIP.PNG", "PNG",
       "Title screen 5-button sprite sheet",
       "SysENGMenu.dll .rdata 0x10018a98"},
      {"SYSTEM/EXIT/POPUP_EXIT.PNG", "ENG/IMG/EXIT_EXIT.PNG", "PNG",
       "Exit confirmation popup base", "SysENGMenu.dll .rdata 0x1001868c"},
      {"SYSTEM/EXIT/POPUP_TITLE.PNG", "ENG/IMG/EXIT_TITLE.PNG", "PNG",
       "Return-to-Title confirmation popup base",
       "SysENGMenu.dll .rdata 0x10018650"},
      {"SYSTEM/EXIT/POPUP_CHIP.PNG", "ENG/IMG/EXIT_CHIP.PNG", "PNG",
       "Exit/Title popup YES/NO sprite sheet",
       "SysENGMenu.dll .rdata 0x10018614"},
      {"SYSTEM/OPTION/OPTION.PNG", "ENG/IMG/OPTION.PNG", "PNG",
       "Options screen base (preserves existing patch PNG credits)",
       "SysENGMenu.dll .rdata 0x100185a0"},
      {"SYSTEM/OPTION/OPTION_CHIP.PNG", "ENG/IMG/OPTION_CHIP.PNG", "PNG",
       "Options screen controls sprite sheet",
       "SysENGMenu.dll .rdata 0x100185dc"},
      {"SYSTEM/SAVELOAD/SAVE.PNG", "ENG/SAVELD/SAVE.PNG", "PNG",
       "Save screen base", "SysENGMenu.dll .rdata 0x1001888c"},
      {"SYSTEM/SAVELOAD/LOAD.PNG", "ENG/SAVELD/LOAD.PNG", "PNG",
       "Load screen base", "SysENGMenu.dll .rdata 0x10018848"},
      {"SYSTEM/SAVELOAD/SAVELOAD_CHIP.PNG", "ENG/SAVELD/SAVELOAD_CHIP.PNG",
       "PNG", "Save/Load controls sprite sheet",
       "SysENGMenu.dll .rdata 0x10018804"},
      {"SYSTEM/SAVELOAD/POPUP_SAVE.PNG", "ENG/SAVELD/POPUP_SAVE.PNG", "PNG",
       "Save overwrite confirmation popup base",
       "SysENGMenu.dll .rdata 0x100187c0"},
      {"SYSTEM/SAVELOAD/POPUP_LOAD.PNG", "ENG/SAVELD/POPUP_LOAD.PNG", "PNG",
       "Load confirmation popup base", "Ini.gpk FILMENGINE.INI [PopupFENG]"},
      {"SYSTEM/REPLAY/REPLAY.PNG", "ENG/RPLY/REPLAY.PNG", "PNG",
       "Replay gallery base", "SysENGMenu.dll .rdata 0x100189c0"},
      {"SYSTEM/REPLAY/REPLAY_CHIP.PNG", "ENG/RPLY/REPLAY_CHIP.PNG", "PNG",
       "Replay gallery controls sprite sheet",
       "SysENGMenu.dll .rdata 0x100189fc"},
      {"SYSTEM/ROUTEMAP/ROUTEMAP01.PNG", "ENG/ROUTEM/ROUTEMAP01.PNG", "PNG",
       "Route Map episode 1 base", "SysENGMenu.dll .rdata 0x10018748"},
      {"SYSTEM/ROUTEMAP/ROUTEMAP02.PNG", "ENG/ROUTEM/ROUTEMAP02.PNG", "PNG",
       "Route Map episode 2 base", "SysENGMenu.dll .rdata 0x10018748"},
      {"SYSTEM/ROUTEMAP/ROUTEMAP03.PNG", "ENG/ROUTEM/ROUTEMAP03.PNG", "PNG",
       "Route Map episode 3 base", "SysENGMenu.dll .rdata 0x10018748"},
      {"SYSTEM/ROUTEMAP/ROUTEMAP04.PNG", "ENG/ROUTEM/ROUTEMAP04.PNG", "PNG",
       "Route Map episode 4 base", "SysENGMenu.dll .rdata 0x10018748"},
      {"SYSTEM/ROUTEMAP/ROUTEMAP01_CHIP.PNG", "ENG/ROUTEM/ROUTEMAP01_CHIP.PNG",
       "PNG", "Route Map episode 1 sprite sheet",
       "SysENGMenu.dll .rdata 0x10018704"},
      {"SYSTEM/ROUTEMAP/ROUTEMAP02_CHIP.PNG", "ENG/ROUTEM/ROUTEMAP02_CHIP.PNG",
       "PNG", "Route Map episode 2 sprite sheet",
       "SysENGMenu.dll .rdata 0x10018704"},
      {"SYSTEM/ROUTEMAP/ROUTEMAP03_CHIP.PNG", "ENG/ROUTEM/ROUTEMAP03_CHIP.PNG",
       "PNG", "Route Map episode 3 sprite sheet",
       "SysENGMenu.dll .rdata 0x10018704"},
      {"SYSTEM/ROUTEMAP/ROUTEMAP04_CHIP.PNG", "ENG/ROUTEM/ROUTEMAP04_CHIP.PNG",
       "PNG", "Route Map episode 4 sprite sheet",
       "SysENGMenu.dll .rdata 0x10018704"},
      {"SYSTEM/MENUBAR/MENUBAR.PNG", "ENG/MENU/MENUBAR.PNG", "PNG",
       "In-game top MenuBar base", "SysENGMenu.dll .rdata 0x10018c24"},
      {"SYSTEM/MENUBAR/MENUBAR_CHIP.PNG", "ENG/MENU/MENUBAR_CHIP.PNG", "PNG",
       "In-game top MenuBar sprite sheet (ID 12 BACKLOG uses Layer 1 retail sprite)",
       "SysENGMenu.dll .rdata 0x10018be8"},
      {"SYSTEM/SCREEN/TELOP/TELOP01.PNG", "ENG/TITLETELOP/TELOP01.PNG", "PNG",
       "Episode 1 Title Telop", "CrossDaysENG.exe .rdata 0x46c930"},
      {"SYSTEM/SCREEN/TELOP/TELOP02.PNG", "ENG/TITLETELOP/TELOP02.PNG", "PNG",
       "Episode 2 Title Telop", "CrossDaysENG.exe .rdata 0x46c930"},
      {"SYSTEM/SCREEN/TELOP/TELOP03.PNG", "ENG/TITLETELOP/TELOP03.PNG", "PNG",
       "Episode 3 Title Telop", "CrossDaysENG.exe .rdata 0x46c930"},
      {"SYSTEM/SCREEN/TELOP/TELOP04.PNG", "ENG/TITLETELOP/TELOP04.PNG", "PNG",
       "Episode 4 Title Telop", "CrossDaysENG.exe .rdata 0x46c930"},
  };
  return kRedirs;
}

std::filesystem::path CrossDaysEnglishPatchLayer::DiscoverPatchPath(
    const std::filesystem::path &packsDir,
    const std::filesystem::path &executableDir) {
  std::error_code ec;
  auto hasEx01 = [&](const std::filesystem::path &dir) -> bool {
    if (dir.empty() || !std::filesystem::exists(dir, ec) ||
        !std::filesystem::is_directory(dir, ec)) {
      return false;
    }
    for (const char *name : {"Ex01.gpk", "EX01.GPK", "ex01.gpk"}) {
      if (std::filesystem::is_regular_file(dir / name, ec))
        return true;
    }
    return false;
  };

  if (!executableDir.empty()) {
    for (const char *sub :
         {"overlay", "game-assets", "game-assets/english-patch",
          "Packs - english", "english-patch"}) {
      const auto cand = executableDir / sub;
      if (hasEx01(cand))
        return cand;
    }
  }
  if (!packsDir.empty()) {
    const auto parent = packsDir.parent_path();
    if (!parent.empty()) {
      const auto sibling = parent / "Packs - english";
      if (hasEx01(sibling))
        return sibling;
    }
    const auto inside = packsDir / "Packs - english";
    if (hasEx01(inside))
      return inside;
  }
  return {};
}

std::shared_ptr<CrossDaysEnglishPatchLayer>
CrossDaysEnglishPatchLayer::OpenFromPath(
    const std::filesystem::path &patchDirOrGpk, StkPidxError *error,
    const StkPidxFormatConfig &config) {
  if (error != nullptr)
    error->Clear();
  if (patchDirOrGpk.empty()) {
    SetError(error, StkPidxStatus::InvalidArgument,
             "English patch path is empty");
    return {};
  }
  std::error_code ec;
  const auto st = std::filesystem::symlink_status(patchDirOrGpk, ec);
  if (ec || std::filesystem::is_symlink(st)) {
    SetError(error, StkPidxStatus::IoError,
             "English patch path must exist and must not be a symlink");
    return {};
  }

  std::filesystem::path mountRoot = patchDirOrGpk;
  std::string relGpk;
  if (std::filesystem::is_regular_file(st)) {
    mountRoot = patchDirOrGpk.parent_path();
    relGpk = patchDirOrGpk.filename().string();
  } else if (!std::filesystem::is_directory(st)) {
    SetError(error, StkPidxStatus::IoError,
             "English patch path must be a directory or Ex01.gpk file");
    return {};
  }

  std::shared_ptr<Kotonoha::Filesystem::DirectoryMount> mount;
  try {
    mount = std::make_shared<Kotonoha::Filesystem::DirectoryMount>(mountRoot);
  } catch (const std::exception &ex) {
    SetError(error, StkPidxStatus::IoError,
             "Cannot mount English patch directory: " + std::string(ex.what()));
    return {};
  }

  if (relGpk.empty()) {
    StkPidxError resolveErr;
    if (!CrossDaysGpkCatalog::ResolvePackInMount(*mount, "", "Ex01.gpk",
                                                 &relGpk, &resolveErr)) {
      if (error != nullptr)
        *error = std::move(resolveErr);
      return {};
    }
  }
  return OpenFromMount(std::move(mount), relGpk, error, config);
}

std::shared_ptr<CrossDaysEnglishPatchLayer>
CrossDaysEnglishPatchLayer::OpenFromMount(
    std::shared_ptr<const Kotonoha::Filesystem::IMount> mount,
    std::string_view gpkRelativePath, StkPidxError *error,
    const StkPidxFormatConfig &config) {
  if (error != nullptr)
    error->Clear();
  if (!mount || gpkRelativePath.empty()) {
    SetError(error, StkPidxStatus::InvalidArgument,
             "OpenFromMount requires valid mount and GPK path");
    return {};
  }
  auto archive = StkPidxArchive::OpenFromMount(
      std::move(mount), std::string(gpkRelativePath), config, error);
  if (!archive)
    return {};

  auto layer = std::make_shared<CrossDaysEnglishPatchLayer>();
  if (!layer->BuildIndex(std::move(archive), std::string(gpkRelativePath),
                         error)) {
    return {};
  }
  return layer;
}

bool CrossDaysEnglishPatchLayer::BuildIndex(
    std::shared_ptr<StkPidxArchive> archive, std::string sourceLabel,
    StkPidxError *error) {
  archive_ = std::move(archive);
  sourceArchiveLabel_ = std::move(sourceLabel);
  byFoldedKey_.clear();

  // Index Ex01.gpk entries by folded internal path.
  std::unordered_map<std::string, std::size_t> rawIndex;
  const auto &entries = archive_->Index().Entries();
  rawIndex.reserve(entries.size());
  for (std::size_t i = 0u; i < entries.size(); ++i) {
    const std::string folded = FoldKey(entries[i].logicalPath);
    if (!folded.empty()) {
      rawIndex.emplace(folded, i);
    }
  }

  // Register ONLY the exact binary-proven allowlisted redirections.
  for (const auto &redir : CanonicalRedirections()) {
    const std::string patchFolded = FoldKey(redir.patchEntryPath);
    const auto it = rawIndex.find(patchFolded);
    if (it == rawIndex.end())
      continue;

    const std::string canonicalPatch =
        "Ex01/" + entries[it->second].logicalPath;
    const MappedTarget target{it->second, canonicalPatch};

    const std::string retailFolded = FoldKey(redir.retailLogicalPath);
    if (!retailFolded.empty()) {
      byFoldedKey_[retailFolded] = target;
      if (retailFolded.rfind("system/", 0u) == 0u) {
        byFoldedKey_[retailFolded.substr(7u)] = target;
      }
    }
    const std::string directFolded = FoldKey("Ex01/" + redir.patchEntryPath);
    if (!directFolded.empty()) {
      byFoldedKey_[directFolded] = target;
    }
  }

  if (byFoldedKey_.empty()) {
    return SetError(error, StkPidxStatus::NotFound,
                    "No canonical English patch entries found in " +
                        sourceArchiveLabel_);
  }
  return true;
}

bool CrossDaysEnglishPatchLayer::LookupMapped(
    std::string_view logicalPath, MappedTarget *outTarget) const {
  if (!IsEnabled())
    return false;
  const std::string folded = FoldKey(logicalPath);
  if (folded.empty())
    return false;
  const auto it = byFoldedKey_.find(folded);
  if (it == byFoldedKey_.end())
    return false;
  if (outTarget != nullptr)
    *outTarget = it->second;
  return true;
}

bool CrossDaysEnglishPatchLayer::HasMappedEntry(
    std::string_view logicalPath, std::string *outPatchEntryPath) const {
  MappedTarget target;
  if (!LookupMapped(logicalPath, &target))
    return false;
  if (outPatchEntryPath != nullptr)
    *outPatchEntryPath = target.canonicalPatchEntry;
  return true;
}

bool CrossDaysEnglishPatchLayer::Read(std::string_view logicalPath,
                                      std::vector<std::uint8_t> *out,
                                      StkPidxError *error) const {
  MappedTarget target;
  if (!LookupMapped(logicalPath, &target)) {
    return SetError(error, StkPidxStatus::NotFound,
                    "Path not mapped in Layer 2 English patch: " +
                        std::string(logicalPath));
  }
  return archive_->ReadEntry(target.entryIndex, out, error);
}

bool CrossDaysEnglishPatchLayer::ReadRange(std::string_view logicalPath,
                                           std::uint64_t offset,
                                           std::size_t count,
                                           std::vector<std::uint8_t> *out,
                                           StkPidxError *error) const {
  MappedTarget target;
  if (!LookupMapped(logicalPath, &target)) {
    return SetError(error, StkPidxStatus::NotFound,
                    "Path not mapped in Layer 2 English patch: " +
                        std::string(logicalPath));
  }
  return archive_->ReadEntryRange(target.entryIndex, offset, count, out, error);
}

std::unique_ptr<Kotonoha::AssetStream>
CrossDaysEnglishPatchLayer::OpenStream(std::string_view logicalPath,
                                       StkPidxError *error) const {
  MappedTarget target;
  if (!LookupMapped(logicalPath, &target)) {
    SetError(error, StkPidxStatus::NotFound,
             "Path not mapped in Layer 2 English patch: " +
                 std::string(logicalPath));
    return {};
  }
  return archive_->OpenRawStream(target.entryIndex, error);
}

} // namespace CrossDays
