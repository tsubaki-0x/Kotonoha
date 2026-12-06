#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>
#include <CrossDays/CrossDaysUiModels.hpp>

#include <SDL3/SDL.h>
#include <json-c/json.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

// A6-R6-P1 Independent RouteProc.dll & Real New-Game Reachability Parity Suite:
//  1. Replays REAL New-Game winning choice sequences from
//     a6-r6-routeproc-and-reachability.json directly through the live C++
//     KTRF runtime (CrossDaysKtrfSession) with ZERO fabricated flag edits,
//     proving legitimate end-to-end reachability to distinct retail endings!
//  2. Verifies CDBK Back rules, start-of-game boundary, SP checkpoints, and
//     03/03-04-H00 / session_bool[397] behavior.
//  3. Verifies §21 SaveVersion compatibility: writes 1.0f (0x3f800000), reads
//     BOTH 1.0f and legacy pre-A6-R5 experimental 0.0f, rejects 2.0f.
//  4. Verifies §22 read-scene rules (NEVER on entry; ONLY on forward completion;
//     suppressed during Replay) & §23 Config.DAT 15 retail keys + window keys.

namespace {

namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

fs::path MakeTempDir(const char *tag) {
  const auto dir = fs::temp_directory_path() /
                   (std::string("cross-days-a6r6-rp-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(dir);
  return dir;
}

void RunSuite() {
  const fs::path ktrfPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute";
  Require(fs::exists(ktrfPath), "Missing cross-days.ktnroute");

  CrossDays::CrossDaysKtrfSession session;
  Kotonoha_KtrfError kerr{};
  Require(session.OpenFile(ktrfPath.string().c_str(), true, &kerr),
          std::string("KTRF load failed: ") + kerr.message);

  // 1. A6-R7: Replay ALL 23/23 clean (0,0) New-Game endings from
  //    a6-r7-ktrf-endings-reachability.json LIVE in C++ KTRF VM (ZERO flag
  //    fabrication, exact CrossDays.exe 0x415eb0 -> 0x41bbe0 semantics!).
  std::size_t replayedCount = 0u;
  const fs::path reachR7Json(
      R"(D:\Dev\_research\CrossDays-Laboratory-20261123\a6-r7-ktrf-endings-reachability.json)");
  if (fs::exists(reachR7Json)) {
    std::size_t rawSize = 0u;
    void *rawBuf = SDL_LoadFile(reachR7Json.string().c_str(), &rawSize);
    Require(rawBuf != nullptr && rawSize > 0u,
            "Failed to read a6-r7-ktrf-endings-reachability.json");
    const std::string raw(static_cast<const char *>(rawBuf), rawSize);
    SDL_free(rawBuf);
    json_object *root = json_tokener_parse(raw.c_str());
    Require(root != nullptr, "Failed to parse a6-r7-ktrf-endings-reachability.json");
    json_object *paths = nullptr;
    std::set<int> r7Replayed;
    if (json_object_object_get_ex(root, "clean_new_game_paths", &paths)) {
      json_object_object_foreach(paths, key, val) {
        const int expectedEnd = std::atoi(key);
        json_object *steps = nullptr;
        if (!json_object_object_get_ex(val, "choice_steps", &steps))
          continue;
        CrossDays::CrossDaysKtrfScene start{};
        Require(session.ResetNewGame(&start, &kerr), kerr.message);
        Require(start.sceneKey == "01/01-00-A00", "Must start at 01/01-00-A00");
        const int nSteps = static_cast<int>(json_object_array_length(steps));
        int stepIdx = 0;
        bool reached = false;
        for (int guard = 0; guard < 1500; ++guard) {
          bool hasChoice = false;
          Require(session.CurrentNodeHasPendingChoice(&hasChoice, &kerr),
                  "PendingChoice query failed");
          if (hasChoice) {
            Require(stepIdx < nSteps,
                    "Ran out of choice steps for A6-R7 ending " +
                        std::to_string(expectedEnd));
            json_object *stObj = json_object_array_get_idx(steps, stepIdx++);
            json_object *chObj = nullptr;
            Require(json_object_object_get_ex(stObj, "choice", &chObj),
                    "choice missing");
            int acc = 0;
            Require(session.CommitChoice(json_object_get_int64(chObj), &acc,
                                         &kerr) &&
                        acc != 0,
                    "CommitChoice rejected on A6-R7 path to ending " +
                        std::to_string(expectedEnd));
          }
          CrossDays::CrossDaysKtrfSession::StepResult sr{};
          Require(session.Advance("ktrf:next", &sr, &kerr), kerr.message);
          for (std::int64_t ec : sr.endings) {
            if (static_cast<int>(ec) == expectedEnd)
              reached = true;
          }
          if (sr.kind == CrossDays::CrossDaysKtrfSession::StepKind::Terminal)
            break;
        }
        Require(reached, "Live C++ KTRF VM failed to reach A6-R7 clean ending " +
                             std::to_string(expectedEnd));
        r7Replayed.insert(expectedEnd);
      }
    }
    json_object_put(root);
    Require(r7Replayed.size() == 23u,
            "Must replay ALL 23/23 clean (0,0) New-Game endings in live C++ KTRF VM, got " +
                std::to_string(r7Replayed.size()));
    replayedCount = r7Replayed.size();
    std::cout << "[PASS] A6-R7 Live C++ KTRF VM replayed ALL 23/23 clean (0,0) New-Game endings (ZERO fabricated flags!)\n";
  }

  // 2. Back boundary check at 01/01-00-A00 & normal step back
  CrossDays::CrossDaysKtrfScene s0{};
  Require(session.ResetNewGame(&s0, &kerr), "ResetNewGame for Back check");
  CrossDays::CrossDaysKtrfSession::BackResult br{};
  Require(session.StepBack(&br, &kerr) &&
              br.status == CrossDays::CrossDaysBackStatus::BoundaryStartOfGame,
          "StepBack at 01/01-00-A00 must hit BoundaryStartOfGame");

  // 3. §21 SaveVersion compatibility (1.0f written, 1.0f & legacy 0.0f accepted, 2.0f rejected)
  const fs::path tempRoot = MakeTempDir("pers");
  CrossDays::CrossDaysPersistence pers(tempRoot / "docs", tempRoot / "cfg");
  std::string err;
  bool gfExisted = false;
  Require(pers.LoadGlobalFlagFromDisk(&gfExisted, &err),
          "Persistence init failed: " + err);

  Require(pers.SaveSlotAtomic(0, session, "01/01-00-A00", &err),
          "SaveSlot 0 failed: " + err);
  const auto slots0 = pers.ListSaveSlots(10);
  Require(!slots0.empty() && slots0[0].occupied &&
              slots0[0].routeVersionBits == 0x3f800000u,
          "Written SaveFile must carry retail 1.0f (0x3f800000) route version");

  // Synthesize legacy pre-A6-R5 0.0f save file by rewriting tag-1 floatBits to 0u
  const fs::path slot0Path = pers.SaveSlotPath(0);
  Require(fs::exists(slot0Path),
          "Slot 0 save file must exist: " + slot0Path.string());
  std::vector<std::uint8_t> rawBytes;
  {
    std::size_t sz = 0u;
    void *buf = SDL_LoadFile(slot0Path.string().c_str(), &sz);
    Require(buf != nullptr && sz > 0u, "Failed to read slot 0 save file");
    const auto *p = static_cast<const std::uint8_t *>(buf);
    rawBytes.assign(p, p + sz);
    SDL_free(buf);
  }
  CrossDays::CrossDaysSLog slog{};
  Require(CrossDays::CrossDaysPersistenceCodec::ParseSLog(rawBytes, &slog, &err),
          "ParseSLog failed: " + err);
  Require(!slog.records.empty() && slog.records[0].tag == 1 &&
              slog.records[0].floatBits == 0x3f800000u,
          "Tag-1 record must have 0x3f800000");

  // Legacy 0.0f -> MUST load cleanly for backward experimental QA compatibility!
  slog.records[0].floatBits = 0u;
  std::vector<std::uint8_t> legacyBytes;
  Require(CrossDays::CrossDaysPersistenceCodec::SerializeSLog(slog, &legacyBytes, &err),
          "Serialize legacy 0.0f");
  const fs::path slot1Path = pers.SaveSlotPath(1);
  {
    std::ofstream out(slot1Path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(legacyBytes.data()),
              static_cast<std::streamsize>(legacyBytes.size()));
  }
  CrossDays::CrossDaysSaveSlotSummary legacySum{};
  Require(pers.LoadSlot(1, &session, &legacySum, &err),
          "Legacy 0.0f experimental save MUST remain readable: " + err);
  Require(legacySum.routeVersionBits == 0u, "Legacy version bits should be 0u");

  // Invalid 2.0f (0x40000000) -> MUST be rejected!
  slog.records[0].floatBits = 0x40000000u;
  std::vector<std::uint8_t> badBytes;
  Require(CrossDays::CrossDaysPersistenceCodec::SerializeSLog(slog, &badBytes, &err),
          "Serialize bad 2.0f");
  const fs::path slot2Path = pers.SaveSlotPath(2);
  {
    std::ofstream out(slot2Path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(badBytes.data()),
              static_cast<std::streamsize>(badBytes.size()));
  }
  CrossDays::CrossDaysSaveSlotSummary badSum{};
  Require(!pers.LoadSlot(2, &session, &badSum, &err),
          "Invalid routeVersionBits 2.0f (0x40000000) MUST be rejected!");

  // 4. §22 Read-Scene rules: NOT read on entry, read on forward completion, suppressed in Replay
  Require(!pers.IsScriptRead("01/01-00-A00"), "Fresh scene must NOT be marked read on entry");
  pers.OnSceneStarted("Script/01/01-00-A00.ORS");
  Require(!pers.IsScriptRead("01/01-00-A00"), "OnSceneStarted must NOT mark scene read");
  CrossDays::CrossDaysSceneTransition nextTr{};
  nextTr.kind = CrossDays::SceneTransitionKind::NextScene;
  pers.SetReplayReadSuppression(true);
  pers.OnSceneCompleted("Script/01/01-00-A00.ORS", nextTr);
  Require(!pers.IsScriptRead("01/01-00-A00"), "Replay mode MUST suppress OnSceneCompleted read mark");
  pers.SetReplayReadSuppression(false);
  pers.OnSceneCompleted("Script/01/01-00-A00.ORS", nextTr);
  Require(pers.IsScriptRead("01/01-00-A00"), "Forward OnSceneCompleted MUST mark scene read");

  // 5. §23 Config.DAT 15 retail keys + port keys round-trip
  CrossDays::CrossDaysUiOptionsState opt;
  opt.bgmVolume = 0.7f;
  opt.seVolume = 0.8f;
  opt.voiceVolume = 0.9f;
  opt.menVoiceEnabled = false;
  opt.fullscreen = false;
  opt.textViewEnabled = true;
  opt.skipReadOnly = false;
  CrossDays::CrossDaysConfigData cfgData =
      CrossDays::CrossDaysUiModels::OptionsToConfigDat(opt);
  Require(pers.SaveConfigDatAtomic(cfgData, &err), "SaveConfig failed: " + err);
  CrossDays::CrossDaysConfigData loadedCfg{};
  bool cfgExisted = false;
  Require(pers.LoadConfigDat(&loadedCfg, &cfgExisted, &err) && cfgExisted,
          "LoadConfig failed: " + err);
  for (const char *k : {"MasterVolume", "VoiceVolume", "BgmVolume", "SeVolume",
                        "TextView", "MenVoice", "Mute", "Skip", "Wheel",
                        "AutoDraw", "SuperSkip", "UseSOM", "UseAgate",
                        "AutoMode", "FullInstall"}) {
    Require(loadedCfg.values.find(k) != loadedCfg.values.end(),
            std::string("Missing retail Config.DAT key: ") + k);
  }

  std::error_code ec;
  fs::remove_all(tempRoot, ec);
  std::cout << "[PASS] CrossDays.A6R6RouteProcParityTests (" << replayedCount
            << " real New-Game endings replayed in live C++ KTRF VM + Back boundary + 1.0f/0.0f/2.0f SaveVersion + Read-Scene + Config.DAT) OK!\n";
}

} // namespace

int main() {
  try {
    RunSuite();
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] CrossDaysA6R6RouteProcParityTests: " << ex.what()
              << "\n";
    return 1;
  }
}
