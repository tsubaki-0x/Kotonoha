#include <CrossDays/CrossDaysCmap.hpp>
#include <CrossDays/CrossDaysLocalization.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysSpeakerRegistry.hpp>
#include <CrossDays/CrossDaysSubtitleController.hpp>

#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/Runtime.hpp>
#include <Kotonoha/parsers/AssStyle.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace CrossDays;
namespace fs = std::filesystem;

int gPassed = 0;

void Require(bool condition, const std::string &message) {
  if (!condition)
    throw std::runtime_error(message);
}

struct ScratchDir {
  fs::path root =
      fs::temp_directory_path() /
      ("cross-days-m2-test-" + std::to_string(SDL_GetPerformanceCounter()));
  ScratchDir() { fs::create_directories(root); }
  ~ScratchDir() {
    std::error_code ec;
    fs::remove_all(root, ec);
  }
};

void WriteFile(const fs::path &path, const std::string &content) {
  fs::create_directories(path.parent_path());
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(content.data(), static_cast<std::streamsize>(content.size()));
  Require(bool(out), "Failed to write synthetic fixture: " + path.string());
}

// ============================================================================
// 1. ORS Parser & CP932 Encoding Tests
// ============================================================================
void TestOrsCp932StrictEncoding() {
  // Valid CP932 bytes:
  // "[PrintText]=\"00:00:00, " + CP932("勇気") + ", " + CP932("日本語テスト?") +
  // "\\n" + CP932("２行目") + ", 00:00:12\";\r\n;\r\n"
  // CP932 hex:
  //   勇=97 45, 気=8B 43
  //   日=93 FA, 本=96 7B, 語=8C EA, テ=83 65, ス=83 58, ト=83 67
  //   ２=82 51, 行=8D 73, 目=96 DA
  std::vector<std::uint8_t> cp932;
  const auto appendAscii = [&](std::string_view s) {
    cp932.insert(cp932.end(), s.begin(), s.end());
  };
  const auto appendBytes = [&](std::initializer_list<std::uint8_t> b) {
    cp932.insert(cp932.end(), b.begin(), b.end());
  };

  appendAscii("[PrintText]=\"00:00:00, ");
  appendBytes({0x97, 0x45, 0x8b, 0x43}); // 勇気
  appendAscii(", ");
  appendBytes({0x93, 0xfa, 0x96, 0x7b, 0x8c, 0xea, 0x83, 0x65, 0x83, 0x58,
               0x83, 0x67}); // 日本語テスト
  appendAscii("?\\n");
  appendBytes({0x82, 0x51, 0x8d, 0x73, 0x96, 0xda}); // ２行目
  appendAscii(", 00:00:12\";\r\n;\r\n");

  OrsScript script;
  OrsParseError err;
  Require(CrossDaysOrsParser::ParseCp932Bytes(cp932.data(), cp932.size(),
                                              &script, &err),
          "Valid CP932 PrintText failed: " + err.message);
  Require(script.events.size() == 1u, "Expected 1 PrintText event");
  Require(script.terminatorLineCount == 1u, "Expected 1 ';' terminator");
  const auto &ev = script.events[0];
  Require(ev.kind == OrsCommandKind::PrintText, "Expected PrintText kind");
  Require(ev.speaker == "勇気", "CP932 speaker mismatch: " + ev.speaker);
  Require(ev.text == "日本語テスト?\\n２行目",
          "CP932 text mismatch: " + ev.text);
  Require(CrossDaysOrsParser::DecodeOrsLineBreaks(ev.text) ==
              "日本語テスト?\n２行目",
          "DecodeOrsLineBreaks mismatch");
  Require(ev.startTick == 0u && ev.endTick == 12u, "24fps ticks mismatch");

  // Reject invalid CP932 lead/trail, truncated multibyte, unassigned lead, NUL.
  std::string outUtf8;
  const std::vector<std::uint8_t> badLead = {0x80u, 0x41u};
  Require(!CrossDaysOrsParser::DecodeCp932Strict(badLead.data(), badLead.size(),
                                                 &outUtf8, &err) &&
              err.status == OrsParseStatus::InvalidCp932,
          "Invalid CP932 byte 0x80 was not rejected");

  const std::vector<std::uint8_t> badTrail = {0x97u, 0x20u};
  Require(!CrossDaysOrsParser::DecodeCp932Strict(
              badTrail.data(), badTrail.size(), &outUtf8, &err) &&
              err.status == OrsParseStatus::InvalidCp932,
          "Invalid CP932 trail byte 0x20 was not rejected");

  const std::vector<std::uint8_t> truncLead = {0x97u};
  Require(!CrossDaysOrsParser::DecodeCp932Strict(
              truncLead.data(), truncLead.size(), &outUtf8, &err) &&
              err.status == OrsParseStatus::InvalidCp932,
          "Truncated CP932 lead byte was not rejected");

  const std::vector<std::uint8_t> unassigned = {0x85u, 0x40u};
  Require(!CrossDaysOrsParser::DecodeCp932Strict(
              unassigned.data(), unassigned.size(), &outUtf8, &err) &&
              err.status == OrsParseStatus::UnmappedCp932Character,
          "Unmapped CP932 pair 0x8540 was not distinguished as UnmappedCp932Character");

  // Structurally valid lead+trail pair 0x81AD is unmapped in CP932 -> must be
  // rejected as UnmappedCp932Character even when ASCII '?' is also present
  // (proving validation never relies on '?' count heuristics!).
  const std::vector<std::uint8_t> unmappedWithQ = {'?', 0x81u, 0xadu, '?'};
  Require(!CrossDaysOrsParser::DecodeCp932Strict(
              unmappedWithQ.data(), unmappedWithQ.size(), &outUtf8, &err) &&
              err.status == OrsParseStatus::UnmappedCp932Character,
          "Unmapped CP932 pair alongside '?' was not rejected");

  // Valid CP932 extensions (NEC 0x8740 '①', NEC 0x8754 'Ⅰ', IBM 0xFA4A 'Ⅰ',
  // NEC-IBM 0xED40 '纊', CP932 dash/tilde 0x815C '―' / 0x8160 '～', halfwidth
  // katakana 0xB1 'ｱ') MUST decode cleanly!
  const std::vector<std::uint8_t> cp932Ext = {
      0x87u, 0x40u, // ① (NEC special char, CP932 extension not in strict Shift-JIS)
      0x87u, 0x54u, // Ⅰ (NEC Roman numeral I, CP932 extension)
      0xfau, 0x4au, // Ⅰ (IBM extension, CP932 extension)
      0xedu, 0x40u, // 纊 (NEC-selected IBM extension)
      0x81u, 0x5cu, // ― (CP932 HORIZONTAL BAR / EM DASH)
      0x81u, 0x60u, // ～ (CP932 FULLWIDTH TILDE)
      0xb1u         // ｱ (halfwidth katakana)
  };
  const bool extOk = CrossDaysOrsParser::DecodeCp932Strict(
      cp932Ext.data(), cp932Ext.size(), &outUtf8, &err);
  Require(extOk && outUtf8.find("①") != std::string::npos &&
              outUtf8.find("Ⅰ") != std::string::npos &&
              outUtf8.find("纊") != std::string::npos &&
              outUtf8.find("ｱ") != std::string::npos &&
              outUtf8.find('?') == std::string::npos,
          "Valid CP932 extensions failed to decode cleanly: " + err.message);

  const std::vector<std::uint8_t> withNul = {'A', 0x00u, 'B'};
  Require(!CrossDaysOrsParser::DecodeCp932Strict(withNul.data(), withNul.size(),
                                                 &outUtf8, &err) &&
              err.status == OrsParseStatus::EmbeddedNul,
          "Embedded NUL in CP932 stream was not rejected");
  ++gPassed;
}

void TestOrsAllCommandsAndUnknownPreservation() {
  const std::string src =
      "# Synthetic full-command Cross Days ORS test\n"
      "[CreateBG]=\"00:00:00, BGS, BG01.PNG, 00:05:00\";\n"
      "[PlayBgm]=\"00:00:00, BGM01.OGG, 00:05:00\";\n"
      "[PlaySe]=\"00:00:01, 1, SE01.OGG, 00:00:12\";\n"
      "[PlayMovie]=\"00:00:02, MOV01.WMV, 0, 00:01:00\";\n"
      "[MoveSom]=\"00:00:03, 1, 00:00:10\";\n"
      "[PlayVoice]=\"00:00:04, V001.OGG, 0, yuu, 00:01:00\";\n"
      "[PrintText]=\"00:00:04, 勇気, こんにちは\\n世界！, 00:01:00\";\n"
      "[BlackFade]=\"00:01:00, IN, 00:01:12\";\n"
      "[WhiteFade]=\"00:01:12, OUT, 00:01:23\";\n"
      "[SetSELECT]=\"00:02:00, 選択肢Ａ, 選択肢Ｂ, 00:03:00\";\n"
      "[FutureCustomCmd]=\"00:03:00, alpha, beta\";\n"
      "[EndRoll]=\"00:03:00, 00:04:00\";\n"
      "[SkipFRAME]=\"00:04:00\";\n"
      "[Next]=\"00:04:12\";\n"
      "[Exit]=\"00:05:00\";\n"
      ";\n";

  OrsScript script;
  OrsParseError err;
  Require(CrossDaysOrsParser::ParseUtf8(src, &script, &err),
          "Full-command ORS parse failed: " + err.message);
  Require(script.commentLineCount == 1u, "Expected 1 comment line");
  Require(script.terminatorLineCount == 1u, "Expected 1 ';' line");
  Require(script.unknownCommandCount == 1u, "Expected 1 Unknown command");
  Require(script.events.size() == 15u, "Expected 15 preserved events");

  // Verify sequential ordinals (zero silent drops!).
  for (std::size_t i = 0u; i < script.events.size(); ++i)
    Require(script.events[i].ordinal == i, "Ordinal sequence drifted");

  Require(script.events[0].kind == OrsCommandKind::CreateBG &&
              script.events[0].resourcePath == "BG01.PNG",
          "CreateBG mismatch");
  Require(script.events[5].kind == OrsCommandKind::PlayVoice &&
              script.events[5].voiceShortCode == "yuu",
          "PlayVoice mismatch");
  Require(script.events[6].kind == OrsCommandKind::PrintText &&
              script.events[6].speaker == "勇気",
          "PrintText mismatch");
  Require(script.events[9].kind == OrsCommandKind::SetSELECT &&
              script.events[9].choices.size() == 2u &&
              script.events[9].choices[0] == "選択肢Ａ" &&
              script.events[9].choices[1] == "選択肢Ｂ",
          "SetSELECT mismatch");
  Require(script.events[10].kind == OrsCommandKind::Unknown &&
              script.events[10].rawCommand == "FutureCustomCmd" &&
              script.events[10].rawFields.size() == 3u &&
              script.events[10].rawFields[1] == "alpha" &&
              script.events[10].rawFields[2] == "beta",
          "Unknown command was not preserved verbatim");
  Require(script.events[11].kind == OrsCommandKind::EndRoll &&
              script.events[11].startTick == 3u * 24u &&
              script.events[11].endTick == 4u * 24u,
          "EndRoll 2-field mismatch");
  Require(script.events[14].kind == OrsCommandKind::Exit &&
              script.events[14].startTick == 5u * 24u,
          "Exit mismatch");

  // Escaping ASS override tags.
  Require(CrossDaysOrsParser::EscapeForAss("{tag}\\x\nline2") ==
              "\\{tag\\}\\\\x\\Nline2",
          "EscapeForAss failed");

  // Invalid timestamps & syntax rejections.
  Kotonoha_SceneTick tick = 0;
  Require(!CrossDaysOrsParser::ParseTimestamp24Fps("00:00:24", &tick, &err),
          "FF=24 should be rejected");
  Require(!CrossDaysOrsParser::ParseTimestamp24Fps("00:60:00", &tick, &err),
          "SS=60 should be rejected");
  Require(!CrossDaysOrsParser::ParseUtf8(
              "[PrintText]=\"00:00:10, 勇気, text, 00:00:05\";\n", &script,
              &err) &&
              err.status == OrsParseStatus::TimeRangeInverted,
          "Inverted time range should be rejected");
  Require(!CrossDaysOrsParser::ParseUtf8(
              "[PrintText]=\"00:00:00, 勇気, unterminated;\n", &script, &err) &&
              err.status == OrsParseStatus::UnterminatedQuote,
          "Unterminated quote should be rejected");
  Require(!CrossDaysOrsParser::ParseUtf8("[EndRoll]=\"00:00:00, a, b\";\n",
                                         &script, &err) &&
              err.status == OrsParseStatus::InvalidFieldCount,
          "EndRoll with 3 fields should be rejected");
  ++gPassed;
}

// ============================================================================
// 2. Speaker Registry & Cross Days styles.ass Consistency Tests
// ============================================================================
void TestSpeakerRegistryAndStylesAss() {
  CrossDaysSpeakerRegistry reg;
  Require(reg.KnownJapaneseLabelCount() == 88u,
          "Expected all 88 observed PrintText Japanese labels, got " +
              std::to_string(reg.KnownJapaneseLabelCount()));
  Require(reg.KnownVoiceCodeCount() >= 92u,
          "Expected >=92 non-empty PlayVoice codes, got " +
              std::to_string(reg.KnownVoiceCodeCount()));

  const fs::path stylesPath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  const auto style = Kotonoha::AssStyle::load(stylesPath.string());
  Require(!style.names.empty(), "Cross Days styles.ass parsed 0 styles");
  const std::set<std::string> styleNames(style.names.begin(),
                                         style.names.end());
  Require(styleNames.count("Default") == 1u, "styles.ass missing Default");

  // Every single registered profile MUST reference an existing style in styles.ass.
  for (const auto &p : reg.Profiles()) {
    Require(styleNames.count(p.assStyleName) == 1u,
            "Speaker '" + p.canonicalId + "' maps to missing ASS style '" +
                p.assStyleName + "'");
  }

  // Verify main cast resolution + fallback + localized alias decoupling.
  const auto yuu = reg.Resolve("勇気", "yuu");
  Require(yuu.matchedByJapaneseLabel && yuu.profile.canonicalId == "yuu" &&
              yuu.profile.assStyleName == "Yuu" && !yuu.usedFallback,
          "Yuu resolution mismatch");

  const auto roka = reg.Resolve("路夏", "rok");
  Require(roka.matchedByJapaneseLabel && roka.profile.assStyleName == "Roka",
          "Roka resolution mismatch");

  const auto chorus = reg.Resolve("世界・言葉・路夏・愛", "x10");
  Require(chorus.matchedByJapaneseLabel &&
              chorus.profile.category == SpeakerCategory::Chorus &&
              chorus.profile.assStyleName == "Chorus",
          "Chorus resolution mismatch");

  const auto narr = reg.Resolve("", "xxx");
  Require(narr.usedFallback &&
              narr.profile.category == SpeakerCategory::Narrator &&
              narr.profile.assStyleName == "Narrator",
          "Narrator fallback mismatch");

  const auto unk = reg.Resolve("未知の話者", "");
  Require(unk.usedFallback &&
              unk.profile.category == SpeakerCategory::Unknown &&
              unk.profile.assStyleName == "Default",
          "Unknown speaker did not fall back to Default");

  reg.SetLocalizedAlias("pt-BR", "yuu", "Yuuki");
  Require(reg.ResolveDisplayName("yuu", "pt-BR", "勇気") == "Yuuki",
          "Localized display alias lookup failed");
  // Localized display name NEVER changes canonical ASS style!
  Require(reg.Resolve("勇気", "yuu").profile.assStyleName == "Yuu",
          "Localized alias altered canonical ASS style");
  ++gPassed;
}

// ============================================================================
// 3. Universal Localization Tests (REQ-001 vs REQ-004 Independence)
// ============================================================================
void TestUniversalLocalization() {
  ScratchDir scratch;
  CrossDaysLocalization loc;

  // Defaults: UI locale = "en" (REQ-001), Narrative locale = "" (native JP).
  Require(loc.UiLocale() == "en", "Default UI locale must be 'en'");
  Require(!loc.HasNarrativeTranslation(),
          "Default narrative mode must preserve canonical Japanese");

  const std::string ors =
      "[SkipFRAME]=\"00:00:00\";\n"
      "[PrintText]=\"00:00:01, 勇気, 同じ台詞。, 00:01:00\";\n"
      "[PrintText]=\"00:01:00, 路夏, 同じ台詞。, 00:02:00\";\n"
      "[SetSELECT]=\"00:02:00, 残る, 帰る, 00:03:00\";\n"
      "[PrintText]=\"00:03:00, 誠, 共通の台詞。, 00:04:00\";\n"
      ";\n";
  OrsScript script;
  OrsParseError err;
  Require(CrossDaysOrsParser::ParseUtf8(ors, &script, &err),
          "Localization test ORS failed");

  const int nodeId =
      CrossDaysLocalization::DeriveDeterministicNodeId("Script/00/00-01.ORS");
  Require(nodeId >= 0 &&
              nodeId == CrossDaysLocalization::DeriveDeterministicNodeId(
                            "script\\00\\00-01.ors"),
          "Deterministic node ID must be non-negative and normalized");

  // Provisional ID registration (order-independent, collision-checked) +
  // future KTRF node ID migration without invalidating provisional translations.
  int provA = -1, provB = -1;
  std::string regErr;
  Require(loc.RegisterProvisionalScriptId("Script/00/00-01.ORS", &provA,
                                          &regErr) &&
              provA == nodeId,
          "RegisterProvisionalScriptId failed: " + regErr);
  Require(loc.RegisterProvisionalScriptId("script\\00\\00-01.ors", &provB,
                                          &regErr) &&
              provB == provA,
          "Normalized re-registration must succeed idempotently");
  Require(loc.BindKtrfMigrationId("Script/00/00-01.ORS", 42, &regErr) &&
              loc.ResolveEffectiveNodeId("Script/00/00-01.ORS") == 42,
          "KTRF migration binding failed: " + regErr);

  // Native Japanese mode returns canonical Japanese verbatim.
  const auto nativeRes =
      loc.Resolve(nodeId, 1u, LocalizationSlot::Text, "同じ台詞。");
  Require(nativeRes.text == "同じ台詞。" && !nativeRes.translated &&
              !nativeRes.hasDiagnosticError,
          "Native Japanese mode altered source text");

  // Changing UI locale MUST NOT activate or mutate narrative locale.
  loc.SetUiLocale("en");
  Require(!loc.HasNarrativeTranslation(),
          "Setting UI locale leaked into narrative translation");

  // Write valid Kotonoha::Translation JSON and load via LoadJsonFile.
  const fs::path ptJson = scratch.root / "pt-BR.json";
  const std::string jsonContent =
      "{\n"
      "  \"" + std::to_string(nodeId) + "\": {\n"
      "    \"@ors:1:text\": \"Primeira fala (ação, coração).\",\n"
      "    \"@ors:2:text\": \"Segunda fala distinta.\",\n"
      "    \"@ors:3:choice0\": \"Ficar aqui\",\n"
      "    \"@ors:3:choice1\": \"Voltar para casa\",\n"
      "    \"勇気\": \"Nome Traduzido Nao Deve Mudar Cor\"\n"
      "  },\n"
      "  \"nodo\": {\n"
      "    \"共通の台詞。\": \"Fala compartilhada.\"\n"
      "  }\n"
      "}\n";
  WriteFile(ptJson, jsonContent);

  std::string loadErr;
  Require(loc.LoadJsonFile(ptJson.string(), "pt-BR", &loadErr),
          "LoadJsonFile failed: " + loadErr);
  Require(loc.HasNarrativeTranslation() && loc.NarrativeLocale() == "pt-BR" &&
              loc.UiLocale() == "en",
          "Independent UI ('en') vs narrative ('pt-BR') locales failed");

  // Verify contextual disambiguation + choice slots + global nodo fallback.
  const auto r1 = loc.Resolve(nodeId, 1u, LocalizationSlot::Text, "同じ台詞。");
  const auto r2 = loc.Resolve(nodeId, 2u, LocalizationSlot::Text, "同じ台詞。");
  const auto c0 = loc.Resolve(nodeId, 3u, LocalizationSlot::Choice0, "残る");
  const auto c1 = loc.Resolve(nodeId, 3u, LocalizationSlot::Choice1, "帰る");
  const auto r4 =
      loc.Resolve(nodeId, 4u, LocalizationSlot::Text, "共通の台詞。");
  Require(r1.translated && r1.usedContextualKey &&
              r1.text == "Primeira fala (ação, coração).",
          "Contextual key @ors:1:text failed");
  Require(r2.translated && r2.usedContextualKey &&
              r2.text == "Segunda fala distinta.",
          "Contextual key @ors:2:text collision resolution failed");
  Require(c0.translated && c0.text == "Ficar aqui" && c1.translated &&
              c1.text == "Voltar para casa",
          "SetSELECT choice0/choice1 contextual localization failed");
  Require(r4.translated && r4.usedGlobalFallback &&
              r4.text == "Fala compartilhada.",
          "Global 'nodo' fallback failed");

  // Full coverage report must be complete.
  const auto sources = CrossDaysLocalization::ExtractSources(script, nodeId);
  Require(sources.size() == 5u, "Expected 5 extracted localizable items");
  const auto covOk = loc.ValidateCoverage(sources);
  Require(covOk.Complete() && covOk.totalChecked == 5u &&
              covOk.contextualHits == 4u && covOk.globalNodoHits == 1u,
          "Coverage report did not certify complete dictionary");

  // Blank contextual override must emit explicit error (NEVER silently fall back).
  loc.MutableDictionary().mutableSections()[std::to_string(nodeId)]
                                           ["@ors:1:text"] = "";
  const auto blankRes =
      loc.Resolve(nodeId, 1u, LocalizationSlot::Text, "同じ台詞。");
  Require(blankRes.hasDiagnosticError &&
              blankRes.diagnosticKind ==
                  LocalizationIssueKind::BlankContextualOverride,
          "Blank contextual override was not diagnosed");
  const auto covBlank = loc.ValidateCoverage(sources);
  Require(!covBlank.Complete() && covBlank.blankOverrides == 1u,
          "Coverage did not report blank contextual override");

  // Missing entry must emit Missing diagnostic.
  const auto missRes =
      loc.Resolve(nodeId, 99u, LocalizationSlot::Text, "未翻訳の台詞");
  Require(missRes.hasDiagnosticError &&
              missRes.diagnosticKind == LocalizationIssueKind::Missing &&
              missRes.text == "未翻訳の台詞",
          "Missing entry diagnostic failed");

  // Malformed JSON must be rejected.
  const fs::path badJson = scratch.root / "bad.json";
  WriteFile(badJson, "{ malformed json ");
  Require(!loc.LoadJsonFile(badJson.string(), "es", &loadErr) &&
              !loadErr.empty(),
          "Malformed translation JSON was accepted");

  // Future compatible GPK descriptor hook.
  Kotonoha::Translation gpkDict;
  gpkDict.mutableSections()["nodo"]["テスト"] = "Future GPK test";
  CrossDaysTranslationPackDescriptor gpkDesc;
  gpkDesc.format = TranslationPackFormat::FutureCompatibleGpk;
  gpkDesc.localeCode = "es";
  gpkDesc.sourcePath = "virtual://future-translation.gpk";
  Require(loc.AttachDictionary(std::move(gpkDict), gpkDesc, &loadErr) &&
              loc.Descriptor().format ==
                  TranslationPackFormat::FutureCompatibleGpk &&
              loc.Resolve(nodeId, 0u, LocalizationSlot::Text, "テスト").text ==
                  "Future GPK test",
          "FutureCompatibleGpk descriptor hook failed");
  ++gPassed;
}

// ============================================================================
// 4. Headless SubtitleScene + libass + SDL3 Software Rendering Integration
// ============================================================================
struct PixelScan {
  int totalNonBlack = 0;
  int minY = 99999;
  int maxY = -1;
  std::array<int, 4> targetColorMatches{};
};

PixelScan ScanPixels(Kotonoha::RendererRef renderer,
                     const std::array<std::array<int, 3>, 4> &palette) {
  Kotonoha::SurfacePtr pixels(SDL_RenderReadPixels(&renderer, nullptr));
  Require(bool(pixels), "SDL_RenderReadPixels failed in headless subtitle test");
  PixelScan scan;
  for (int y = 0; y < pixels->h; ++y) {
    for (int x = 0; x < pixels->w; ++x) {
      Uint8 r = 0, g = 0, b = 0, a = 0;
      Require(SDL_ReadSurfacePixel(pixels.get(), x, y, &r, &g, &b, &a),
              "SDL_ReadSurfacePixel failed");
      if (r > 12 || g > 12 || b > 12) {
        ++scan.totalNonBlack;
        scan.minY = std::min(scan.minY, y);
        scan.maxY = std::max(scan.maxY, y);
      }
      for (std::size_t i = 0u; i < palette.size(); ++i) {
        if (std::abs(int(r) - palette[i][0]) <= 18 &&
            std::abs(int(g) - palette[i][1]) <= 18 &&
            std::abs(int(b) - palette[i][2]) <= 18) {
          ++scan.targetColorMatches[i];
        }
      }
    }
  }
  return scan;
}

void ClearBlack(Kotonoha::RendererRef renderer) {
  Require(SDL_SetRenderDrawBlendMode(&renderer, SDL_BLENDMODE_NONE) &&
              SDL_SetRenderDrawColor(&renderer, 0, 0, 0, 255) &&
              SDL_RenderClear(&renderer),
          "Failed to clear SDL software renderer");
}

void TestHeadlessSubtitleSceneRendering() {
  ScratchDir scratch;

  // High-contrast synthetic ASS fixture to prove exact per-speaker color
  // dispatch in libass without any ambiguity, using canonical Cross Days style
  // names (Default=Red, Yuu=Green, Roka=Blue, Kotonoha=Yellow).
  const std::string colorAss =
      "[Script Info]\nScriptType: v4.00+\nPlayResX: 1280\nPlayResY: 720\n"
      "ScaledBorderAndShadow: yes\n"
      "[V4+ Styles]\n"
      "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, "
      "OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, "
      "ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, "
      "Alignment, MarginL, MarginR, MarginV, Encoding\n"
      "Style: Default,Noto Sans JP,46,&H000000FF,&H000000FF,&H00000000,"
      "&H00000000,0,0,0,0,100,100,0,0,1,1,0,2,40,40,42,1\n"
      "Style: Yuu,Noto Sans JP,46,&H0000FF00,&H0000FF00,&H00000000,"
      "&H00000000,0,0,0,0,100,100,0,0,1,1,0,2,40,40,42,1\n"
      "Style: Roka,Noto Sans JP,46,&H00FF0000,&H00FF0000,&H00000000,"
      "&H00000000,0,0,0,0,100,100,0,0,1,1,0,2,40,40,42,1\n"
      "Style: Kotonoha,Noto Sans JP,46,&H0000FFFF,&H0000FFFF,&H00000000,"
      "&H00000000,0,0,0,0,100,100,0,0,1,1,0,2,40,40,42,1\n";
  const fs::path assPath = scratch.root / "synthetic-colors.ass";
  WriteFile(assPath, colorAss);

  Kotonoha::EngineOptions options;
  options.rendererOverride = "software";
  options.persistSettings = false;
  options.subtitleStylePath = assPath.string();
  Kotonoha::Runtime runtime("Cross Days M2 Headless Subtitle QA", "1",
                            "org.kotonoha.crossdays.m2-test");
  Kotonoha::Engine engine(runtime, options);
  Require(engine.GetSubtitleStyle().has_value(),
          "Engine failed to load synthetic styles.ass");

  // Build synthetic ORS script testing:
  //  0..1s: Yuu (JP + English/PT-BR/ES/Cyrillic/Chinese via localization)
  //  1..2s: Roka (multiline \n + ASS special chars {literal}\tag)
  //  2..3s: Kotonoha (overlaps BlackFade to test fade overlay layering)
  //  3..4s: Unknown speaker -> Default fallback
  //  4..5s: Empty gap (no subtitle)
  const std::string ors =
      "[PrintText]=\"00:00:00, 勇気, 日本語の字幕テスト, 00:01:00\";\n"
      "[PrintText]=\"00:01:00, 路夏, 一行目\\n二行目, 00:02:00\";\n"
      "[BlackFade]=\"00:02:00, IN, 00:03:00\";\n"
      "[PrintText]=\"00:02:00, 言葉, フェード上の字幕, 00:03:00\";\n"
      "[PrintText]=\"00:03:00, 未登録キャラ, フォールバック, 00:04:00\";\n"
      ";\n";
  OrsScript script;
  OrsParseError err;
  Require(CrossDaysOrsParser::ParseUtf8(ors, &script, &err),
          "Headless test ORS parse failed: " + err.message);

  CrossDaysSpeakerRegistry speakers;
  CrossDaysSubtitleController controller(engine, 1280, 720);
  controller.BindScript(script, 10, speakers, nullptr, 46.0f);

  auto &renderer = engine.GetRenderer();
  constexpr std::array<std::array<int, 3>, 4> kPalette{{
      {255, 0, 0},   // 0: Default (Red)
      {0, 255, 0},   // 1: Yuu (Green)
      {0, 0, 255},   // 2: Roka (Blue)
      {255, 255, 0}, // 3: Kotonoha (Yellow)
  }};

  // 1) Native Japanese rendering + speaker color check (Yuu = Green).
  ClearBlack(renderer);
  controller.setPosition(0.5);
  controller.render(renderer, 1.0f);
  const auto jpScan = ScanPixels(renderer, kPalette);
  Require(jpScan.targetColorMatches[1] > 100 &&
              jpScan.targetColorMatches[0] == 0 &&
              jpScan.targetColorMatches[2] == 0,
          "Japanese Yuu cue did not render in Yuu green style");

  // 2) Multiline '\n' -> '\N' height check (Roka = Blue).
  ClearBlack(renderer);
  controller.setPosition(1.5);
  controller.render(renderer, 1.0f);
  const auto multiScan = ScanPixels(renderer, kPalette);
  const int singleHeight = jpScan.maxY - jpScan.minY;
  const int multiHeight = multiScan.maxY - multiScan.minY;
  Require(multiScan.targetColorMatches[2] > 100 &&
              multiHeight > singleHeight + 15,
          "Multiline Roka cue did not expand vertical bounding box");

  // 3) Fade overlay layering: subtitles ABOVE BlackFade preserve Kotonoha Yellow.
  ClearBlack(renderer);
  controller.setPosition(2.5);
  controller.RenderWithFadeOverlay(renderer, 1.0f, true);
  const auto fadeAbove = ScanPixels(renderer, kPalette);
  Require(fadeAbove.targetColorMatches[3] > 100,
          "Subtitles above BlackFade did not preserve crisp Kotonoha Yellow");

  // 4) Unknown speaker -> Default Red fallback.
  ClearBlack(renderer);
  controller.setPosition(3.5);
  controller.render(renderer, 1.0f);
  const auto fallbackScan = ScanPixels(renderer, kPalette);
  Require(fallbackScan.targetColorMatches[0] > 100 &&
              fallbackScan.targetColorMatches[1] == 0,
          "Unknown speaker did not render with Default Red fallback");

  // 5) Temporal seek to empty gap -> zero subtitle pixels, then seek back.
  ClearBlack(renderer);
  controller.setPosition(4.5);
  controller.render(renderer, 1.0f);
  const auto gapScan = ScanPixels(renderer, kPalette);
  Require(gapScan.totalNonBlack == 0,
          "Gap at 4.5s unexpectedly drew subtitle pixels");

  ClearBlack(renderer);
  controller.setPosition(0.5);
  controller.render(renderer, 1.0f);
  Require(ScanPixels(renderer, kPalette).targetColorMatches[1] > 100,
          "Backward temporal seek to 0.5s failed to redraw Yuu cue");

  // 6) Live multilingual localization (EN, PT-BR accents, ES, Cyrillic, Chinese)
  // + ASS special chars '{...}\\' + live translationChanged() preserving speaker
  // color even when speaker label is translated in JSON!
  CrossDaysLocalization loc;
  Kotonoha::Translation dict;
  auto &sec = dict.mutableSections()["10"];
  sec["@ors:0:text"] = "PT-BR: Ação, coração! ES: ¡Niño! EN: Hello!";
  sec["@ors:1:text"] = "{literal}\\tag\nПривет мир! 中文测试";
  sec["勇気"] = "SpeakerTranslatedNameMustNotBreakColor";
  sec["路夏"] = "AnotherTranslatedSpeakerName";
  CrossDaysTranslationPackDescriptor desc;
  desc.format = TranslationPackFormat::KotonohaJson;
  desc.localeCode = "multi";
  std::string errMsg;
  Require(loc.AttachDictionary(std::move(dict), desc, &errMsg),
          "AttachDictionary failed: " + errMsg);

  controller.SetLocalization(&loc);
  // Cue 0: PT-BR/ES/EN still renders in Yuu Green!
  ClearBlack(renderer);
  controller.setPosition(0.5);
  controller.render(renderer, 1.0f);
  const auto multiLang0 = ScanPixels(renderer, kPalette);
  Require(multiLang0.targetColorMatches[1] > 150 &&
              multiLang0.targetColorMatches[0] == 0,
          "PT-BR/ES/EN localized cue lost Yuu Green style or failed to render");

  // Cue 1: '{literal}\\tag\nПривет мир! 中文测试' still renders in Roka Blue!
  ClearBlack(renderer);
  controller.setPosition(1.5);
  controller.render(renderer, 1.0f);
  const auto multiLang1 = ScanPixels(renderer, kPalette);
  Require(multiLang1.targetColorMatches[2] > 150 &&
              multiLang1.targetColorMatches[0] == 0,
          "Cyrillic/Chinese/ASS-escaped cue failed to render in Roka Blue");

  // Live translationChanged() mutates dictionary and immediately reflects in
  // active cues while keeping canonical ASS speaker style intact.
  loc.MutableDictionary().mutableSections()["10"]["@ors:0:text"] =
      "Live updated translation!";
  controller.translationChanged("日本語の字幕テスト",
                                "PT-BR: Ação, coração! ES: ¡Niño! EN: Hello!",
                                "Live updated translation!");
  Require(controller.ActiveLocalizedCues()[0].text ==
                  "Live updated translation!" &&
              controller.ActiveLocalizedCues()[0].speaker == "Yuu",
          "Live translationChanged() failed or corrupted canonical ASS style");

  // 7) Scale & positioning test (0.5x render scale) + clear() check.
  Require(SDL_SetRenderScale(&renderer, 0.5f, 0.5f),
          "SDL_SetRenderScale failed");
  ClearBlack(renderer);
  controller.setPosition(0.5);
  controller.render(renderer, 0.5f);
  const auto scaledScan = ScanPixels(renderer, kPalette);
  Require(scaledScan.totalNonBlack > 100 &&
              scaledScan.maxY > 0 && scaledScan.maxY < jpScan.maxY,
          "Scaled 0.5x subtitle render failed to draw scaled cue pixels");
  Require(SDL_SetRenderScale(&renderer, 1.0f, 1.0f),
          "SDL_SetRenderScale reset failed");

  controller.ClearScript();
  ClearBlack(renderer);
  controller.setPosition(0.5);
  controller.render(renderer, 1.0f);
  Require(ScanPixels(renderer, kPalette).totalNonBlack == 0,
          "ClearScript() left stale subtitle pixels on screen");

  // 8) Verify loading the real Cross Days game-assets/styles.ass directly into
  // SubtitleController and rendering without errors.
  const fs::path realStyles =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass";
  controller.setStyle(Kotonoha::AssStyle::load(realStyles.string()));
  controller.BindScript(script, 10, speakers, nullptr, 46.0f);
  ClearBlack(renderer);
  controller.setPosition(0.5);
  controller.render(renderer, 1.0f);
  const auto realStyleScan = ScanPixels(renderer, kPalette);
  Require(realStyleScan.totalNonBlack > 100,
          "Rendering with real games/cross-days/game-assets/styles.ass drew 0 "
          "pixels");
  ++gPassed;
}

// ============================================================================
// 5. CMAP Parser Synthetic Tests
// ============================================================================
void TestCmapParser() {
  // Valid 4x3 CMAP (8 + 12 = 20 bytes).
  std::vector<std::uint8_t> cmap = {
      4, 0, 0, 0, // width = 4
      3, 0, 0, 0, // height = 3
      0, 1, 1, 0,
      0, 2, 2, 5,
      0, 0, 5, 5,
  };
  CrossDaysCmap parsed;
  CmapParseError err;
  Require(parsed.Parse(cmap.data(), cmap.size(), &err) && parsed.Valid(),
          "Valid 4x3 CMAP failed: " + err.message);
  Require(parsed.Width() == 4 && parsed.Height() == 3, "Dimensions mismatch");
  Require(parsed.HitAt(0, 0) == 0 && parsed.HitAt(1, 0) == 1 &&
              parsed.HitAt(2, 1) == 2 && parsed.HitAt(3, 2) == 5,
          "HitAt coordinates mismatch");
  Require(parsed.HitAt(-1, 0) == -1 && parsed.HitAt(4, 0) == -1 &&
              parsed.HitAt(0, 3) == -1,
          "Out-of-bounds HitAt must return -1");
  const auto ids = parsed.UniqueHitboxIds();
  Require(ids == std::vector<std::uint8_t>({0, 1, 2, 5}),
          "UniqueHitboxIds mismatch");
  Require(parsed.CountPixels(5u) == 3u, "CountPixels mismatch");

  // Truncated header (< 8 bytes).
  Require(!parsed.Parse(cmap.data(), 7u, &err) &&
              err.status == CmapParseStatus::HeaderTruncated,
          "Truncated header was not rejected");

  // Truncated payload (8 + 11 != 20).
  Require(!parsed.Parse(cmap.data(), 19u, &err) &&
              err.status == CmapParseStatus::PayloadSizeMismatch,
          "Truncated CMAP payload was not rejected");

  // Trailing extra byte (8 + 13 != 20).
  cmap.push_back(0u);
  Require(!parsed.Parse(cmap.data(), cmap.size(), &err) &&
              err.status == CmapParseStatus::PayloadSizeMismatch,
          "Oversized CMAP payload was not rejected");

  // Zero/negative/overflow dimensions.
  const std::vector<std::uint8_t> zeroDim = {0, 0, 0, 0, 4, 0, 0, 0};
  Require(!parsed.Parse(zeroDim.data(), zeroDim.size(), &err) &&
              err.status == CmapParseStatus::InvalidDimensions,
          "Zero width CMAP was not rejected");

  const std::vector<std::uint8_t> negDim = {0xff, 0xff, 0xff, 0xff, 4, 0, 0, 0};
  Require(!parsed.Parse(negDim.data(), negDim.size(), &err) &&
              err.status == CmapParseStatus::InvalidDimensions,
          "Negative width CMAP was not rejected");

  const std::vector<std::uint8_t> hugeDim = {0x00, 0x00, 0x01, 0x00,
                                             0x00, 0x00, 0x01, 0x00};
  Require(!parsed.Parse(hugeDim.data(), hugeDim.size(), &err) &&
              err.status == CmapParseStatus::InvalidDimensions,
          "Excessive CMAP dimensions were not rejected");
  ++gPassed;
}

} // namespace

int main() {
  try {
    TestOrsCp932StrictEncoding();
    TestOrsAllCommandsAndUnknownPreservation();
    TestSpeakerRegistryAndStylesAss();
    TestUniversalLocalization();
    TestHeadlessSubtitleSceneRendering();
    TestCmapParser();
    std::cout << "CrossDaysM2Tests PASS (" << gPassed
              << "/6 test groups succeeded)\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CrossDaysM2Tests FAIL: " << ex.what() << "\n";
    return 1;
  }
}
