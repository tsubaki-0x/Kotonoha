#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>
#include <CrossDays/CrossDaysUiModels.hpp>

#include <SDL3/SDL.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void Require(bool cond, const char *msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

std::filesystem::path MakeTempDir(const char *tag) {
  const auto dir = std::filesystem::temp_directory_path() /
                   (std::string("cross-days-m4c-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  std::filesystem::create_directories(dir);
  return dir;
}

void TestCodecRoundTripAndCorruptionRejection() {
  // 1. FlgH all 4 types (VT_I4=3, VT_R4=4, VT_BSTR=8, VT_BOOL=11) + negative varint
  CrossDays::CrossDaysFlgH flg;
  flg.entries.push_back({u"01/01-00-A00", -1, 11, -1, 0u, u""});
  flg.entries.push_back({u"EndNo", -1, 3, -42, 0u, u""});
  flg.entries.push_back({u"FloatKey", -1, 4, 0, 0x3f800000u, u""});
  flg.entries.push_back(
      {u"FILMEngine/SaveFile000", -1, 8, 0, 0u, u"Day1 Save Slot"});

  std::vector<std::uint8_t> encoded;
  std::string err;
  Require(CrossDays::CrossDaysPersistenceCodec::SerializeFlgH(flg, &encoded, &err),
          err.c_str());

  CrossDays::CrossDaysFlgH decoded;
  Require(CrossDays::CrossDaysPersistenceCodec::ParseFlgH(encoded, &decoded, &err),
          err.c_str());
  Require(decoded.entries.size() == 4u, "FlgH entry count mismatch");
  Require(decoded.entries[0].integer == -1 && decoded.entries[1].integer == -42 &&
              decoded.entries[2].floatBits == 0x3f800000u &&
              decoded.entries[3].stringValue == u"Day1 Save Slot",
          "FlgH round-trip value mismatch");

  // Corruption rejections for FlgH
  auto badMagic = encoded;
  badMagic[0] = 'X';
  Require(!CrossDays::CrossDaysPersistenceCodec::ParseFlgH(badMagic, &decoded, &err),
          "FlgH must reject bad magic");
  auto truncated = encoded;
  truncated.pop_back();
  Require(!CrossDays::CrossDaysPersistenceCodec::ParseFlgH(truncated, &decoded, &err),
          "FlgH must reject truncated input");
  auto trailing = encoded;
  trailing.push_back(0x00u);
  Require(!CrossDays::CrossDaysPersistenceCodec::ParseFlgH(trailing, &decoded, &err),
          "FlgH must reject trailing bytes");

  // 2. SLog tags 1, 3, 4 round-trip & corruption rejection
  CrossDays::CrossDaysSLog slog;
  CrossDays::CrossDaysSLogRecord r1;
  r1.tag = 1;
  r1.name = u"01/01-00-A04";
  r1.floatBits = 0x40000000u;
  r1.flags.entries.push_back({u"ROOT", -1, 3, 0, 0u, u""});
  r1.flags.entries.push_back({u"SCENE", -1, 3, 4, 0u, u""});
  r1.flags.entries.push_back({u"999", -1, 3, 2, 0u, u""});
  slog.records.push_back(r1);
  CrossDays::CrossDaysSLogRecord r3;
  r3.tag = 3;
  r3.name = u"SP100";
  r3.secondary = u"01/01-00-A00";
  r3.integer = 100;
  slog.records.push_back(r3);
  CrossDays::CrossDaysSLogRecord r4;
  r4.tag = 4;
  r4.name = u"01/01-00-A03";
  r4.integer = 0;
  slog.records.push_back(r4);

  std::vector<std::uint8_t> slogBytes;
  Require(CrossDays::CrossDaysPersistenceCodec::SerializeSLog(slog, &slogBytes, &err),
          err.c_str());
  CrossDays::CrossDaysSLog slogDec;
  Require(CrossDays::CrossDaysPersistenceCodec::ParseSLog(slogBytes, &slogDec, &err),
          err.c_str());
  Require(slogDec.records.size() == 3u && slogDec.records[0].tag == 1 &&
              slogDec.records[1].tag == 3 && slogDec.records[2].tag == 4,
          "SLog round-trip mismatch");

  auto slogTrailing = slogBytes;
  slogTrailing.push_back(0x01u);
  Require(!CrossDays::CrossDaysPersistenceCodec::ParseSLog(slogTrailing, &slogDec, &err),
          "SLog must reject trailing bytes");

  // 3. Config.DAT (DFLT + zlib) round-trip & corruption rejection
  CrossDays::CrossDaysUiOptionsState opts;
  opts.bgmVolume = 0.6f;
  opts.seVolume = 0.7f;
  opts.voiceVolume = 0.9f;
  opts.masterMuted = false;
  opts.menVoiceEnabled = false;
  opts.textViewEnabled = true;
  opts.skipReadOnly = true;
  opts.widescreen16x9 = true;
  const auto cfgData = CrossDays::CrossDaysUiModels::OptionsToConfigDat(opts);

  std::vector<std::uint8_t> cfgBytes;
  Require(CrossDays::CrossDaysPersistenceCodec::SerializeConfigDat(cfgData, &cfgBytes, &err),
          err.c_str());
  Require(cfgBytes.size() > 6u && std::memcmp(cfgBytes.data(), "DFLT", 4u) == 0,
          "Config.DAT must begin with DFLT");

  CrossDays::CrossDaysConfigData cfgDec;
  Require(CrossDays::CrossDaysPersistenceCodec::ParseConfigDat(cfgBytes, &cfgDec, &err),
          err.c_str());
  const auto optsBack = CrossDays::CrossDaysUiModels::ConfigDatToOptions(cfgDec);
  Require(optsBack.menVoiceEnabled == false && optsBack.widescreen16x9 == true &&
              optsBack.textViewEnabled == true && optsBack.bgmVolume > 0.55f &&
              optsBack.bgmVolume < 0.65f,
          "Options <-> Config.DAT round-trip mismatch");

  auto cfgCorrupt = cfgBytes;
  cfgCorrupt.back() ^= 0x55u;
  Require(!CrossDays::CrossDaysPersistenceCodec::ParseConfigDat(cfgCorrupt, &cfgDec, &err),
          "Config.DAT must reject corrupt zlib payload");
}

void TestBaselineAVirginDisposable() {
  const auto tmpRoot = MakeTempDir("baseline-a");
  try {
    CrossDays::CrossDaysPersistence persist(tmpRoot / "docs", tmpRoot / "cfg");
    bool existed = true;
    std::string err;
    Require(persist.LoadGlobalFlagFromDisk(&existed, &err), err.c_str());
    Require(!existed, "Baseline A must start with absent GlobalFlag.DAT");

    const auto audit0 = persist.ComputeAudit();
    Require(audit0.totalEntries == 0u && audit0.countedScriptsRead == 0u &&
                audit0.spCheckpointsUnlocked == 0u &&
                audit0.replayFlagsUnlocked == 0u &&
                audit0.endingsUnlockedCount == 0u && !audit0.allClear &&
                audit0.progressPercent == 0.0,
            "Baseline A virgin audit must be strictly zeroed");

    // UI models must report 0 unlocks in Baseline A (never fake unlocks!)
    const auto rep0 = CrossDays::CrossDaysUiModels::BuildReplayModel(persist);
    const auto map0 = CrossDays::CrossDaysUiModels::BuildRouteMapModel(persist);
    const auto end0 = CrossDays::CrossDaysUiModels::BuildEndingsModel(persist);
    Require(rep0.size() == 30u && map0.size() == 77u && end0.size() == 23u,
            "Canonical UI catalog sizes mismatch");
    for (const auto &r : rep0)
      Require(!r.unlocked, "Baseline A replay must be locked");
    for (const auto &m : map0)
      Require(!m.unlocked, "Baseline A RouteMap must be locked");
    for (const auto &e : end0)
      Require(!e.unlocked, "Baseline A endings must be locked");

    // Incremental real progression + atomic persistence
    persist.MarkScriptRead("01/01-00-A00");
    persist.MarkScriptRead("01/01-00-A01");
    persist.SetCheckpointUnlocked("SP100", true);
    persist.SetReplayUnlocked("REP03_3A_Y00", true);
    persist.RegisterEndingUnlocked(0);
    Require(persist.SaveGlobalFlagAtomic(&err), err.c_str());

    // Config.DAT atomic write & reload
    CrossDays::CrossDaysUiOptionsState opts;
    opts.bgmVolume = 0.5f;
    opts.masterMuted = true;
    Require(persist.SaveConfigDatAtomic(
                CrossDays::CrossDaysUiModels::OptionsToConfigDat(opts), &err),
            err.c_str());

    // Reload into fresh instance
    CrossDays::CrossDaysPersistence reloaded(tmpRoot / "docs", tmpRoot / "cfg");
    bool existed2 = false;
    Require(reloaded.LoadGlobalFlagFromDisk(&existed2, &err) && existed2,
            "Reloaded Baseline A GlobalFlag.DAT must exist");
    const auto audit1 = reloaded.ComputeAudit();
    Require(audit1.countedScriptsRead == 2u && audit1.spCheckpointsUnlocked == 1u &&
                audit1.replayFlagsUnlocked == 1u &&
                audit1.endingsUnlockedCount == 1u && audit1.endClear &&
                audit1.lastEndNo == 0 && !audit1.allClear,
            "Reloaded Baseline A audit mismatch");

    CrossDays::CrossDaysConfigData cfgLoaded;
    bool cfgExisted = false;
    Require(reloaded.LoadConfigDat(&cfgLoaded, &cfgExisted, &err) && cfgExisted,
            "Reloaded Config.DAT must exist");
    const auto optsLoaded =
        CrossDays::CrossDaysUiModels::ConfigDatToOptions(cfgLoaded);
    Require(optsLoaded.masterMuted == true && optsLoaded.bgmVolume > 0.45f &&
                optsLoaded.bgmVolume < 0.55f,
            "Reloaded Config.DAT options mismatch");

    // If full retail cross-days.ktnroute is available, also test atomic Save/Load slot round-trip!
    const std::filesystem::path ktrfPath =
        std::filesystem::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
        "cross-days.ktnroute";
    if (std::filesystem::exists(ktrfPath)) {
      CrossDays::CrossDaysKtrfSession session;
      Kotonoha_KtrfError kerr{};
      Require(session.OpenFile(ktrfPath.string().c_str(), true, &kerr),
              kerr.message);
      CrossDays::CrossDaysKtrfScene s0{};
      Require(session.ResetNewGame(&s0, &kerr), kerr.message);
      CrossDays::CrossDaysKtrfSession::StepResult st{};
      Require(session.Advance("ktrf:next", &st, &kerr) &&
                  st.scene.sceneKey == "01/01-00-A01",
              "Advance A00 -> A01 before Save");
      Require(session.State().WriteSessionInt("999", 7, &kerr), kerr.message);
      Require(reloaded.SaveSlotAtomic(0, session, "Ep1 A01 Test", &err),
              err.c_str());

      const auto slots = reloaded.ListSaveSlots(4);
      Require(slots.size() == 4u && slots[0].occupied &&
                  slots[0].sceneKey == "01/01-00-A01" && !slots[1].occupied,
              "SaveSlot list mismatch");

      // Mutate session then reload slot 0 and verify exact restoration
      Require(session.ResetNewGame(&s0, &kerr), kerr.message);
      CrossDays::CrossDaysSaveSlotSummary loadedSum{};
      Require(reloaded.LoadSlot(0, &session, &loadedSum, &err), err.c_str());
      Require(loadedSum.sceneKey == "01/01-00-A01" && loadedSum.route == 0 &&
                  loadedSum.scene == 1 && loadedSum.episode == 1,
              "Loaded save slot coordinate mismatch");
      std::int64_t restored999 = 0;
      Require(session.State().ReadSessionInt("999", &restored999, &kerr) &&
                  restored999 == 7,
              "Loaded save slot must restore session feeling 999==7");
    }

    // BackLog model test
    CrossDays::CrossDaysUiModels uiModels;
    uiModels.AppendBackLog({"01/01-00-A00", 1u, "yuuki", "Test line", false});
    Require(uiModels.BackLog().size() == 1u &&
                uiModels.BackLog()[0].canonicalSpeakerId == "yuuki",
            "BackLog model mismatch");

    std::filesystem::remove_all(tmpRoot);
    std::cout << "[PASS] Baseline A (virgin disposable) persistence & UI models OK\n";
  } catch (...) {
    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
    throw;
  }
}

void TestBaselineBDisposableCopyIfConfigured() {
  const char *envPath = std::getenv("CROSS_DAYS_BASELINE_B_GLOBALFLAG");
  std::filesystem::path forensicSource;
  if (envPath != nullptr && *envPath != '\0') {
    forensicSource = envPath;
  } else {
    forensicSource =
        R"(D:\Dev\_research\CrossDays-Laboratory-20261123\forensic-refs\globalflag-owner-apparent-100pct\GlobalFlag.DAT)";
  }
  if (!std::filesystem::exists(forensicSource)) {
    std::cout << "[INFO] Baseline B forensic copy not present; skipping Baseline B test.\n";
    return;
  }

  // Strictly copy into a disposable temp directory — NEVER write to forensicSource!
  const auto tmpRoot = MakeTempDir("baseline-b");
  try {
    const auto dispDocs = tmpRoot / "docs";
    const auto dispCfg = tmpRoot / "cfg";
    std::filesystem::create_directories(dispDocs / "Save");
    std::filesystem::copy_file(forensicSource,
                               dispDocs / "Save" / "GlobalFlag.DAT");

    CrossDays::CrossDaysPersistence persist(dispDocs, dispCfg);
    bool existed = false;
    std::string err;
    Require(persist.LoadGlobalFlagFromDisk(&existed, &err) && existed,
            err.c_str());

    // If retail KTRF exists, audit directly against the 1,679 KTRF counted table!
    CrossDays::CrossDaysKtrfSession session;
    const std::filesystem::path ktrfPath =
        std::filesystem::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
        "cross-days.ktnroute";
    const CrossDays::CrossDaysKtrfSession *sessionPtr = nullptr;
    if (std::filesystem::exists(ktrfPath)) {
      Kotonoha_KtrfError kerr{};
      Require(session.OpenFile(ktrfPath.string().c_str(), true, &kerr),
              kerr.message);
      sessionPtr = &session;
    }

    const auto audit = persist.ComputeAudit(sessionPtr);
    Require(audit.totalEntries == 1808u,
            "Baseline B must parse exactly 1,808 entries");
    Require(audit.scriptKeysTotal == 1681u,
            "Baseline B must have 1,681 script keys");
    Require(audit.countedScriptsRead == 1679u &&
                audit.countedScriptsMax == 1679u &&
                audit.extraOpScriptsRead == 2u,
            "Baseline B must reconcile 1,679/1,679 counted + 2 OP scripts");
    Require(audit.spCheckpointsUnlocked == 77u,
            "Baseline B must have 77/77 SP checkpoints unlocked");
    Require(audit.replayFlagsUnlocked == 30u,
            "Baseline B must have 30/30 REP replay unlocks");
    Require(audit.saveMetadataEntries == 16u,
            "Baseline B must have 16 FILMEngine save metadata entries");
    Require(audit.allClear && audit.endClear && audit.flagLogo &&
                audit.lastEndNo == 2,
            "Baseline B system flags (AllClear/EndClear/FLAG_LOGO/EndNo=2) mismatch");

    // Verify UI models reflect Baseline B authentically
    const auto repModel = CrossDays::CrossDaysUiModels::BuildReplayModel(persist);
    const auto mapModel = CrossDays::CrossDaysUiModels::BuildRouteMapModel(persist);
    std::size_t repUnlocked = 0u, spUnlocked = 0u;
    for (const auto &r : repModel)
      if (r.unlocked)
        ++repUnlocked;
    for (const auto &m : mapModel)
      if (m.unlocked)
        ++spUnlocked;
    Require(repUnlocked == 30u && spUnlocked == 77u,
            "Baseline B UI models must show 30/30 Replay & 77/77 RouteMap");

    // Atomic round-trip write inside disposable directory & re-verify!
    Require(persist.SaveGlobalFlagAtomic(&err), err.c_str());
    CrossDays::CrossDaysPersistence reloaded(dispDocs, dispCfg);
    bool existed2 = false;
    Require(reloaded.LoadGlobalFlagFromDisk(&existed2, &err) && existed2,
            err.c_str());
    const auto audit2 = reloaded.ComputeAudit(sessionPtr);
    Require(audit2.totalEntries == 1808u &&
                audit2.countedScriptsRead == 1679u &&
                audit2.spCheckpointsUnlocked == 77u &&
                audit2.replayFlagsUnlocked == 30u && audit2.allClear,
            "Baseline B atomic round-trip audit mismatch");

    std::filesystem::remove_all(tmpRoot);
    std::cout << "[PASS] Baseline B (disposable copy of 1,808-entry GlobalFlag.DAT) "
                 "verified: 1679/1679 (100.00%) + 2 OP, 77/77 SP, 30/30 REP, AllClear OK\n";
  } catch (...) {
    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
    throw;
  }
}

} // namespace

int main() {
  try {
    TestCodecRoundTripAndCorruptionRejection();
    TestBaselineAVirginDisposable();
    TestBaselineBDisposableCopyIfConfigured();
    std::cout << "CrossDays M4C Persistence tests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CrossDays M4C Persistence test FAILED: " << ex.what() << '\n';
    return 1;
  }
}
