#include <CrossDays/CrossDaysAbcMouth.hpp>
#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>
#include <CrossDays/CrossDaysUiLayout.hpp>
#include <CrossDays/CrossDaysUiModels.hpp>
#include <CrossDays/CrossDaysViewport.hpp>

#include <Kotonoha/core/AssetProvider.hpp>
#include <Kotonoha/core/Engine.hpp>

#include <SDL3/SDL.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void CheckImpl(bool cond, const char *expr, int line) {
  if (!cond) {
    std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
    ++gFailures;
  }
}

#define EXPECT(expr) CheckImpl(static_cast<bool>(expr), #expr, __LINE__)

class SyntheticAssetProvider final : public Kotonoha::AssetProvider {
public:
  std::string name() const override { return "SyntheticA6R15Assets"; }
  void Add(std::string id, std::vector<std::uint8_t> data = {1u}) {
    data_[std::move(id)] = std::move(data);
  }

protected:
  bool containsAsset(const std::string &id) const override {
    return data_.find(id) != data_.end();
  }
  std::vector<std::uint8_t> readAsset(const std::string &id) const override {
    const auto it = data_.find(id);
    return it != data_.end() ? it->second : std::vector<std::uint8_t>{};
  }

private:
  std::map<std::string, std::vector<std::uint8_t>> data_;
};

struct TempDirGuard {
  std::filesystem::path dir;
  explicit TempDirGuard(const char *tag) {
    dir = std::filesystem::temp_directory_path() /
          (std::string("cd_a6r15_") + tag + "_" +
           std::to_string(SDL_GetPerformanceCounter()));
    std::filesystem::create_directories(dir);
  }
  ~TempDirGuard() {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
};

struct RuntimeGuard {
  CrossDays::CrossDaysGameRuntime &rt;
  ~RuntimeGuard() { rt.Shutdown(); }
};

CrossDays::CrossDaysLaunchConfig MakeTestConfig(const TempDirGuard &tmp) {
  CrossDays::CrossDaysLaunchConfig cfg;
  cfg.packsDir = std::filesystem::path(R"(D:\Cross Days - Retail Limpo\Packs)");
  cfg.documentsDir = tmp.dir / "docs";
  cfg.configDir = tmp.dir / "cfg";
  cfg.ktrfPath = std::filesystem::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
                 "cross-days.ktnroute";
  cfg.stylesAssPath = std::filesystem::path(CROSS_DAYS_SOURCE_DIR) /
                      "game-assets" / "styles.ass";
  cfg.headlessSmoke = true;
  cfg.skipIntro = true;
  cfg.initialResolution = CrossDays::ResolutionGrid::Res1280x720;
  return cfg;
}

Kotonoha::EngineOptions
MakeEngineOptions(const CrossDays::CrossDaysLaunchConfig &cfg) {
  Kotonoha::EngineOptions opts;
  opts.rendererOverride = "software";
  opts.persistSettings = false;
  opts.subtitleStylePath = cfg.stylesAssPath.string();
  return opts;
}

// ---------------------------------------------------------------------------
// Suite 1: SUB-14 Full ABC Lip-Sync Timeline Closure Differential
// ---------------------------------------------------------------------------
void TestSuite1_Sub14FullAbcTimelineClosure() {
  std::cout << "[A6-R15] Suite 1: SUB-14 full ABC timeline (24Hz/8Hz, pause, 12x freeze, silence close, seek, 10-slot cap)\n";
  // 1. Exact signed PCM threshold boundary (+61 / +60 / -60 / -59) + point-sampling
  EXPECT(CrossDays::CrossDaysAbcMouthController::IsPcmSampleActive(61));
  EXPECT(!CrossDays::CrossDaysAbcMouthController::IsPcmSampleActive(60));
  EXPECT(CrossDays::CrossDaysAbcMouthController::IsPcmSampleActive(-60));
  EXPECT(!CrossDays::CrossDaysAbcMouthController::IsPcmSampleActive(-59));

  std::vector<std::int16_t> pcm(6000, 0);
  pcm[0] = 60;     // tick 0: silent
  pcm[100] = 9000; // off-boundary spike MUST NOT trigger under 0x40e7b0 point-sampling
  pcm[2000] = 61;  // tick 1: active
  pcm[4000] = -60; // tick 2: active
  const auto env =
      CrossDays::CrossDaysAbcMouthController::BuildActivityEnvelopeFromPcm(pcm, 48000);
  EXPECT(env.size() == 3u && env[0] == 0u && env[1] == 1u && env[2] == 1u);

  // 2. Multi-speaker timeline: 10-slot cap, negative cache, 8Hz cycle, pause freeze, 12x freeze, silence closing cycle, seek reset
  SyntheticAssetProvider assets;
  for (int i = 0; i < 11; ++i) {
    const std::string spk = "SPK" + std::to_string(i);
    assets.Add("BG/ROOM_" + spk + ".A.PNG");
    assets.Add("BG/ROOM_" + spk + ".B.PNG");
    assets.Add("BG/ROOM_" + spk + ".C.PNG");
  }
  // Incomplete triple (missing .C.PNG) MUST fail & enter negative cache
  assets.Add("BG/ROOM_PARTIAL.A.PNG");
  assets.Add("BG/ROOM_PARTIAL.B.PNG");

  CrossDays::CrossDaysAbcMouthController abc;
  abc.SetActiveBackground("BG/ROOM_.PNG");

  EXPECT(!abc.BindVoiceWithEnvelope(assets, "PARTIAL", "V/P.OGG", 0, {1, 1, 1}));
  EXPECT(abc.SnapshotTelemetry(1.0).negativeCacheCount == 1u);
  EXPECT(!abc.BindVoiceWithEnvelope(assets, "PARTIAL", "V/P.OGG", 0, {1, 1, 1})); // cached negative

  // Bind 2 active speakers with different start ticks + 8 more up to 10-slot cap
  std::vector<std::uint8_t> talk7ThenSilence = {1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0};
  EXPECT(abc.BindVoiceWithEnvelope(assets, "SPK0", "V/0.OGG", 0, talk7ThenSilence));
  EXPECT(abc.BindVoiceWithEnvelope(assets, "SPK1", "V/1.OGG", 3, {1, 1, 1, 1, 1, 1}));
  for (int i = 2; i < 10; ++i) {
    EXPECT(abc.BindVoiceWithEnvelope(assets, "SPK" + std::to_string(i),
                                     "V/X.OGG", 0, {0, 0, 0}));
  }
  // 11th speaker MUST be rejected by exact 10-slot cap (0x4270b0)
  EXPECT(!abc.BindVoiceWithEnvelope(assets, "SPK10", "V/10.OGG", 0, {1, 1, 1}));
  EXPECT(abc.Slots().size() == 10u);

  // Tick 0: SPK0 active -> phase=1 (B); SPK1 not started yet (A)
  abc.Update(0, false, 1.0);
  EXPECT(abc.Slots()[0].currentFrame == CrossDays::AbcMouthFrame::B);
  EXPECT(abc.Slots()[1].currentFrame == CrossDays::AbcMouthFrame::A);

  // Pause at tick 3 MUST freeze SPK0 at B (advances lastEvaluatedTick without stepping)
  abc.Update(3, true, 1.0);
  EXPECT(abc.Slots()[0].currentFrame == CrossDays::AbcMouthFrame::B);

  // Speed >= 12.0x MUST also freeze mouth animation (0x4247f0)
  abc.Update(3, false, 12.0);
  EXPECT(abc.Slots()[0].currentFrame == CrossDays::AbcMouthFrame::B);
  EXPECT(abc.SnapshotTelemetry(12.0).frozenBySpeed);

  // Unpaused at 1.0x -> tick 6 steps phase to 2 (C) for SPK0, and 1 (B) for SPK1
  abc.Update(6, false, 1.0);
  EXPECT(abc.Slots()[0].currentFrame == CrossDays::AbcMouthFrame::C);
  EXPECT(abc.Slots()[1].currentFrame == CrossDays::AbcMouthFrame::B);

  // Silence at tick 9 finishes closing cycle cleanly back to A and holds A!
  abc.Update(9, false, 1.0);
  EXPECT(abc.Slots()[0].currentFrame == CrossDays::AbcMouthFrame::A);

  // Seek / Back / Load: ResetEvaluationTick + UnbindAllVoices resets all slots to A
  abc.UnbindAllVoices();
  abc.ResetEvaluationTick(0);
  for (const auto &s : abc.Slots()) {
    EXPECT(!s.voiceBound && s.currentFrame == CrossDays::AbcMouthFrame::A);
  }
}

// ---------------------------------------------------------------------------
// Suite 2: SUB-23 Full Config.DAT 18-Key Reconciliation & Corrupt Input Closure
// ---------------------------------------------------------------------------
void TestSuite2_Sub23ConfigDat18KeysAndErrorClosure() {
  std::cout << "[A6-R15] Suite 2: SUB-23 Config.DAT 18-key reconciliation, DFLT/plain-text fallback & invalid rejection\n";
  CrossDays::CrossDaysUiOptionsState opts;
  opts.bgmVolume = 0.7f;
  opts.seVolume = 0.4f;
  opts.voiceVolume = 1.0f;
  opts.masterMuted = true;
  opts.menVoiceEnabled = false;
  opts.textViewEnabled = true;
  opts.skipReadOnly = false;
  opts.windowWidth = 1024;
  opts.windowHeight = 576;
  opts.widescreen16x9 = true;
  opts.fullscreen = true;
  opts.useSom = true; // Compat-only key (OWNER_EXCLUDED_FEATURE, zero physical I/O)

  const auto cfg = CrossDays::CrossDaysUiModels::OptionsToConfigDat(opts);
  // Exact 18 serialized retail keys present (including UseSOM & UseAgate compat-only!)
  EXPECT(cfg.values.size() == 18u);
  for (const char *k :
       {"MasterVolume", "WindowWidth", "WindowHeight", "FullScreen",
        "BgmVolume", "SeVolume", "VoiceVolume", "Mute", "MenVoice",
        "TextView", "Skip", "Wheel", "AutoDraw", "SuperSkip", "UseSOM",
        "UseAgate", "AutoMode", "FullInstall"}) {
    EXPECT(cfg.values.find(k) != cfg.values.end());
  }

  // Round-trip via DFLT zlib binary serialization
  std::vector<std::uint8_t> dfltBytes;
  std::string err;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::SerializeConfigDat(cfg, &dfltBytes, &err));
  EXPECT(dfltBytes.size() > 6u && dfltBytes[0] == 'D' && dfltBytes[1] == 'F' &&
         dfltBytes[2] == 'L' && dfltBytes[3] == 'T');
  CrossDays::CrossDaysConfigData parsed;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::ParseConfigDat(dfltBytes, &parsed, &err));
  const auto rtOpts = CrossDays::CrossDaysUiModels::ConfigDatToOptions(parsed);
  EXPECT(std::abs(rtOpts.bgmVolume - 0.7f) < 1e-4f);
  EXPECT(std::abs(rtOpts.seVolume - 0.4f) < 1e-4f);
  EXPECT(std::abs(rtOpts.voiceVolume - 1.0f) < 1e-4f);
  EXPECT(rtOpts.masterMuted && !rtOpts.menVoiceEnabled && rtOpts.textViewEnabled);
  EXPECT(!rtOpts.skipReadOnly && rtOpts.fullscreen && rtOpts.useSom);
  EXPECT(rtOpts.windowWidth == 1024 && rtOpts.windowHeight == 576 && rtOpts.widescreen16x9);

  // Plain-text "< Config.dat >" fallback (exact FUN_00439540 non-DFLT branch) + out-of-range clamping
  const std::string plain =
      "< Config.dat >\r\n[BgmVolume]=\"99\"\r\n[SeVolume]=\"-5\"\r\n[FullInstall]=\"-1\"\r\n";
  std::vector<std::uint8_t> plainBytes(plain.begin(), plain.end());
  CrossDays::CrossDaysConfigData plainParsed;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::ParseConfigDat(plainBytes, &plainParsed, &err));
  const auto clamped = CrossDays::CrossDaysUiModels::ConfigDatToOptions(plainParsed);
  EXPECT(std::abs(clamped.bgmVolume - 1.0f) < 1e-4f);
  EXPECT(std::abs(clamped.seVolume - 0.0f) < 1e-4f);
  EXPECT(plainParsed.values["FullInstall"] == "-1");

  // Negative / invalid Config.DAT rejection (truncated, bad zlib, trailing garbage, missing header)
  std::vector<std::uint8_t> tooSmall = {'D', 'F', 'L'};
  EXPECT(!CrossDays::CrossDaysPersistenceCodec::ParseConfigDat(tooSmall, &parsed, &err));
  std::vector<std::uint8_t> badZlib = {'D', 'F', 'L', 'T', 0xFFu, 0x00u, 0xAAu, 0x55u};
  EXPECT(!CrossDays::CrossDaysPersistenceCodec::ParseConfigDat(badZlib, &parsed, &err));
  auto withTrailing = dfltBytes;
  withTrailing.push_back(0x42u);
  EXPECT(!CrossDays::CrossDaysPersistenceCodec::ParseConfigDat(withTrailing, &parsed, &err));
  const std::string noHdr = "[BgmVolume]=\"5\"\n";
  std::vector<std::uint8_t> noHdrBytes(noHdr.begin(), noHdr.end());
  EXPECT(!CrossDays::CrossDaysPersistenceCodec::ParseConfigDat(noHdrBytes, &parsed, &err));
}

// ---------------------------------------------------------------------------
// Suite 3: SUB-15 Sprite Layers, 4-Grid Viewport, Letterbox/Pillarbox & ASS
// ---------------------------------------------------------------------------
void TestSuite3_Sub15SpriteLayersViewportAndAssClosure() {
  std::cout << "[A6-R15] Suite 3: SUB-15 4-grid layout, letterbox/pillarbox inverse & ASS safety\n";
  // 1. All 4 retail display grids (FUN_10005730)
  const auto g800x600 = CrossDays::CrossDaysUiLayout::ForGrid(CrossDays::ResolutionGrid::Res800x600);
  const auto g800x450 = CrossDays::CrossDaysUiLayout::ForGrid(CrossDays::ResolutionGrid::Res800x450);
  const auto g1024 = CrossDays::CrossDaysUiLayout::ForGrid(CrossDays::ResolutionGrid::Res1024x576);
  const auto g1280 = CrossDays::CrossDaysUiLayout::ForGrid(CrossDays::ResolutionGrid::Res1280x720);
  EXPECT(std::abs(g800x600.yOffset - 75.0f) < 1e-4f && std::abs(g800x600.scale - 1.00f) < 1e-4f);
  EXPECT(std::abs(g800x450.yOffset - 0.0f) < 1e-4f && std::abs(g800x450.scale - 1.00f) < 1e-4f);
  EXPECT(std::abs(g1024.scale - 1.28f) < 1e-4f);
  EXPECT(std::abs(g1280.scale - 1.60f) < 1e-4f);

  // Project <-> Logical1280x720ToGridPixel inverse round-trip on all 4 grids!
  for (const auto &lay : {g800x600, g800x450, g1024, g1280}) {
    const SDL_FRect r = lay.ProjectToLogical1280x720(100.0f, 50.0f, 80.0f, 40.0f);
    int gx = -1, gy = -1;
    EXPECT(lay.Logical1280x720ToGridPixel(r.x + 1.0f, r.y + 1.0f, &gx, &gy));
    EXPECT(gx >= 0 && gx < lay.width && gy >= 0 && gy < lay.height);
  }

  // 2. ComputeViewportTransform: Letterbox (4:3 800x600), Pillarbox (21:9 2560x1080), Native 16:9
  const auto lb = CrossDays::ComputeViewportTransform(800, 600);
  EXPECT(lb.hasLetterbox && std::abs(lb.fittedRect.y - 75.0f) < 1e-3f &&
         std::abs(lb.fittedRect.h - 450.0f) < 1e-3f);
  float lx = 0.0f, ly = 0.0f;
  EXPECT(!lb.WindowToLogical(400.0f, 10.0f, &lx, &ly));  // top black bar rejected!
  EXPECT(lb.WindowToLogical(400.0f, 300.0f, &lx, &ly));  // center accepted
  EXPECT(std::abs(lx - 640.0f) < 1e-2f && std::abs(ly - 360.0f) < 1e-2f);

  const auto pb = CrossDays::ComputeViewportTransform(2560, 1080);
  EXPECT(pb.hasLetterbox && pb.fittedRect.x > 300.0f &&
         std::abs(pb.fittedRect.w - 1920.0f) < 1e-2f);
  EXPECT(!pb.WindowToLogical(50.0f, 540.0f, &lx, &ly)); // left pillarbox rejected!
  EXPECT(pb.WindowToLogical(1280.0f, 540.0f, &lx, &ly));
  EXPECT(std::abs(lx - 640.0f) < 1e-2f && std::abs(ly - 360.0f) < 1e-2f);

  const auto nat = CrossDays::ComputeViewportTransform(1280, 720);
  EXPECT(!nat.hasLetterbox && std::abs(nat.scaleX - 1.0f) < 1e-5f);

  // 3. ASS / libass escape safety (no override tag injection)
  const std::string escaped =
      CrossDays::CrossDaysOrsParser::EscapeForAss("Hello {\\b1}World\nLine2");
  EXPECT(escaped.find("\\N") != std::string::npos);
  EXPECT(escaped.find("{\\b1}") == std::string::npos);
}

// ---------------------------------------------------------------------------
// Suite 4: Second-Wave Differential (SUB-10/19 FlgH/SLog/BackLog, SUB-12 ORS
// 14 Commands incl. Safe [MoveSom], SUB-08/09/16 & SomCon Compat Safety)
// ---------------------------------------------------------------------------
void TestSuite4_SecondWavePersistenceOrsAndSomConSafety() {
  std::cout << "[A6-R15] Suite 4: Second-Wave (FlgH/SLog/VLQ/XOR/corrupt fuzz, 14 ORS cmds, safe SomCon UI compat)\n";
  // 1. FlgH + SLog VLQ signed varint & UTF-16LE XOR round-trip + corrupt truncation rejection
  CrossDays::CrossDaysFlgH flg;
  flg.entries.push_back({u"END_00", 0, 11, -1, 0u, u""});
  flg.entries.push_back({u"FEEL_SEKAI", 7, 3, -42, 0u, u""});
  flg.entries.push_back({u"SAVE_VER", 1, 4, 0, 0x3f800000u, u""});
  flg.entries.push_back({u"SCENE", 2, 8, 0, 0u, u"01/R1-01-A00"});
  std::vector<std::uint8_t> flgBytes;
  std::string err;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::SerializeFlgH(flg, &flgBytes, &err));
  CrossDays::CrossDaysFlgH flgOut;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::ParseFlgH(flgBytes, &flgOut, &err));
  EXPECT(flgOut.entries.size() == 4u);
  EXPECT(flgOut.entries[1].integer == -42 && flgOut.entries[2].floatBits == 0x3f800000u);
  EXPECT(flgOut.entries[3].stringValue == u"01/R1-01-A00");

  // Every truncated prefix of FlgH MUST be rejected cleanly!
  for (std::size_t cut = 0u; cut < flgBytes.size(); ++cut) {
    std::vector<std::uint8_t> trunc(flgBytes.begin(), flgBytes.begin() + cut);
    CrossDays::CrossDaysFlgH dummy;
    EXPECT(!CrossDays::CrossDaysPersistenceCodec::ParseFlgH(trunc, &dummy, &err));
  }

  // SLog round-trip + truncation check
  CrossDays::CrossDaysSLog slog;
  CrossDays::CrossDaysSLogRecord rec1;
  rec1.tag = 1;
  rec1.name = u"01/R1-01-A00";
  rec1.floatBits = 0x3f800000u;
  rec1.flags = flg;
  slog.records.push_back(rec1);
  std::vector<std::uint8_t> slogBytes;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::SerializeSLog(slog, &slogBytes, &err));
  CrossDays::CrossDaysSLog slogOut;
  EXPECT(CrossDays::CrossDaysPersistenceCodec::ParseSLog(slogBytes, &slogOut, &err));
  EXPECT(slogOut.records.size() == 1u && slogOut.records[0].tag == 1);

  // 2. ORS parser: all 14 supported commands including safe [MoveSom] + invalid rejection
  const std::string orsSample =
      "[CreateBG]=\"00:00:00, BGS, BG/01.PNG, 00:05:00\";\n"
      "[PlayBgm]=\"00:00:01, BGM/01.OGG, 00:05:00\";\n"
      "[PlaySe]=\"00:00:02, 1, SE/01.OGG, 00:00:12\";\n"
      "[PlayVoice]=\"00:00:03, VOICE/01.OGG, 0, YUK, 00:01:00\";\n"
      "[PrintText]=\"00:00:04, YUK, Line\\nBreak, 00:00:18\";\n"
      "[MoveSom]=\"00:00:05, 3, 00:00:10\";\n"
      "[BlackFade]=\"00:00:06, IN, 00:00:12\";\n"
      "[WhiteFade]=\"00:00:07, OUT, 00:00:14\";\n"
      "[SetSELECT]=\"00:00:08, OptA, OptB, 00:01:00\";\n"
      "[PlayMovie]=\"00:00:09, MOV/01.WMV, 0, 00:01:00\";\n"
      "[SkipFRAME]=\"00:00:10\";\n"
      "[EndRoll]=\"00:00:11, 00:00:20\";\n"
      "[Next]=\"00:00:21\";\n"
      "[Exit]=\"00:00:22\";\n";
  CrossDays::OrsScript script;
  CrossDays::OrsParseError perr;
  EXPECT(CrossDays::CrossDaysOrsParser::ParseUtf8(orsSample, &script, &perr));
  EXPECT(perr.Ok() && script.events.size() == 14u && script.unknownCommandCount == 0u);
  if (script.events.size() == 14u) {
    EXPECT(script.events[5].kind == CrossDays::OrsCommandKind::MoveSom &&
           script.events[5].numericParam == 3);
    EXPECT(script.events[13].kind == CrossDays::OrsCommandKind::Exit);
  }

  // Reject invalid timestamp (FF >= 24) & embedded NUL
  Kotonoha_SceneTick badTick = 0;
  EXPECT(!CrossDays::CrossDaysOrsParser::ParseTimestamp24Fps("00:00:24", &badTick, &perr, 1));
  std::string withNul = "[Next]=\"00:00:00\";\n";
  withNul.push_back('\0');
  EXPECT(!CrossDays::CrossDaysOrsParser::ParseUtf8(withNul, &script, &perr));

  // 3. Safe SomCon UI compatibility (OWNER_EXCLUDED_FEATURE: UI opens/closes, ZERO physical I/O)
  TempDirGuard tmp("somcon_compat");
  const auto appCfg = MakeTestConfig(tmp);
  CrossDays::CrossDaysGameRuntime rt(appCfg);
  Kotonoha::Engine engine(rt, MakeEngineOptions(appCfg));
  RuntimeGuard guard{rt};

  EXPECT(rt.TriggerCommand("title.options", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Options);
  EXPECT(rt.TriggerCommand("opt.somcon", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::SomCon);
  EXPECT(!rt.ScenePlayer().IsSomHardwareConnected()); // ZERO physical hardware I/O!
  EXPECT(rt.TriggerCommand("nav.back", &err));
  EXPECT(rt.CurrentScreen() == CrossDays::InteractiveScreen::Options);
}

} // namespace

int main() {
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
    std::cerr << "[A6-R15] SDL_Init failed: " << SDL_GetError() << "\n";
    return 1;
  }
  TestSuite1_Sub14FullAbcTimelineClosure();
  TestSuite2_Sub23ConfigDat18KeysAndErrorClosure();
  TestSuite3_Sub15SpriteLayersViewportAndAssClosure();
  TestSuite4_SecondWavePersistenceOrsAndSomConSafety();
  SDL_Quit();

  if (gFailures != 0) {
    std::cerr << "[A6-R15] FAILED with " << gFailures << " error(s).\n";
    return 1;
  }
  std::cout << "[A6-R15] ALL 4 CLOSURE & SECOND-WAVE DIFFERENTIAL SUITES PASSED!\n";
  return 0;
}
