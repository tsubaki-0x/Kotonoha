#include <CrossDays/CrossDaysPersistence.hpp>

#include <SDL3/SDL.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <cstdio>
#include <cstring>
#include <algorithm>
#include <map>

namespace CrossDays {
namespace {

bool HasReparsePointOrSymlink(const std::filesystem::path &p) {
  std::error_code ec;
  if (std::filesystem::is_symlink(p, ec))
    return true;
#if defined(_WIN32)
  const DWORD attrs = GetFileAttributesW(p.c_str());
  if (attrs != INVALID_FILE_ATTRIBUTES &&
      (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
    return true;
  }
#endif
  return false;
}

bool ValidateNoLinksInChain(const std::filesystem::path &target,
                            std::string *errorOut) {
  for (const auto &part : target) {
    if (part == "..") {
      if (errorOut != nullptr)
        *errorOut = "refusing persistence path with parent traversal '..'";
      return false;
    }
  }
  if (HasReparsePointOrSymlink(target)) {
    if (errorOut != nullptr)
      *errorOut = "refusing persistence operation on symlink or junction target";
    return false;
  }
  if (target.has_parent_path() && HasReparsePointOrSymlink(target.parent_path())) {
    if (errorOut != nullptr)
      *errorOut =
          "refusing persistence operation inside symlink or junction directory";
    return false;
  }
  return true;
}

std::string NormalizeScriptKeyFromPath(std::string_view logicalPath) {
  std::string s(logicalPath);
  for (char &c : s) {
    if (c == '\\')
      c = '/';
  }
  if (s.rfind("Script/", 0) == 0 || s.rfind("script/", 0) == 0) {
    s.erase(0, 7u);
  }
  if (s.size() >= 4u) {
    const std::string tail = s.substr(s.size() - 4u);
    if (tail == ".ORS" || tail == ".ors") {
      s.resize(s.size() - 4u);
    }
  }
  return s;
}

bool IsScriptKey(const std::string &key) {
  return key.find('/') != std::string::npos &&
         key.rfind("FILMEngine/", 0) != 0;
}

bool IsOpeningMovieKey(const std::string &key) {
  return key.find("-OP") != std::string::npos;
}

bool IsPersistedSpIndex(const std::u16string &key) {
  // `%03d` is a minimum width, not a maximum. The retail string reader caps
  // the whole secondary key at 0x40 UTF-16 code units.
  if (key.size() < 5u || key.size() > 0x40u || key[0] != u'S' ||
      key[1] != u'P')
    return false;
  int value = 0;
  for (std::size_t i = 2u; i < key.size(); ++i) {
    if (key[i] < u'0' || key[i] > u'9')
      return false;
    const int digit = static_cast<int>(key[i] - u'0');
    value = value >= 100 ? 100 : value * 10 + digit;
  }
  // Retail dispatch at 0x416382 routes indices >= 100 to SP restore;
  // lower values are ordinary save-slot indices, not Back checkpoints.
  if (value < 100)
    return false;
  return true;
}

} // namespace

CrossDaysPersistence::CrossDaysPersistence(std::filesystem::path documentsDir,
                                           std::filesystem::path configDir)
    : documentsDir_(std::move(documentsDir)),
      configDir_(std::move(configDir)) {}

std::filesystem::path CrossDaysPersistence::GlobalFlagPath() const {
  return documentsDir_ / "Save" / "GlobalFlag.DAT";
}

std::filesystem::path CrossDaysPersistence::SaveSlotPath(int slotIndex) const {
  char buf[64];
  std::snprintf(buf, sizeof(buf), "SaveFile00%d.DAT", slotIndex);
  return documentsDir_ / "Save" / buf;
}

std::filesystem::path CrossDaysPersistence::ConfigDatPath() const {
  return configDir_ / "Config.DAT";
}

bool CrossDaysPersistence::ReadFileBytes(const std::filesystem::path &path,
                                         std::vector<std::uint8_t> *out,
                                         std::string *errorOut) {
  if (out == nullptr) {
    if (errorOut != nullptr)
      *errorOut = "ReadFileBytes output pointer is null";
    return false;
  }
  out->clear();
  SDL_IOStream *io = SDL_IOFromFile(path.string().c_str(), "rb");
  if (io == nullptr) {
    if (errorOut != nullptr)
      *errorOut = std::string("failed to open file for reading: ") +
                  SDL_GetError();
    return false;
  }
  const Sint64 fileSize = SDL_GetIOSize(io);
  if (fileSize < 0) {
    SDL_CloseIO(io);
    if (errorOut != nullptr)
      *errorOut = "failed to query file size";
    return false;
  }
  out->resize(static_cast<std::size_t>(fileSize));
  std::size_t totalRead = 0u;
  while (totalRead < out->size()) {
    const std::size_t got =
        SDL_ReadIO(io, out->data() + totalRead, out->size() - totalRead);
    if (got == 0u)
      break;
    totalRead += got;
  }
  SDL_CloseIO(io);
  if (totalRead != out->size()) {
    out->clear();
    if (errorOut != nullptr)
      *errorOut = "short read while reading persistence file";
    return false;
  }
  return true;
}

bool CrossDaysPersistence::WriteFileBytesAtomic(
    const std::filesystem::path &path, const std::vector<std::uint8_t> &bytes,
    std::string *errorOut) {
  if (path.empty()) {
    if (errorOut != nullptr)
      *errorOut = "refusing atomic write to empty path";
    return false;
  }
  if (!ValidateNoLinksInChain(path, errorOut))
    return false;
  std::error_code ec;
  if (path.has_parent_path()) {
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) {
      if (errorOut != nullptr)
        *errorOut = "failed to create parent directory: " + ec.message();
      return false;
    }
    if (HasReparsePointOrSymlink(path.parent_path())) {
      if (errorOut != nullptr)
        *errorOut = "parent directory is a symlink or junction";
      return false;
    }
  }
  const auto tempPath =
      path.parent_path() /
      (path.filename().string() + ".tmp." +
       std::to_string(SDL_GetPerformanceCounter()));

  SDL_IOStream *io = SDL_IOFromFile(tempPath.string().c_str(), "wb");
  if (io == nullptr) {
    if (errorOut != nullptr)
      *errorOut = std::string("failed to create temp file: ") + SDL_GetError();
    return false;
  }
  std::size_t written = 0u;
  if (!bytes.empty()) {
    written = SDL_WriteIO(io, bytes.data(), bytes.size());
  }
  const bool flushed = SDL_FlushIO(io);
  const bool closed = SDL_CloseIO(io);
  if (written != bytes.size() || !flushed || !closed) {
    std::filesystem::remove(tempPath, ec);
    if (errorOut != nullptr)
      *errorOut = "incomplete atomic write to temp file";
    return false;
  }

#if defined(_WIN32)
  // On Windows, ReplaceFileW atomically replaces an existing file while
  // preserving the previous valid file on failure; MoveFileExW handles new files.
  const std::wstring targetW = path.wstring();
  const std::wstring tempW = tempPath.wstring();
  BOOL replaced = FALSE;
  const bool targetExists = std::filesystem::exists(path, ec);
  if (ec == std::errc::no_such_file_or_directory)
    ec.clear();
  if (ec) {
    const std::string inspectError = ec.message();
    std::error_code cleanupError;
    std::filesystem::remove(tempPath, cleanupError);
    if (errorOut != nullptr)
      *errorOut = "failed to inspect atomic-write target: " + inspectError;
    return false;
  }
  if (targetExists) {
    replaced = ReplaceFileW(targetW.c_str(), tempW.c_str(), nullptr,
                            REPLACEFILE_WRITE_THROUGH, nullptr, nullptr);
  } else {
    replaced = MoveFileExW(tempW.c_str(), targetW.c_str(),
                           MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
  }
  if (!replaced) {
    const DWORD winErr = GetLastError();
    std::filesystem::remove(tempPath, ec);
    if (errorOut != nullptr) {
      *errorOut = "Windows atomic replace failed (GetLastError=" +
                  std::to_string(winErr) + ")";
    }
    return false;
  }
  return true;
#else
  std::filesystem::rename(tempPath, path, ec);
  if (ec) {
    std::filesystem::remove(tempPath, ec);
    if (errorOut != nullptr)
      *errorOut = "atomic rename failed: " + ec.message();
    return false;
  }
  return true;
#endif
}

void CrossDaysPersistence::RebuildIndexesFromRaw() {
  readScripts_.clear();
  unlockedSp_.clear();
  unlockedRep_.clear();
  unlockedEndings_.clear();
  saveMetadata_.clear();
  endClear_ = false;
  allClear_ = false;
  flagLogo_ = false;
  lastEndNo_ = -1;

  for (const auto &entry : globalFlag_.entries) {
    const std::string key = CrossDaysPersistenceCodec::U16ToUtf8(entry.key);
    const bool truthy = (entry.type == 3 || entry.type == 11) && entry.integer != 0;
    if (IsScriptKey(key)) {
      if (truthy)
        readScripts_.insert(key);
    } else if (key.rfind("SP", 0) == 0) {
      if (truthy)
        unlockedSp_.insert(key);
    } else if (key.rfind("REP", 0) == 0) {
      if (truthy)
        unlockedRep_.insert(key);
    } else if (key.rfind("FILMEngine/", 0) == 0) {
      if (entry.type == 8) {
        saveMetadata_[key] =
            CrossDaysPersistenceCodec::U16ToUtf8(entry.stringValue);
      }
    } else if (key.rfind("[End", 0) == 0 && key.size() >= 8u) {
      int code = -1;
      if (std::sscanf(key.c_str(), "[End%02d]=\"", &code) == 1 && code >= 0 &&
          code < 23 && truthy) {
        unlockedEndings_.insert(code);
      }
    } else if (key == "EndClear") {
      endClear_ = truthy;
    } else if (key == "AllClear") {
      allClear_ = truthy;
    } else if (key == "FLAG_LOGO") {
      flagLogo_ = truthy;
    } else if (key == "EndNo" && entry.type == 3) {
      lastEndNo_ = entry.integer;
    }
  }
}

void CrossDaysPersistence::UpsertEntry(const std::string &keyUtf8,
                                       std::int32_t type, std::int32_t intVal,
                                       const std::string &strVal) {
  const std::u16string key16 = CrossDaysPersistenceCodec::Utf8ToU16(keyUtf8);
  const std::u16string str16 =
      (type == 8) ? CrossDaysPersistenceCodec::Utf8ToU16(strVal)
                  : std::u16string{};
  for (auto &entry : globalFlag_.entries) {
    if (entry.key == key16) {
      if (entry.type == type && entry.integer == intVal &&
          (type != 8 || entry.stringValue == str16)) {
        return; // Unchanged — keep dirty flag clean!
      }
      entry.type = type;
      entry.integer = intVal;
      if (type == 8) {
        entry.stringValue = str16;
      }
      globalFlagDirty_ = true;
      RebuildIndexesFromRaw();
      return;
    }
  }
  CrossDaysFlgHEntry added;
  added.key = key16;
  added.identifier = -1;
  added.type = type;
  added.integer = intVal;
  if (type == 8) {
    added.stringValue = str16;
  }
  globalFlag_.entries.push_back(std::move(added));
  globalFlagDirty_ = true;
  RebuildIndexesFromRaw();
}

bool CrossDaysPersistence::LoadGlobalFlagFromDisk(bool *existed,
                                                  std::string *errorOut) {
  if (existed != nullptr)
    *existed = false;
  if (documentsDir_.empty()) {
    if (errorOut != nullptr)
      *errorOut = "CrossDaysPersistence requires an explicit documentsDir";
    return false;
  }
  const auto path = GlobalFlagPath();
  std::error_code ec;
  if (!std::filesystem::exists(path, ec)) {
    // Baseline A (virgin/absent GlobalFlag.DAT): start cleanly empty!
    globalFlag_.entries.clear();
    globalFlagDirty_ = false;
    RebuildIndexesFromRaw();
    return true;
  }
  if (existed != nullptr)
    *existed = true;

  std::vector<std::uint8_t> bytes;
  if (!ReadFileBytes(path, &bytes, errorOut))
    return false;
  CrossDaysFlgH parsed;
  if (!CrossDaysPersistenceCodec::ParseFlgH(bytes, &parsed, errorOut))
    return false;
  globalFlag_ = std::move(parsed);
  globalFlagDirty_ = false;
  RebuildIndexesFromRaw();
  return true;
}

bool CrossDaysPersistence::SaveGlobalFlagAtomic(std::string *errorOut) const {
  if (documentsDir_.empty()) {
    if (errorOut != nullptr)
      *errorOut = "CrossDaysPersistence requires an explicit documentsDir";
    return false;
  }
  std::vector<std::uint8_t> bytes;
  if (!CrossDaysPersistenceCodec::SerializeFlgH(globalFlag_, &bytes, errorOut))
    return false;
  const bool ok = WriteFileBytesAtomic(GlobalFlagPath(), bytes, errorOut);
  if (ok) {
    globalFlagDirty_ = false;
  }
  return ok;
}

bool CrossDaysPersistence::FlushGlobalFlagIfDirty(std::string *errorOut) {
  if (!globalFlagDirty_)
    return true;
  return SaveGlobalFlagAtomic(errorOut);
}

bool CrossDaysPersistence::SyncGlobalFlagToSession(
    CrossDaysKtrfSession *session, Kotonoha_KtrfError *errorOut) const {
  if (session == nullptr || !session->IsOpen())
    return false;
  auto &state = session->State();
  for (const auto &sp : unlockedSp_) {
    if (!state.WriteGlobalInt(sp, 1, errorOut))
      return false;
  }
  for (const auto &rep : unlockedRep_) {
    if (!state.WriteGlobalInt(rep, 1, errorOut))
      return false;
  }
  if (!state.WriteGlobalInt("EndClear", endClear_ ? 1 : 0, errorOut) ||
      !state.WriteGlobalInt("AllClear", allClear_ ? 1 : 0, errorOut) ||
      !state.WriteGlobalInt("FLAG_LOGO", flagLogo_ ? 1 : 0, errorOut) ||
      !state.WriteGlobalInt("EndNo", lastEndNo_ >= 0 ? lastEndNo_ : 0,
                            errorOut)) {
    return false;
  }
  return true;
}

bool CrossDaysPersistence::SyncSessionToGlobalFlag(
    const CrossDaysKtrfSession &session) {
  if (!session.IsOpen())
    return false;
  const auto globals = session.State().ExportGlobalIntegers();
  for (const auto &kv : globals) {
    if (kv.first.rfind("SP", 0) == 0 && kv.second != 0) {
      SetCheckpointUnlocked(kv.first, true);
    } else if (kv.first.rfind("REP", 0) == 0 && kv.second != 0) {
      SetReplayUnlocked(kv.first, true);
    } else if (kv.first == "EndClear" && kv.second != 0) {
      UpsertEntry("EndClear", 11, -1);
    } else if (kv.first == "AllClear" && kv.second != 0) {
      UpsertEntry("AllClear", 3, -1);
    } else if (kv.first == "FLAG_LOGO") {
      SetFlagLogo(kv.second != 0);
    } else if (kv.first == "EndNo" && kv.second >= 0 && endClear_) {
      UpsertEntry("EndNo", 3, static_cast<std::int32_t>(kv.second));
    }
  }
  return true;
}

void CrossDaysPersistence::MarkScriptRead(const std::string &sceneKey) {
  if (!sceneKey.empty()) {
    UpsertEntry(sceneKey, 11, -1);
  }
}

bool CrossDaysPersistence::IsScriptRead(const std::string &sceneKey) const {
  return readScripts_.find(sceneKey) != readScripts_.end();
}

void CrossDaysPersistence::SetCheckpointUnlocked(const std::string &spKey,
                                                 bool unlocked) {
  UpsertEntry(spKey, 11, unlocked ? -1 : 0);
}

bool CrossDaysPersistence::IsCheckpointUnlocked(
    const std::string &spKey) const {
  return unlockedSp_.find(spKey) != unlockedSp_.end();
}

void CrossDaysPersistence::SetReplayUnlocked(const std::string &repKey,
                                             bool unlocked) {
  UpsertEntry(repKey, 11, unlocked ? -1 : 0);
}

bool CrossDaysPersistence::IsReplayUnlocked(const std::string &repKey) const {
  return unlockedRep_.find(repKey) != unlockedRep_.end();
}

void CrossDaysPersistence::RegisterEndingUnlocked(int endingCode) {
  if (endingCode < 0 || endingCode >= 23)
    return;
  char keyBuf[32];
  std::snprintf(keyBuf, sizeof(keyBuf), "[End%02d]=\"", endingCode);
  UpsertEntry(keyBuf, 11, -1);
  UpsertEntry("EndClear", 11, -1);
  UpsertEntry("EndNo", 3, endingCode);
  if (unlockedEndings_.size() >= 23u) {
    UpsertEntry("AllClear", 3, -1);
  }
}

bool CrossDaysPersistence::IsEndingUnlocked(int endingCode) const {
  return unlockedEndings_.find(endingCode) != unlockedEndings_.end();
}

void CrossDaysPersistence::SetAllClear(bool cleared) {
  UpsertEntry("AllClear", 3, cleared ? -1 : 0);
}

void CrossDaysPersistence::SetFlagLogo(bool flag) {
  UpsertEntry("FLAG_LOGO", 11, flag ? -1 : 0);
}

CrossDaysGlobalFlagAudit CrossDaysPersistence::ComputeAudit(
    const CrossDaysKtrfSession *session) const {
  CrossDaysGlobalFlagAudit audit{};
  audit.totalEntries = globalFlag_.entries.size();
  audit.scriptKeysTotal = readScripts_.size();
  if (session != nullptr && session->IsOpen() && session->CountedScriptMax() > 0u) {
    audit.countedScriptsMax = session->CountedScriptMax();
    audit.countedScriptsRead = session->CountReadProgressScripts(readScripts_);
  } else {
    audit.countedScriptsMax = 1679u;
    std::size_t counted = 0u;
    for (const auto &k : readScripts_) {
      if (!IsOpeningMovieKey(k))
        ++counted;
    }
    audit.countedScriptsRead = counted;
  }
  audit.extraOpScriptsRead =
      audit.scriptKeysTotal > audit.countedScriptsRead
          ? (audit.scriptKeysTotal - audit.countedScriptsRead)
          : 0u;
  audit.spCheckpointsUnlocked = unlockedSp_.size();
  audit.replayFlagsUnlocked = unlockedRep_.size();
  audit.saveMetadataEntries = saveMetadata_.size();
  audit.endingsUnlockedCount = unlockedEndings_.size();
  audit.endClear = endClear_;
  audit.allClear = allClear_;
  audit.flagLogo = flagLogo_;
  audit.lastEndNo = lastEndNo_;
  audit.progressPercent =
      audit.countedScriptsMax > 0u
          ? (100.0 * static_cast<double>(audit.countedScriptsRead) /
             static_cast<double>(audit.countedScriptsMax))
          : 0.0;
  return audit;
}

bool CrossDaysPersistence::SaveSlotAtomic(
    int slotIndex, const CrossDaysKtrfSession &session,
    const std::string &metadataLabel, std::string *errorOut,
    const std::vector<CrossDaysSLogRecord> &extraHistoryRecords) {
  if (slotIndex < 0 || !session.IsOpen()) {
    if (errorOut != nullptr)
      *errorOut = "invalid save slot index or session is closed";
    return false;
  }
  CrossDaysKtrfScene curScene{};
  Kotonoha_KtrfError err{};
  if (!session.CurrentScene(&curScene, &err)) {
    if (errorOut != nullptr)
      *errorOut = err.message;
    return false;
  }

  CrossDaysSLog slog;
  CrossDaysSLogRecord mainRec;
  mainRec.tag = 1;
  mainRec.name = CrossDaysPersistenceCodec::Utf8ToU16(curScene.sceneKey);
  // Exact CrossDays.exe FUN_0041bfd0 + RouteProc.dll _GetVersionToRoute@0:
  // tag-1 route version float MUST equal 1.0f (0x3f800000) or retail rejects.
  mainRec.floatBits = kRetailRouteVersionBits;
  const auto sessionInts = session.State().ExportSessionIntegers();
  for (const auto &kv : sessionInts) {
    CrossDaysFlgHEntry fe;
    fe.key = CrossDaysPersistenceCodec::Utf8ToU16(kv.first);
    fe.identifier = -1;
    fe.type = 3;
    fe.integer = static_cast<std::int32_t>(kv.second);
    mainRec.flags.entries.push_back(std::move(fe));
  }
  slog.records.push_back(std::move(mainRec));
  std::map<std::u16string, CrossDaysSLogRecord> tag3Tree;
  for (const auto &record : session.PersistedSpRecords()) {
    if (record.tag == 3)
      tag3Tree.insert_or_assign(record.secondary, record);
  }
  for (const auto &hist : extraHistoryRecords) {
    // CrossDays.exe 1.00a FUN_0041bfd0 accepts only tag 1 and tag 3.
    // Keep the generic codec's tag-4 support for structural inspection, but
    // never emit this unrecognized extension in a retail-compatible save.
    if (hist.tag == 3) {
      tag3Tree.insert_or_assign(hist.secondary, hist);
    }
  }
  // Retail manager+0x28 is an RB tree ordered by basic_string operator<.
  // Serialize the checkpoint bank in that exact lexical order.
  for (const auto &entry : tag3Tree)
    slog.records.push_back(entry.second);

  std::vector<std::uint8_t> bytes;
  if (!CrossDaysPersistenceCodec::SerializeSLog(slog, &bytes, errorOut))
    return false;
  if (!WriteFileBytesAtomic(SaveSlotPath(slotIndex), bytes, errorOut))
    return false;

  char metaKey[64];
  std::snprintf(metaKey, sizeof(metaKey), "FILMEngine/SaveFile00%d", slotIndex);
  UpsertEntry(metaKey, 8, 0,
              metadataLabel.empty() ? curScene.sceneKey : metadataLabel);
  return true;
}

bool CrossDaysPersistence::LoadSlot(int slotIndex,
                                    CrossDaysKtrfSession *session,
                                    CrossDaysSaveSlotSummary *outSummary,
                                    std::string *errorOut) const {
  if (slotIndex < 0 || session == nullptr || !session->IsOpen()) {
    if (errorOut != nullptr)
      *errorOut = "invalid load slot index or session is closed";
    return false;
  }
  const auto path = SaveSlotPath(slotIndex);
  std::vector<std::uint8_t> bytes;
  if (!ReadFileBytes(path, &bytes, errorOut))
    return false;
  CrossDaysSLog slog;
  if (!CrossDaysPersistenceCodec::ParseSLog(bytes, &slog, errorOut))
    return false;

  const CrossDaysSLogRecord *mainRec = nullptr;
  std::size_t historyCount = 0u;
  for (const auto &rec : slog.records) {
    if (rec.tag == 1) {
      // Retail 0x41bfd0 consumes every tag-1 record in vector order. Each is
      // a full FlgH snapshot; the final record therefore defines the loaded
      // script/state after the sequential applications.
      mainRec = &rec;
    } else if (rec.tag == 3) {
      ++historyCount;
    }
  }
  if (mainRec == nullptr) {
    if (errorOut != nullptr)
      *errorOut = "SLog save lacks tag-1 main scene record";
    return false;
  }
  // Exact CrossDays.exe FUN_0041bfd0 route version check: retail strictly
  // requires 1.0f (0x3f800000). For backward QA compatibility we apply a
  // legacy_identification_heuristic allowing 0.0f (0u) ONLY when the payload
  // carries valid ROOT and SCENE integer entries and no retail tag=4 records
  // (explicitly a structural heuristic, NOT proof of historical provenance);
  // arbitrary/empty/unidentified 0.0f files and any other version are rejected.
  for (const auto &rec : slog.records) {
    if (rec.tag == 4) {
      if (errorOut != nullptr)
        *errorOut = "SLog tag 4 is unsupported by the Cross Days 1.00a loader";
      return false;
    }
  }
  if (mainRec->floatBits != kRetailRouteVersionBits) {
    bool identifiableLegacyExperimental = false;
    if (mainRec->floatBits == 0u && mainRec->flags.entries.size() >= 2u) {
      bool hasRoot = false;
      bool hasScene = false;
      for (const auto &fe : mainRec->flags.entries) {
        if (fe.type == 3 || fe.type == 11) {
          const std::string k = CrossDaysPersistenceCodec::U16ToUtf8(fe.key);
          if (k == "ROOT" && fe.integer >= 0 && fe.integer <= 30)
            hasRoot = true;
          else if (k == "SCENE" && fe.integer >= 0)
            hasScene = true;
        }
      }
      identifiableLegacyExperimental = hasRoot && hasScene;
    }
    if (!identifiableLegacyExperimental) {
      if (errorOut != nullptr)
        *errorOut = "SLog tag-1 route version mismatch (expected 1.0f)";
      return false;
    }
  }

  const std::string sceneKey =
      CrossDaysPersistenceCodec::U16ToUtf8(mainRec->name);
  CrossDaysKtrfScene targetScene{};
  Kotonoha_KtrfError err{};
  if (!session->ResolveSceneKey(sceneKey, &targetScene, &err)) {
    if (errorOut != nullptr)
      *errorOut = err.message;
    return false;
  }

  // Original 0x41bfd0 restores the flag table (0x414080) and then loads
  // the named script (0x412e40) independently. RouteProc's route 18 scene
  // 85 can return the SAME F08 script with SCENE=87 or 88; those are
  // distinct physical KTRF nodes with different outgoing transitions.
  // ResolveSceneKey alone intentionally prefers the canonical node.
  int route = 0, scene = 0;
  bool hasRoot = false, hasScene = false;
  for (const auto &fe : mainRec->flags.entries) {
    if (fe.type != 3 && fe.type != 11)
      continue;
    if (fe.key == u"ROOT") {
      route = fe.integer;
      hasRoot = true;
    } else if (fe.key == u"SCENE") {
      scene = fe.integer;
      hasScene = true;
    }
  }
  if (hasRoot && hasScene && route >= 0 && scene >= 0) {
    CrossDaysKtrfScene coordinateScene{};
    Kotonoha_KtrfError ignored{};
    if (session->ResolveCoordinate(route, scene, &coordinateScene, &ignored) &&
        coordinateScene.sceneKey == sceneKey) {
      targetScene = std::move(coordinateScene);
    } else {
      // A variant's resource key differs from the normal coordinate's
      // script. Match the exact authored physical coordinate AND resource.
      // Do not substitute the normal coordinate's different script.
      char prefix[64];
      std::snprintf(prefix, sizeof(prefix), "cd:node:r%02d:s%03d:var_", route, scene);
      const auto *nodes = Kotonoha_KtrfFindSection(session->Document(), "NODE");
      if (nodes) {
        for (std::uint32_t i = 0; i < nodes->item_count; ++i) {
          Kotonoha_KtrfNode node{};
          Kotonoha_KtrfNodeView view{};
          const char *id = nullptr;
          std::size_t length = 0;
          if (!Kotonoha_KtrfGetNode(session->Document(), i, &node, &ignored) ||
              !Kotonoha_KtrfGetString(session->Document(), node.id_str, &id, &length, &ignored) ||
              std::string(id, length).rfind(prefix, 0) != 0 ||
              !Kotonoha_KtrfGetNodeView(session->Adapter(), i, &view, &ignored) ||
              view.kind != KOTONOHA_KTRF_NODE_SCENE || !view.scene_key ||
              std::string(view.scene_key, view.scene_key_length) != sceneKey)
            continue;
          targetScene.nodeIndex = i;
          break;
        }
      }
    }
  }

  // Transactional snapshot in case restoration fails mid-way
  CrossDaysStateStore::Snapshot before{};
  if (!session->State().Capture(&before, &err)) {
    if (errorOut != nullptr)
      *errorOut = err.message;
    return false;
  }
  if (!session->State().ClearSessionVariables(&err)) {
    if (errorOut != nullptr)
      *errorOut = err.message;
    return false;
  }

  for (const auto &fe : mainRec->flags.entries) {
    if (!session->State().ApplyPersistedFlag(fe, &err)) {
      Kotonoha_KtrfError ignored{};
      (void)session->State().Restore(before, &ignored);
      if (errorOut != nullptr)
        *errorOut = err.message;
      return false;
    }
  }

  auto resolveCheckpointScene = [&](const std::string &key, int r, int s,
                                    CrossDaysKtrfScene *resolved) -> bool {
    if (resolved == nullptr || r < 0 || s < 0)
      return false;
    Kotonoha_KtrfError ignored{};
    CrossDaysKtrfScene coordinate{};
    if (session->ResolveCoordinate(r, s, &coordinate, &ignored) &&
        coordinate.sceneKey == key) {
      *resolved = std::move(coordinate);
      return true;
    }
    // A scene key may identify multiple physical KTRF variants (F08 is a
    // proven example). Resolve the exact coordinate + resource, never the
    // canonical name-only node.
    char prefix[64];
    std::snprintf(prefix, sizeof(prefix), "cd:node:r%02d:s%03d:var_", r, s);
    const auto *nodes = Kotonoha_KtrfFindSection(session->Document(), "NODE");
    if (nodes == nullptr)
      return false;
    bool found = false;
    for (std::uint32_t i = 0u; i < nodes->item_count; ++i) {
      Kotonoha_KtrfNode node{};
      Kotonoha_KtrfNodeView view{};
      const char *id = nullptr;
      std::size_t length = 0u;
      if (!Kotonoha_KtrfGetNode(session->Document(), i, &node, &ignored) ||
          !Kotonoha_KtrfGetString(session->Document(), node.id_str, &id,
                                  &length, &ignored) ||
          std::string(id, length).rfind(prefix, 0u) != 0u ||
          !Kotonoha_KtrfGetNodeView(session->Adapter(), i, &view, &ignored) ||
          view.kind != KOTONOHA_KTRF_NODE_SCENE || view.scene_key == nullptr ||
          std::string(view.scene_key, view.scene_key_length) != key)
        continue;
      if (found)
        return false;
      resolved->nodeIndex = i;
      resolved->resourceIndex = view.resource_index;
      resolved->route = r;
      resolved->scene = s;
      resolved->episode = CrossDaysComputeEpisode(r, s);
      resolved->sceneKey = key;
      resolved->orsLogicalPath = "Script/" + key +
                                 CrossDaysKtrfRuntimeProfile().assetExtension;
      found = true;
    }
    return found;
  };

  // Tag-3 is the RouteMap SP tree, not the ordinary StepBack stack. The retail
  // loader rebuilds a keyed RB tree; keep its records separately so a RouteMap
  // jump can apply that record's FlgH and erase selected+successors without
  // bypassing CDBK's normal Back fallback.
  std::vector<CrossDaysSLogRecord> persistedSpRecords;
  std::vector<CrossDaysKtrfSession::PersistedSpCheckpoint> persistedTargets;
  std::map<std::u16string, CrossDaysSLogRecord> normalizedSpRecords;
  for (const auto &rec : slog.records) {
    if (rec.tag != 3)
      continue;
    normalizedSpRecords.insert_or_assign(rec.secondary, rec);
  }
  persistedSpRecords.reserve(normalizedSpRecords.size());
  for (const auto &kv : normalizedSpRecords) {
    const auto &record = kv.second;
    persistedSpRecords.push_back(record);
    if (!IsPersistedSpIndex(record.secondary))
      continue; // Keep opaque keys for lossless re-save; not UI-restorable.
    int checkpointRoute = -1;
    int checkpointScene = -1;
    for (const auto &fe : record.flags.entries) {
      if (fe.type != 3 && fe.type != 11)
        continue;
      const std::string symbol =
          CrossDaysPersistenceCodec::U16ToUtf8(fe.key);
      if (symbol == "ROOT")
        checkpointRoute = fe.integer;
      else if (symbol == "SCENE")
        checkpointScene = fe.integer;
    }
    if (checkpointRoute < 0 || checkpointScene < 0)
      continue;
    const std::string checkpointKey =
        CrossDaysPersistenceCodec::U16ToUtf8(record.name);
    CrossDaysKtrfScene checkpointSceneTarget{};
    if (!resolveCheckpointScene(checkpointKey, checkpointRoute,
                                checkpointScene, &checkpointSceneTarget))
      continue; // Preserve unresolved retail records opaquely.
    CrossDaysKtrfSession::PersistedSpCheckpoint checkpoint;
    checkpoint.key = CrossDaysPersistenceCodec::U16ToUtf8(record.secondary);
    checkpoint.record = record;
    checkpoint.scene = std::move(checkpointSceneTarget);
    persistedTargets.push_back(std::move(checkpoint));
  }

  // Exact CrossDays.exe FUN_004145b0: reset BackSel=-1 after LoadSlot.
  (void)session->State().WriteSessionInt("BackSel", -1, &err);
  if (!session->ActivateNode(targetScene.nodeIndex, route, scene, &targetScene,
                             &err)) {
    Kotonoha_KtrfError ignored{};
    (void)session->State().Restore(before, &ignored);
    if (errorOut != nullptr)
      *errorOut = err.message;
    return false;
  }

  // Replace unrelated live Back history only after the main state is active;
  // SLog tag-3 remains a separate RouteMap checkpoint bank.
  session->BackRules().Clear();
  session->ReplacePersistedSpCheckpoints(std::move(persistedSpRecords),
                                         std::move(persistedTargets));

  if (outSummary != nullptr) {
    outSummary->slotIndex = slotIndex;
    outSummary->occupied = true;
    outSummary->sceneKey = targetScene.sceneKey;
    outSummary->route = route;
    outSummary->scene = scene;
    outSummary->episode = CrossDaysComputeEpisode(route, scene);
    outSummary->routeVersionBits = mainRec->floatBits;
    outSummary->historyRecordCount = historyCount;
    outSummary->saveFilePath = path;
    char metaKey[64];
    std::snprintf(metaKey, sizeof(metaKey), "FILMEngine/SaveFile00%d",
                  slotIndex);
    const auto it = saveMetadata_.find(metaKey);
    if (it != saveMetadata_.end()) {
      outSummary->metadataString = it->second;
    }
  }
  return true;
}

std::vector<CrossDaysSaveSlotSummary>
CrossDaysPersistence::ListSaveSlots(int maxSlots) const {
  std::vector<CrossDaysSaveSlotSummary> list;
  list.reserve(static_cast<std::size_t>(maxSlots > 0 ? maxSlots : 0));
  for (int i = 0; i < maxSlots; ++i) {
    CrossDaysSaveSlotSummary summary;
    summary.slotIndex = i;
    summary.saveFilePath = SaveSlotPath(i);
    char metaKey[64];
    std::snprintf(metaKey, sizeof(metaKey), "FILMEngine/SaveFile00%d", i);
    const auto it = saveMetadata_.find(metaKey);
    if (it != saveMetadata_.end()) {
      summary.metadataString = it->second;
    }
    std::error_code ec;
    if (std::filesystem::exists(summary.saveFilePath, ec)) {
      std::vector<std::uint8_t> bytes;
      CrossDaysSLog slog;
      if (ReadFileBytes(summary.saveFilePath, &bytes) &&
          CrossDaysPersistenceCodec::ParseSLog(bytes, &slog)) {
        for (const auto &rec : slog.records) {
          if (rec.tag == 1) {
            // LoadSlot consumes every tag-1 in order and the final one defines
            // the active scene/state. Slot preview must expose that same record
            // so a prepared ORS is never staged for an earlier legacy tag-1.
            summary.occupied = true;
            summary.sceneKey = CrossDaysPersistenceCodec::U16ToUtf8(rec.name);
            summary.routeVersionBits = rec.floatBits;
            for (const auto &fe : rec.flags.entries) {
              const std::string k =
                  CrossDaysPersistenceCodec::U16ToUtf8(fe.key);
              if (k == "ROOT")
                summary.route = fe.integer;
              else if (k == "SCENE")
                summary.scene = fe.integer;
            }
            summary.episode =
                CrossDaysComputeEpisode(summary.route, summary.scene);
          } else if (rec.tag == 3) {
            ++summary.historyRecordCount;
          }
        }
      }
    }
    list.push_back(std::move(summary));
  }
  return list;
}

bool CrossDaysPersistence::LoadConfigDat(CrossDaysConfigData *out,
                                         bool *existed,
                                         std::string *errorOut) const {
  if (existed != nullptr)
    *existed = false;
  if (out == nullptr || configDir_.empty()) {
    if (errorOut != nullptr)
      *errorOut = "invalid Config.DAT output pointer or empty configDir";
    return false;
  }
  const auto path = ConfigDatPath();
  std::error_code ec;
  const auto parentStatus = std::filesystem::status(configDir_, ec);
  if (ec == std::errc::no_such_file_or_directory)
    ec.clear();
  if (ec) {
    if (errorOut != nullptr)
      *errorOut = "failed to inspect Config.DAT directory: " + ec.message();
    return false;
  }
  if (std::filesystem::exists(parentStatus) &&
      !std::filesystem::is_directory(parentStatus)) {
    if (errorOut != nullptr)
      *errorOut = "Config.DAT parent path is not a directory";
    return false;
  }
  const bool configExists = std::filesystem::exists(path, ec);
  if (ec == std::errc::no_such_file_or_directory)
    ec.clear();
  if (ec) {
    if (errorOut != nullptr)
      *errorOut = "failed to inspect Config.DAT: " + ec.message();
    return false;
  }
  if (!configExists) {
    out->values.clear();
    return true;
  }
  if (existed != nullptr)
    *existed = true;
  std::vector<std::uint8_t> bytes;
  if (!ReadFileBytes(path, &bytes, errorOut))
    return false;
  return CrossDaysPersistenceCodec::ParseConfigDat(bytes, out, errorOut);
}

bool CrossDaysPersistence::SaveConfigDatAtomic(
    const CrossDaysConfigData &config, std::string *errorOut) const {
  if (configDir_.empty()) {
    if (errorOut != nullptr)
      *errorOut = "CrossDaysPersistence requires an explicit configDir";
    return false;
  }
  // Config.DAT is an extensible retail key/value store. Runtime option
  // serialization only knows the keys implemented by this port, so replacing
  // the file with that partial view would silently erase keys owned by the
  // retail menu or future/unknown extensions. Merge known updates over the
  // existing raw map. If an existing file cannot be parsed, fail closed and
  // leave it untouched rather than replacing potentially valuable settings.
  CrossDaysConfigData merged;
  if (!LoadConfigDat(&merged, nullptr, errorOut))
    return false;
  for (const auto &entry : config.values)
    merged.values[entry.first] = entry.second;

  std::vector<std::uint8_t> bytes;
  if (!CrossDaysPersistenceCodec::SerializeConfigDat(merged, &bytes, errorOut))
    return false;
  return WriteFileBytesAtomic(ConfigDatPath(), bytes, errorOut);
}

void CrossDaysPersistence::OnSceneStarted(
    std::string_view /*scriptLogicalPath*/) {
  // Exact CrossDays.exe FUN_00417510: retail NEVER marks a scene read on
  // entry. Scenes become read ONLY upon normal forward completion when not in
  // Replay or Back/Rewind mode (see OnSceneCompleted).
}

void CrossDaysPersistence::OnSceneCompleted(
    std::string_view scriptLogicalPath,
    const CrossDaysSceneTransition &tr) {
  if (replayReadSuppression_ || tr.kind == SceneTransitionKind::None)
    return;
  const std::string key = NormalizeScriptKeyFromPath(scriptLogicalPath);
  if (!key.empty()) {
    MarkScriptRead(key);
  }
}

} // namespace CrossDays
