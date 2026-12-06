#include <CrossDays/CrossDaysUiModels.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace CrossDays {

const std::vector<std::string> &CrossDaysUiModels::CanonicalReplayKeys() {
  static const std::vector<std::string> keys = {
      "REP03_3A_Y00",  "REP03_3B_W01",  "REP03_3R_V02",  "REP03_3R_V04",
      "REP03_3R_V05",  "REP03_3S_Y07",  "REP03_3S_Y08",  "REP03_3Y_Y01",
      "REP04_3Y_Q07",  "REP04_3Y_U01",  "REP04_3Y_U18",  "REP04_4A_X00",
      "REP04_4A_Y00",  "REP04_4A_Y01",  "REP04_4A_Y07A", "REP04_4A_Y07B",
      "REP04_4B_W00",  "REP04_4B_X00",  "REP04_4B_Y00",  "REP04_4H_V02",
      "REP04_4H_Y20",  "REP04_4K_A00",  "REP04_4S_X00",  "REP04_4S_Y08",
      "REP04_4Y_N00",  "REP04_4Y_O00",  "REP04_4Y_U20A", "REP04_4Y_U20B",
      "REP04_4Y_X00",  "REP04_4Y_Y00",
  };
  return keys;
}

const std::vector<std::string> &CrossDaysUiModels::CanonicalSpKeys() {
  static const std::vector<std::string> keys = {
      "SP100", "SP101", "SP102", "SP103", "SP104", "SP105", "SP106", "SP107",
      "SP108", "SP109", "SP110", "SP111", "SP112", "SP200", "SP201", "SP202",
      "SP203", "SP204", "SP205", "SP206", "SP207", "SP208", "SP209", "SP210",
      "SP211", "SP212", "SP213", "SP214", "SP215", "SP216", "SP217", "SP218",
      "SP219", "SP220", "SP300", "SP301", "SP302", "SP303", "SP304", "SP305",
      "SP306", "SP307", "SP308", "SP309", "SP310", "SP311", "SP312", "SP313",
      "SP314", "SP315", "SP316", "SP317", "SP318", "SP319", "SP320", "SP321",
      "SP322", "SP323", "SP324", "SP400", "SP401", "SP402", "SP403", "SP404",
      "SP405", "SP406", "SP407", "SP408", "SP409", "SP410", "SP411", "SP412",
      "SP413", "SP414", "SP415", "SP416", "SP417",
  };
  return keys;
}

const std::vector<std::string> &CrossDaysUiModels::CanonicalEndingAssets() {
  static const std::vector<std::string> assets = {
      "System/Title/end_03-Y0-J01.png",  "System/Title/end_04-S-Y08.png",
      "System/Title/end_03-03-B24.png",  "System/Title/end_03-03-C22.png",
      "System/Title/end_03-04-A05.png",  "System/Title/end_03-04-M04.png",
      "System/Title/end_03-B-R03.png",   "System/Title/end_04-S-W01.png",
      "System/Title/end_03-R-U00.png",   "System/Title/end_03-07-B08.png",
      "System/Title/end_04-A-W00.png",   "System/Title/end_04-A-X00.png",
      "System/Title/end_04-A0-H06.png",  "System/Title/end_04-A0-L02.png",
      "System/Title/end_04-Y0-D34.png",  "System/Title/end_04-Y-Q06.png",
      "System/Title/end_04-Y-N03.png",   "System/Title/end_04-Y-M02.png",
      "System/Title/end_04-Y-N02.png",   "System/Title/end_04-Y-L07B.png",
      "System/Title/end_04-C-X00.png",   "System/Title/end_04-Y-P00.png",
      "System/Title/end_03-R-V13.png",
  };
  return assets;
}

const std::map<std::string, std::vector<std::string>> &
CrossDaysUiModels::CanonicalReplayPlaylists() {
  // Exact 30 -> 54 R3/R4 script playlists from SystemMenu.dll (0x1ae68..0x1b794).
  static const std::map<std::string, std::vector<std::string>> playlists = {
      {"REP03_3A_Y00", {"03/R3-3A-Y00", "03/R3-3A-Y01"}},
      {"REP03_3B_W01", {"03/R3-3B-W01", "03/R3-3B-W02", "03/R3-3B-W03"}},
      {"REP03_3R_V02", {"03/R3-3R-V02"}},
      {"REP03_3R_V04", {"03/R3-3R-V04"}},
      {"REP03_3R_V05",
       {"03/R3-3R-V05", "03/R3-3R-V06", "03/R3-3R-V07", "03/R3-3R-V08",
        "03/R3-3R-V09", "03/R3-3R-V10", "03/R3-3R-V11", "03/R3-3R-V12"}},
      {"REP03_3S_Y07", {"03/R3-3S-Y07"}},
      {"REP03_3S_Y08", {"03/R3-3S-Y08"}},
      {"REP03_3Y_Y01",
       {"03/R3-3Y-Y01", "03/R3-3Y-Y02", "03/R3-3Y-Y03", "03/R3-3Y-Y04"}},
      {"REP04_3Y_Q07", {"04/R4-3Y-Q07"}},
      {"REP04_3Y_U01", {"04/R4-3Y-U01"}},
      {"REP04_3Y_U18", {"04/R4-3Y-U18", "04/R4-3Y-U19"}},
      {"REP04_4A_X00", {"04/R4-4A-X00"}},
      {"REP04_4A_Y00", {"04/R4-4A-Y00"}},
      {"REP04_4A_Y01", {"04/R4-4A-Y01"}},
      {"REP04_4A_Y07A", {"04/R4-4A-Y07", "04/R4-4A-Y08", "04/R4-4A-Y10"}},
      {"REP04_4A_Y07B", {"04/R4-4A-Y07", "04/R4-4A-Y09", "04/R4-4A-Y10"}},
      {"REP04_4B_W00", {"04/R4-4B-W00", "04/R4-4B-W01"}},
      {"REP04_4B_X00", {"04/R4-4B-X00"}},
      {"REP04_4B_Y00", {"04/R4-4B-Y00"}},
      {"REP04_4H_V02", {"04/R4-4H-V02"}},
      {"REP04_4H_Y20", {"04/R4-4H-Y20"}},
      {"REP04_4K_A00", {"04/R4-4K-A00"}},
      {"REP04_4S_X00",
       {"04/R4-4S-X00", "04/R4-4S-W00", "04/R4-4S-X01", "04/R4-4S-W01"}},
      {"REP04_4S_Y08", {"04/R4-4S-Y08"}},
      {"REP04_4Y_N00", {"04/R4-4Y-N00", "04/R4-4Y-N01", "04/R4-4Y-N02"}},
      {"REP04_4Y_O00", {"04/R4-4Y-O00"}},
      {"REP04_4Y_U20A", {"04/R4-4Y-U20", "04/R4-4Y-U21", "04/R4-4Y-U23"}},
      {"REP04_4Y_U20B", {"04/R4-4Y-U20", "04/R4-4Y-U21", "04/R4-4Y-U22"}},
      {"REP04_4Y_X00", {"04/R4-4Y-X00"}},
      {"REP04_4Y_Y00", {"04/R4-4Y-Y00"}},
  };
  return playlists;
}

std::vector<ReplayGalleryItem>
CrossDaysUiModels::BuildReplayModel(const CrossDaysPersistence &persistence) {
  std::vector<ReplayGalleryItem> items;
  const auto &keys = CanonicalReplayKeys();
  const auto &playlists = CanonicalReplayPlaylists();
  items.reserve(keys.size());
  for (const auto &k : keys) {
    ReplayGalleryItem item;
    item.flagKey = k;
    item.episode = (k.rfind("REP04_", 0) == 0) ? 4 : 3;
    const auto it = playlists.find(k);
    if (it != playlists.end() && !it->second.empty()) {
      item.playlist = it->second;
      item.sceneKey = it->second.front();
    }
    item.unlocked = persistence.IsReplayUnlocked(k);
    items.push_back(std::move(item));
  }
  return items;
}

std::vector<RouteMapCheckpointItem>
CrossDaysUiModels::BuildRouteMapModel(const CrossDaysPersistence &persistence) {
  std::vector<RouteMapCheckpointItem> items;
  const auto &keys = CanonicalSpKeys();
  items.reserve(keys.size());
  for (const auto &k : keys) {
    RouteMapCheckpointItem item;
    item.spKey = k;
    item.spNumber = std::atoi(k.c_str() + 2);
    item.episode = item.spNumber / 100;
    item.unlocked = persistence.IsCheckpointUnlocked(k);
    items.push_back(std::move(item));
  }
  return items;
}

std::vector<EndingCatalogItem>
CrossDaysUiModels::BuildEndingsModel(const CrossDaysPersistence &persistence) {
  std::vector<EndingCatalogItem> items;
  const auto &assets = CanonicalEndingAssets();
  items.reserve(assets.size());
  for (std::size_t i = 0u; i < assets.size(); ++i) {
    EndingCatalogItem item;
    item.endingCode = static_cast<int>(i);
    item.titleBgAsset = assets[i];
    item.unlocked = persistence.IsEndingUnlocked(static_cast<int>(i));
    items.push_back(std::move(item));
  }
  return items;
}

CrossDaysConfigData CrossDaysUiModels::OptionsToConfigDat(
    const CrossDaysUiOptionsState &options, bool autoMode) {
  auto volToInt = [](float v) {
    const float clamped = std::max(0.0f, std::min(1.0f, v));
    return std::to_string(static_cast<int>(std::lround(clamped * 10.0f)));
  };
  CrossDaysConfigData cfg;
  const int w = options.windowWidth > 0 ? options.windowWidth
                                        : (options.widescreen16x9 ? 1280 : 800);
  const int h = options.windowHeight > 0 ? options.windowHeight
                                         : (options.widescreen16x9 ? 720 : 600);
  cfg.values["MasterVolume"] = "-1.0";
  cfg.values["WindowWidth"] = std::to_string(w);
  cfg.values["WindowHeight"] = std::to_string(h);
  cfg.values["FullScreen"] = options.fullscreen ? "-1" : "0";
  cfg.values["BgmVolume"] = volToInt(options.bgmVolume);
  cfg.values["SeVolume"] = volToInt(options.seVolume);
  cfg.values["VoiceVolume"] = volToInt(options.voiceVolume);
  cfg.values["Mute"] = options.masterMuted ? "-1" : "0";
  cfg.values["MenVoice"] = options.menVoiceEnabled ? "-1" : "0";
  cfg.values["TextView"] = options.textViewEnabled ? "-1" : "0";
  cfg.values["Skip"] = options.skipReadOnly ? "0" : "-1";
  cfg.values["Wheel"] = "0";
  cfg.values["AutoDraw"] = options.autoDrawAlwaysVisible ? "-1" : "0";
  cfg.values["SuperSkip"] = options.superSkipEnabled ? "-1" : "0";
  cfg.values["UseSOM"] = options.useSom ? "-1" : "0";
  cfg.values["UseAgate"] = "0";
  // Retail 0x411f41..0x411f58 zero-extends SETE AL into the integer
  // argument of 0x4392a0 (format [%s]="%d"): AutoMode uses 1/0.
  cfg.values["AutoMode"] = autoMode ? "1" : "0";
  cfg.values["FullInstall"] = "-1";
  return cfg;
}

CrossDaysUiOptionsState
CrossDaysUiModels::ConfigDatToOptions(const CrossDaysConfigData &config,
                                    bool *autoMode) {
  CrossDaysUiOptionsState opts;
  auto getInt = [&](const char *k, int defVal) {
    const auto it = config.values.find(k);
    return it != config.values.end() ? std::atoi(it->second.c_str()) : defVal;
  };
  auto intToVol = [](int v) {
    return std::max(0.0f, std::min(1.0f, static_cast<float>(v) / 10.0f));
  };
  opts.bgmVolume = intToVol(getInt("BgmVolume", 8));
  opts.seVolume = intToVol(getInt("SeVolume", 8));
  opts.voiceVolume = intToVol(getInt("VoiceVolume", 10));
  opts.masterMuted = getInt("Mute", 0) != 0;
  opts.menVoiceEnabled = getInt("MenVoice", -1) != 0;
  opts.textViewEnabled = getInt("TextView", -1) != 0;
  opts.skipReadOnly = getInt("Skip", 0) == 0;
  opts.superSkipEnabled = getInt("SuperSkip", 0) != 0;
  opts.windowWidth = getInt("WindowWidth", 1280);
  opts.windowHeight = getInt("WindowHeight", 720);
  opts.widescreen16x9 = (opts.windowWidth * 9 == opts.windowHeight * 16);
  opts.fullscreen = getInt("FullScreen", 0) != 0;
  opts.autoDrawAlwaysVisible = getInt("AutoDraw", 1) != 0;
  opts.useSom = getInt("UseSOM", 0) != 0;
  if (autoMode != nullptr)
    *autoMode = getInt("AutoMode", 0) != 0;
  return opts;
}

void CrossDaysUiModels::AppendBackLog(BackLogEntry entry) {
  if (backLog_.size() >= kMaxBackLogEntries) {
    backLog_.erase(backLog_.begin());
    for (auto &cursor : backLogSceneCursors_) {
      if (cursor.second > 0u)
        --cursor.second;
    }
  }
  backLog_.push_back(std::move(entry));
}

void CrossDaysUiModels::BeginBackLogScene(const std::string &sceneKey,
                                          bool truncateIfSeen) {
  if (sceneKey.empty())
    return;
  const auto existing = backLogSceneCursors_.find(sceneKey);
  if (truncateIfSeen && existing != backLogSceneCursors_.end()) {
    backLog_.resize(std::min(existing->second, backLog_.size()));
  }
  // Retail always refreshes the cursor at scene entry. Truncation is gated by
  // the host Back/re-entry mode (+0x3c8), not by an ordinary forward revisit.
  backLogSceneCursors_[sceneKey] = backLog_.size();
}

void CrossDaysUiModels::ClearBackLog() {
  backLog_.clear();
  backLogSceneCursors_.clear();
}

} // namespace CrossDays
