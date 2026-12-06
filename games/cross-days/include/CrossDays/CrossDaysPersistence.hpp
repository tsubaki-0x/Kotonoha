#pragma once

#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>
#include <CrossDays/CrossDaysSceneContracts.hpp>

#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

namespace CrossDays {

struct CrossDaysSaveSlotSummary {
  int slotIndex = -1;
  bool occupied = false;
  std::string sceneKey;
  int route = -1;
  int scene = -1;
  int episode = 0;
  std::uint32_t routeVersionBits = 0x3f800000u; // 1.0f (_GetVersionToRoute@0)
  std::size_t historyRecordCount = 0u;          // SLog tag=3 count
  std::string metadataString;
  std::filesystem::path saveFilePath;
};

struct CrossDaysGlobalFlagAudit {
  std::size_t totalEntries = 0u;
  std::size_t scriptKeysTotal = 0u;
  std::size_t countedScriptsRead = 0u;
  std::size_t countedScriptsMax = 1679u;
  std::size_t extraOpScriptsRead = 0u;
  std::size_t spCheckpointsUnlocked = 0u;
  std::size_t replayFlagsUnlocked = 0u;
  std::size_t saveMetadataEntries = 0u;
  std::size_t endingsUnlockedCount = 0u;
  bool endClear = false;
  bool allClear = false;
  bool flagLogo = false;
  int lastEndNo = -1;
  double progressPercent = 0.0;
};

// Isolated Cross Days persistence service (A4-M4C, REQ-002).
// ALWAYS requires explicit disposable documentsDir and configDir; refuses to
// operate without explicit isolation paths and NEVER writes to retail game
// installations or forensic GlobalFlag copies. All file writes are atomic
// (write-to-temp + flush + rename).
class CrossDaysPersistence final : public CrossDaysPersistenceBoundary {
public:
  CrossDaysPersistence(std::filesystem::path documentsDir,
                       std::filesystem::path configDir);

  const std::filesystem::path &DocumentsDir() const noexcept {
    return documentsDir_;
  }
  const std::filesystem::path &ConfigDir() const noexcept { return configDir_; }
  std::filesystem::path GlobalFlagPath() const;
  std::filesystem::path SaveSlotPath(int slotIndex) const;
  std::filesystem::path ConfigDatPath() const;

  static constexpr int kRetailMaxSaveSlots = 100; // 10 pages x 10 slots (SystemMenu.dll 0x100083d0)
  static constexpr int kSaveSlotsPerPage = 10;
  static constexpr int kSavePageCount = 10;
  static constexpr std::uint32_t kRetailRouteVersionBits =
      0x3f800000u; // 1.0f (RouteProc.dll _GetVersionToRoute@0 0x10002780)

  void SetReplayReadSuppression(bool suppress) noexcept {
    replayReadSuppression_ = suppress;
  }
  bool IsReplayReadSuppressionActive() const noexcept {
    return replayReadSuppression_;
  }

  // GlobalFlag.DAT (FlgH) load/save/sync + dirty-flag flush (A5-C)
  bool LoadGlobalFlagFromDisk(bool *existed = nullptr,
                              std::string *errorOut = nullptr);
  bool SaveGlobalFlagAtomic(std::string *errorOut = nullptr) const;
  bool FlushGlobalFlagIfDirty(std::string *errorOut = nullptr);
  bool IsGlobalFlagDirty() const noexcept { return globalFlagDirty_; }
  void MarkGlobalFlagDirty() noexcept { globalFlagDirty_ = true; }
  bool SyncGlobalFlagToSession(CrossDaysKtrfSession *session,
                               Kotonoha_KtrfError *errorOut = nullptr) const;
  bool SyncSessionToGlobalFlag(const CrossDaysKtrfSession &session);

  // Explicit state mutators (never invent unlocks!)
  void MarkScriptRead(const std::string &sceneKey);
  bool IsScriptRead(const std::string &sceneKey) const;
  void SetCheckpointUnlocked(const std::string &spKey, bool unlocked);
  bool IsCheckpointUnlocked(const std::string &spKey) const;
  void SetReplayUnlocked(const std::string &repKey, bool unlocked);
  bool IsReplayUnlocked(const std::string &repKey) const;
  void RegisterEndingUnlocked(int endingCode);
  bool IsEndingUnlocked(int endingCode) const;
  void SetAllClear(bool cleared);
  void SetFlagLogo(bool flag);

  // Exact audit against either a bound KTRF session (1,679 counted scripts) or
  // explicit counted-script set.
  CrossDaysGlobalFlagAudit
  ComputeAudit(const CrossDaysKtrfSession *session = nullptr) const;

  // Save/Load slots (Save/SaveFile00%d.DAT using SLog)
  bool SaveSlotAtomic(
      int slotIndex, const CrossDaysKtrfSession &session,
      const std::string &metadataLabel, std::string *errorOut = nullptr,
      const std::vector<CrossDaysSLogRecord> &extraHistoryRecords = {});
  bool LoadSlot(int slotIndex, CrossDaysKtrfSession *session,
                CrossDaysSaveSlotSummary *outSummary = nullptr,
                std::string *errorOut = nullptr) const;
  std::vector<CrossDaysSaveSlotSummary>
  ListSaveSlots(int maxSlots = kRetailMaxSaveSlots) const;

  // Config.DAT (DFLT + zlib)
  bool LoadConfigDat(CrossDaysConfigData *out, bool *existed = nullptr,
                     std::string *errorOut = nullptr) const;
  bool SaveConfigDatAtomic(const CrossDaysConfigData &config,
                           std::string *errorOut = nullptr) const;

  // CrossDaysPersistenceBoundary implementation
  bool IsReadOnly() const noexcept override { return documentsDir_.empty(); }
  void OnSceneStarted(std::string_view scriptLogicalPath) override;
  void OnSceneCompleted(std::string_view scriptLogicalPath,
                        const CrossDaysSceneTransition &tr) override;

  const CrossDaysFlgH &RawGlobalFlag() const noexcept { return globalFlag_; }
  const std::unordered_set<std::string> &ReadScriptKeys() const noexcept {
    return readScripts_;
  }
  const std::set<std::string> &UnlockedCheckpoints() const noexcept {
    return unlockedSp_;
  }
  const std::set<std::string> &UnlockedReplays() const noexcept {
    return unlockedRep_;
  }

  static bool ReadFileBytes(const std::filesystem::path &path,
                            std::vector<std::uint8_t> *out,
                            std::string *errorOut = nullptr);
  static bool WriteFileBytesAtomic(const std::filesystem::path &path,
                                   const std::vector<std::uint8_t> &bytes,
                                   std::string *errorOut = nullptr);

private:
  void RebuildIndexesFromRaw();
  void UpsertEntry(const std::string &keyUtf8, std::int32_t type,
                   std::int32_t intVal, const std::string &strVal = "");

  std::filesystem::path documentsDir_;
  std::filesystem::path configDir_;
  CrossDaysFlgH globalFlag_;
  std::unordered_set<std::string> readScripts_;
  std::set<std::string> unlockedSp_;
  std::set<std::string> unlockedRep_;
  std::set<int> unlockedEndings_;
  std::map<std::string, std::string> saveMetadata_;
  bool endClear_ = false;
  bool allClear_ = false;
  bool flagLogo_ = false;
  int lastEndNo_ = -1;
  bool replayReadSuppression_ = false;
  mutable bool globalFlagDirty_ = false;
};

} // namespace CrossDays
