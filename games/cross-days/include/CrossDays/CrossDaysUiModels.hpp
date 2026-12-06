#pragma once

#include <CrossDays/CrossDaysEnglishUiPrototype.hpp>
#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace CrossDays {

struct ReplayGalleryItem {
  std::string flagKey;   // e.g. "REP03_3A_Y00"
  std::string sceneKey;  // primary first scene in playlist e.g. "03/R3-3A-Y00"
  std::vector<std::string> playlist; // exact SystemMenu.dll multi-scene R3/R4 sequence
  int episode = 3;
  bool unlocked = false;
};

struct RouteMapCheckpointItem {
  std::string spKey; // "SP100" .. "SP417"
  int spNumber = 0;
  int episode = 1;
  bool unlocked = false;
};

struct EndingCatalogItem {
  int endingCode = 0; // 0..22 matching ENDLIST.INI Ending01..Ending23
  std::string titleBgAsset;
  bool unlocked = false;
};

struct BackLogEntry {
  std::string sceneKey;
  std::size_t eventOrdinal = 0u;
  std::string canonicalSpeakerId;
  std::string textUtf8;
  bool isChoice = false;
  std::string voiceAssetId;
};

// Real persistence-backed UI models (A4-M4C) replacing placeholder mocks where
// proven backend implementations exist. NEVER fakes unlocks or progress.
class CrossDaysUiModels final {
public:
  // Canonical 30 Replay keys verified in REF-DLL-ROUTE-385K, SystemMenu.dll,
  // and preserved GlobalFlag.DAT.
  static const std::vector<std::string> &CanonicalReplayKeys();

  // Exact 30 -> 54 R3/R4 Replay playlists extracted from SystemMenu.dll.
  static const std::map<std::string, std::vector<std::string>> &
  CanonicalReplayPlaylists();

  // Canonical 77 RouteMap SP keys verified in REF-DLL-ROUTE-385K and preserved
  // GlobalFlag.DAT.
  static const std::vector<std::string> &CanonicalSpKeys();

  // Canonical 23 Endings from Ini.GPK ENDLIST.INI (0..22).
  static const std::vector<std::string> &CanonicalEndingAssets();

  static std::vector<ReplayGalleryItem>
  BuildReplayModel(const CrossDaysPersistence &persistence);

  static std::vector<RouteMapCheckpointItem>
  BuildRouteMapModel(const CrossDaysPersistence &persistence);

  static std::vector<EndingCatalogItem>
  BuildEndingsModel(const CrossDaysPersistence &persistence);

  static CrossDaysConfigData
  OptionsToConfigDat(const CrossDaysUiOptionsState &options,
                     bool autoMode = false);
  static CrossDaysUiOptionsState
  ConfigDatToOptions(const CrossDaysConfigData &config,
                     bool *autoMode = nullptr);

  void AppendBackLog(BackLogEntry entry);
  // Retail SLog maps each script key to the BackLog row count captured when
  // that script starts; revisiting it truncates rows from the abandoned branch.
  void BeginBackLogScene(const std::string &sceneKey,
                         bool truncateIfSeen = false);
  void ClearBackLog();
  const std::vector<BackLogEntry> &BackLog() const noexcept { return backLog_; }

private:
  static constexpr std::size_t kMaxBackLogEntries = 512u;
  std::vector<BackLogEntry> backLog_;
  std::map<std::string, std::size_t> backLogSceneCursors_;
};

} // namespace CrossDays
