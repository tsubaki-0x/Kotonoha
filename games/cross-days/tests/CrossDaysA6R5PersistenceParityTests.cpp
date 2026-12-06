#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysGameRuntime.hpp>
#include <CrossDays/CrossDaysGameplayBridge.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysPersistenceCodec.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>
#include <CrossDays/CrossDaysSpeakerRegistry.hpp>
#include <CrossDays/CrossDaysUiModels.hpp>

#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/Runtime.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

// A6-R5 independent persistence & runtime validation suite (REQ-002 / REQ-006):
//  1. Independent C++ FlgH reference encoder/decoder (VLQ 1..5B signed incl.
//     negatives, UTF-16LE XOR 0xFF, VT_I4/VT_R4/VT_BSTR/VT_BOOL, error matrix).
//  2. Independent C++ SLog reference encoder/decoder (tag=1 with floatBits
//     0x3f800000 = 1.0f from _GetVersionToRoute@0, tag=3 delta history, tag=4
//     choice, tag=0 terminator, version mismatch rejection, retail SaveFile
//     read-only parse when present).
//  3. Independent Config.DAT (DFLT+zlib + uncompressed plain-text fallback
//     FUN_00439540) + all 15 retail keys round-trip via CrossDaysUiModels.
//  4. Full 100-slot Save/Load, FILMEngine/SaveFile00%d metadata, BackSel=-1 on
//     Load (FUN_004145b0), zero thumbnails, [End%02d]=" & AllClear unlock rules,
//     Dual Baselines A & B, atomic write & corruption isolation.
//  5. Exact retail Read-Scene timing (FUN_00417510: NEVER on entry; ONLY on
//     forward scene completion when !replayReadSuppression) + Enable Skip gate.
//  6. Nested integer refcount Pause/Resume (DAT_0048c984+0x178, §19) +
//     real Kotonoha::MediaPlayer::bufferedAudioSeconds() PCM pipeline (§20).

namespace {

namespace fs = std::filesystem;

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

fs::path MakeTempDir(const char *tag) {
  const auto dir = fs::temp_directory_path() /
                   (std::string("cross-days-a6r5-") + tag + "-" +
                    std::to_string(SDL_GetPerformanceCounter()));
  fs::create_directories(dir);
  return dir;
}

// ---------------------------------------------------------------------------
// Independent reference VLQ / UTF-16LE XOR / FlgH / SLog codecs built directly
// from CrossDays.exe (FUN_00433020, FUN_00431cda, FUN_0041aae0, FUN_0041bfd0):
//  - VLQ: big-endian 7-bit groups (1..5 bytes), bit7=continuation, bit6=sign
//    (one's-complement ~value for negative int32), bits0..5=top 6 bits.
//  - UTF-16LE XOR string: VLQ(codeUnitCount) + codeUnit[i] ^ uint16_t(i).
// ---------------------------------------------------------------------------
void RefWriteVlq(std::vector<std::uint8_t> *out, std::int32_t value) {
  const bool neg = value < 0;
  const std::uint32_t raw = static_cast<std::uint32_t>(value);
  std::uint32_t mag = neg ? ~raw : raw;
  std::uint8_t groups[5] = {};
  int count = 0;
  // Collect bottom 7-bit groups until remaining fits in 6 bits (< 0x40).
  while (mag >= 0x40u) {
    groups[count++] = static_cast<std::uint8_t>(mag & 0x7Fu);
    mag >>= 7u;
  }
  std::uint8_t first = static_cast<std::uint8_t>(mag & 0x3Fu);
  if (neg)
    first |= 0x40u;
  if (count > 0)
    first |= 0x80u;
  out->push_back(first);
  for (int i = count - 1; i >= 0; --i) {
    std::uint8_t b = groups[i];
    if (i > 0)
      b |= 0x80u;
    out->push_back(b);
  }
}

bool RefReadVlq(const std::vector<std::uint8_t> &buf, std::size_t *pos,
                std::int32_t *out) {
  if (*pos >= buf.size())
    return false;
  std::uint8_t b = buf[(*pos)++];
  const bool neg = (b & 0x40u) != 0u;
  std::uint32_t mag = static_cast<std::uint32_t>(b & 0x3Fu);
  int groups = 1;
  while ((b & 0x80u) != 0u) {
    if (*pos >= buf.size() || groups >= 5)
      return false;
    b = buf[(*pos)++];
    mag = (mag << 7u) | static_cast<std::uint32_t>(b & 0x7Fu);
    ++groups;
  }
  *out = neg ? static_cast<std::int32_t>(~mag) : static_cast<std::int32_t>(mag);
  return true;
}

void RefWriteXorU16(std::vector<std::uint8_t> *out,
                    const std::u16string &text) {
  RefWriteVlq(out, static_cast<std::int32_t>(text.size()));
  for (std::size_t i = 0; i < text.size(); ++i) {
    const std::uint16_t raw =
        static_cast<std::uint16_t>(text[i]) ^ static_cast<std::uint16_t>(i);
    out->push_back(static_cast<std::uint8_t>(raw & 0xFFu));
    out->push_back(static_cast<std::uint8_t>((raw >> 8u) & 0xFFu));
  }
}

void RefWriteU32Le(std::vector<std::uint8_t> *out, std::uint32_t v) {
  for (int i = 0; i < 4; ++i)
    out->push_back(static_cast<std::uint8_t>((v >> (8u * i)) & 0xFFu));
}

std::vector<std::uint8_t>
RefEncodeFlgH(const CrossDays::CrossDaysFlgH &node) {
  std::vector<std::uint8_t> out = {'F', 'l', 'g', 'H'};
  RefWriteVlq(&out, static_cast<std::int32_t>(node.entries.size()));
  for (const auto &e : node.entries) {
    RefWriteXorU16(&out, e.key);
    RefWriteVlq(&out, e.identifier);
    RefWriteVlq(&out, e.type);
    if (e.type == 3) {
      RefWriteVlq(&out, e.integer);
    } else if (e.type == 4) {
      RefWriteU32Le(&out, e.floatBits);
    } else if (e.type == 8) {
      RefWriteXorU16(&out, e.stringValue);
    } else if (e.type == 11) {
      RefWriteVlq(&out,
                  static_cast<std::int32_t>(static_cast<std::int16_t>(e.integer)));
    } else {
      throw std::runtime_error("RefEncodeFlgH unsupported type");
    }
  }
  return out;
}

std::vector<std::uint8_t>
RefEncodeSLog(const CrossDays::CrossDaysSLog &node) {
  std::vector<std::uint8_t> out = {'S', 'L', 'o', 'g'};
  for (const auto &rec : node.records) {
    RefWriteVlq(&out, rec.tag);
    if (rec.tag == 1) {
      RefWriteXorU16(&out, rec.name);
      RefWriteU32Le(&out, rec.floatBits);
      const auto flg = RefEncodeFlgH(rec.flags);
      out.insert(out.end(), flg.begin(), flg.end());
    } else if (rec.tag == 3) {
      RefWriteXorU16(&out, rec.name);
      RefWriteXorU16(&out, rec.secondary);
      RefWriteVlq(&out, rec.integer);
      const auto flg = RefEncodeFlgH(rec.flags);
      out.insert(out.end(), flg.begin(), flg.end());
    } else if (rec.tag == 4) {
      RefWriteXorU16(&out, rec.name);
      RefWriteVlq(&out, rec.integer);
    } else {
      throw std::runtime_error("RefEncodeSLog unsupported tag");
    }
  }
  RefWriteVlq(&out, 0);
  return out;
}

// ---------------------------------------------------------------------------
// Synthetic WAV + in-memory AssetProvider for §19 & §20 ScenePlayer tests.
// ---------------------------------------------------------------------------
std::vector<Uint8> MakeSyntheticWavPcm16Stereo(double durationSec,
                                               double freqHz,
                                               int sampleRate = 48000) {
  const std::uint32_t numFrames =
      static_cast<std::uint32_t>(std::llround(durationSec * sampleRate));
  const std::uint32_t dataBytes = numFrames * 4u;
  std::vector<Uint8> out;
  out.reserve(44u + dataBytes);
  auto pushU16 = [&](std::uint16_t v) {
    out.push_back(static_cast<Uint8>(v & 0xFFu));
    out.push_back(static_cast<Uint8>((v >> 8u) & 0xFFu));
  };
  auto pushU32 = [&](std::uint32_t v) {
    for (int i = 0; i < 4; ++i)
      out.push_back(static_cast<Uint8>((v >> (8u * i)) & 0xFFu));
  };
  auto pushTag = [&](const char *tag) {
    for (int i = 0; i < 4; ++i)
      out.push_back(static_cast<Uint8>(tag[i]));
  };
  pushTag("RIFF");
  pushU32(36u + dataBytes);
  pushTag("WAVE");
  pushTag("fmt ");
  pushU32(16u);
  pushU16(1u);
  pushU16(2u);
  pushU32(static_cast<std::uint32_t>(sampleRate));
  pushU32(static_cast<std::uint32_t>(sampleRate) * 4u);
  pushU16(4u);
  pushU16(16u);
  pushTag("data");
  pushU32(dataBytes);
  constexpr double kTwoPi = 6.28318530717958647692;
  for (std::uint32_t i = 0u; i < numFrames; ++i) {
    const double t = static_cast<double>(i) / static_cast<double>(sampleRate);
    const double s = std::sin(kTwoPi * freqHz * t) * 0.4;
    const std::int16_t sample = static_cast<std::int16_t>(s * 32767.0);
    pushU16(static_cast<std::uint16_t>(sample));
    pushU16(static_cast<std::uint16_t>(sample));
  }
  return out;
}

class InMemoryAssetProvider final : public Kotonoha::AssetProvider {
public:
  std::string name() const override { return "SyntheticA6R5Audio"; }
  void Put(std::string id, std::vector<Uint8> data) {
    blobs_[std::move(id)] = std::move(data);
  }
  void Erase(const std::string &id) { blobs_.erase(id); }

protected:
  bool containsAsset(const std::string &id) const override {
    return blobs_.find(id) != blobs_.end();
  }
  std::vector<Uint8> readAsset(const std::string &id) const override {
    const auto it = blobs_.find(id);
    if (it == blobs_.end())
      throw std::runtime_error("Missing synthetic asset: " + id);
    return it->second;
  }
  std::vector<std::string> listAsset(const std::string &prefix) const override {
    std::vector<std::string> out;
    for (const auto &[k, _] : blobs_) {
      if (prefix.empty() || k.rfind(prefix, 0u) == 0u)
        out.push_back(k);
    }
    return out;
  }

private:
  std::map<std::string, std::vector<Uint8>> blobs_;
};

CrossDays::OrsScript ParseOrs(const std::string &text) {
  CrossDays::OrsScript s;
  CrossDays::OrsParseError err;
  Require(CrossDays::CrossDaysOrsParser::ParseCp932Bytes(
              reinterpret_cast<const std::uint8_t *>(text.data()), text.size(),
              &s, &err),
          "Failed to parse synthetic ORS: " + err.message);
  return s;
}

// ---------------------------------------------------------------------------
// Test 1: Independent FlgH reference codec & adversarial boundary matrix
// ---------------------------------------------------------------------------
void Test1IndependentFlgHCodec() {
  using namespace CrossDays;
  CrossDaysFlgH node;
  const std::vector<std::int32_t> vlqEdges = {
      0, 1, 63, 64, 127, 8191, 8192, 1000000, -1, -63, -64, -65, -8192,
      -1000000};
  for (std::size_t i = 0; i < vlqEdges.size(); ++i) {
    CrossDaysFlgHEntry e;
    e.key = CrossDaysPersistenceCodec::Utf8ToU16("K_" + std::to_string(i));
    e.identifier = vlqEdges[i];
    e.type = 3; // VT_I4
    e.integer = vlqEdges[vlqEdges.size() - 1u - i];
    node.entries.push_back(std::move(e));
  }
  {
    CrossDaysFlgHEntry f;
    f.key = u"ROUTE_VER";
    f.identifier = -1;
    f.type = 4; // VT_R4
    f.floatBits = 0x3f800000u; // 1.0f
    node.entries.push_back(std::move(f));
  }
  {
    CrossDaysFlgHEntry s;
    s.key = u"FILMEngine/SaveFile000";
    s.identifier = -1;
    s.type = 8; // VT_BSTR
    s.stringValue = u"2026/11/26 20:00:00\u7b2c1\u8a71";
    node.entries.push_back(std::move(s));
  }
  {
    CrossDaysFlgHEntry b;
    b.key = u"AllClear";
    b.identifier = -1;
    b.type = 11; // VT_BOOL
    b.integer = 1;
    node.entries.push_back(std::move(b));
  }

  const auto refBytes = RefEncodeFlgH(node);
  std::vector<std::uint8_t> prodBytes;
  std::string err;
  Require(CrossDaysPersistenceCodec::SerializeFlgH(node, &prodBytes, &err),
          "SerializeFlgH failed: " + err);
  Require(prodBytes == refBytes,
          "SerializeFlgH wire bytes differ from independent FlgH reference");

  CrossDaysFlgH parsed;
  Require(CrossDaysPersistenceCodec::ParseFlgH(refBytes, &parsed, &err),
          "ParseFlgH failed: " + err);
  Require(parsed.entries.size() == node.entries.size(),
          "ParseFlgH entry count mismatch");
  for (std::size_t i = 0; i < node.entries.size(); ++i) {
    Require(parsed.entries[i].key == node.entries[i].key,
            "FlgH key mismatch at " + std::to_string(i));
    Require(parsed.entries[i].identifier == node.entries[i].identifier,
            "FlgH identifier mismatch at " + std::to_string(i));
    Require(parsed.entries[i].type == node.entries[i].type,
            "FlgH type mismatch at " + std::to_string(i));
    if (node.entries[i].type == 4) {
      Require(parsed.entries[i].floatBits == node.entries[i].floatBits,
              "FlgH floatBits mismatch");
    } else if (node.entries[i].type == 8) {
      Require(parsed.entries[i].stringValue == node.entries[i].stringValue,
              "FlgH stringValue mismatch");
    } else {
      Require(parsed.entries[i].integer == node.entries[i].integer,
              "FlgH integer mismatch at " + std::to_string(i));
    }
  }

  // Adversarial rejection checks
  {
    auto badMagic = refBytes;
    badMagic[0] = 'X';
    CrossDaysFlgH tmp;
    Require(!CrossDaysPersistenceCodec::ParseFlgH(badMagic, &tmp, &err),
            "Bad FlgH magic must be rejected");
  }
  {
    auto trunc = refBytes;
    trunc.pop_back();
    CrossDaysFlgH tmp;
    Require(!CrossDaysPersistenceCodec::ParseFlgH(trunc, &tmp, &err),
            "Truncated FlgH must be rejected");
  }
  {
    auto trailing = refBytes;
    trailing.push_back(0xAAu);
    CrossDaysFlgH tmp;
    Require(!CrossDaysPersistenceCodec::ParseFlgH(trailing, &tmp, &err),
            "Trailing garbage in FlgH must be rejected");
  }
  {
    // Independent VLQ sanity check on signed edge values
    std::vector<std::uint8_t> vlqBuf;
    for (std::int32_t v : vlqEdges)
      RefWriteVlq(&vlqBuf, v);
    std::size_t pos = 0;
    for (std::int32_t v : vlqEdges) {
      std::int32_t got = 0;
      Require(RefReadVlq(vlqBuf, &pos, &got) && got == v,
              "Ref VLQ round-trip failed for " + std::to_string(v));
    }
  }
  std::cout << "[PASS] Test1IndependentFlgHCodec\n";
}

// ---------------------------------------------------------------------------
// Test 2: Independent SLog reference codec + retail SaveFile0041..43.DAT check
// ---------------------------------------------------------------------------
void Test2IndependentSLogAndRetailSaves() {
  using namespace CrossDays;
  CrossDaysSLog slog;
  {
    CrossDaysSLogRecord mainRec;
    mainRec.tag = 1;
    mainRec.name = u"01/01-00-A00";
    mainRec.floatBits = CrossDaysPersistence::kRetailRouteVersionBits; // 1.0f
    CrossDaysFlgHEntry f;
    f.key = u"BackSel";
    f.identifier = -1;
    f.type = 3;
    f.integer = 2;
    mainRec.flags.entries.push_back(f);
    slog.records.push_back(std::move(mainRec));
  }
  {
    CrossDaysSLogRecord delta1;
    delta1.tag = 3;
    delta1.name = u"01/01-00-A00";
    delta1.secondary = u"SP100";
    delta1.integer = 0;
    CrossDaysFlgHEntry d;
    d.key = u"C_ROKA";
    d.identifier = -1;
    d.type = 3;
    d.integer = 5;
    delta1.flags.entries.push_back(d);
    slog.records.push_back(std::move(delta1));
  }
  {
    CrossDaysSLogRecord choiceRec;
    choiceRec.tag = 4;
    choiceRec.name = u"01/01-01-B01";
    choiceRec.integer = 0;
    slog.records.push_back(std::move(choiceRec));
  }

  const auto refBytes = RefEncodeSLog(slog);
  std::vector<std::uint8_t> prodBytes;
  std::string err;
  Require(CrossDaysPersistenceCodec::SerializeSLog(slog, &prodBytes, &err),
          "SerializeSLog failed: " + err);
  Require(prodBytes == refBytes,
          "SerializeSLog wire bytes differ from independent SLog reference");

  CrossDaysSLog parsed;
  Require(CrossDaysPersistenceCodec::ParseSLog(refBytes, &parsed, &err),
          "ParseSLog failed: " + err);
  Require(parsed.records.size() == 3u, "SLog record count mismatch");
  Require(parsed.records[0].tag == 1 &&
              parsed.records[0].floatBits == 0x3f800000u,
          "SLog main record tag=1 floatBits must equal 1.0f (0x3f800000)");
  Require(parsed.records[1].tag == 3 &&
              parsed.records[1].flags.entries.size() == 1u,
          "SLog tag=3 delta history mismatch");
  Require(parsed.records[2].tag == 4 && parsed.records[2].integer == 0,
          "SLog tag=4 choice record mismatch");

  // Reject unknown tag (tag=2) & trailing bytes
  {
    std::vector<std::uint8_t> bad = {'S', 'L', 'o', 'g', 2u, 0u};
    CrossDaysSLog tmp;
    Require(!CrossDaysPersistenceCodec::ParseSLog(bad, &tmp, &err),
            "SLog unknown tag=2 must be rejected");
  }
  {
    auto trail = refBytes;
    trail.push_back(0x01u);
    CrossDaysSLog tmp;
    Require(!CrossDaysPersistenceCodec::ParseSLog(trail, &tmp, &err),
            "SLog trailing byte must be rejected");
  }

  // Read-only forensic check of real retail SaveFile0041..43.DAT when present.
  const fs::path retailSaveDir =
      R"(D:\Dev\_research\CrossDays-Laboratory-20261123\references\retail-save-samples)";
  const std::vector<std::pair<std::string, std::size_t>> retailSamples = {
      {"SaveFile0041.DAT", 1u},
      {"SaveFile0042.DAT", 1u},
      {"SaveFile0043.DAT", 2u}};
  int verifiedRetailSaves = 0;
  for (const auto &[fname, expectedRecs] : retailSamples) {
    const fs::path p = retailSaveDir / fname;
    if (!fs::exists(p))
      continue;
    std::vector<std::uint8_t> bytes;
    Require(CrossDaysPersistence::ReadFileBytes(p, &bytes, &err),
            "ReadFileBytes failed on " + fname + ": " + err);
    CrossDaysSLog retailSlog;
    Require(CrossDaysPersistenceCodec::ParseSLog(bytes, &retailSlog, &err),
            "ParseSLog failed on retail " + fname + ": " + err);
    Require(retailSlog.records.size() == expectedRecs,
            "Retail " + fname + " record count mismatch");
    Require(retailSlog.records[0].tag == 1 &&
                retailSlog.records[0].floatBits == 0x3f800000u,
            "Retail " + fname + " main record floatBits != 1.0f");
    std::vector<std::uint8_t> reencoded;
    Require(
        CrossDaysPersistenceCodec::SerializeSLog(retailSlog, &reencoded, &err),
        "SerializeSLog failed on retail " + fname + ": " + err);
    Require(reencoded == bytes,
            "Retail " + fname + " round-trip bytes must be 100% identical");
    ++verifiedRetailSaves;
  }
  std::cout << "[PASS] Test2IndependentSLogAndRetailSaves (retail_samples="
            << verifiedRetailSaves << ")\n";
}

// ---------------------------------------------------------------------------
// Test 3: Config.DAT (DFLT+zlib + plain-text fallback) & all 15 retail keys
// ---------------------------------------------------------------------------
void Test3ConfigDatAndAll15RetailKeys() {
  using namespace CrossDays;

  CrossDaysUiOptionsState opt;
  opt.bgmVolume = 0.7f;
  opt.seVolume = 0.6f;
  opt.voiceVolume = 0.9f;
  opt.masterMuted = false;
  opt.menVoiceEnabled = false;
  opt.textViewEnabled = true;
  opt.skipReadOnly = true;
  opt.superSkipEnabled = true;
  opt.widescreen16x9 = true;
  opt.fullscreen = false;
  opt.autoDrawAlwaysVisible = false;
  opt.useSom = true;

  const CrossDaysConfigData cfg = CrossDaysUiModels::OptionsToConfigDat(opt);
  const std::vector<std::string> expectedRetailKeys = {
      "MasterVolume", "VoiceVolume", "BgmVolume",    "SeVolume",  "TextView",
      "MenVoice",     "Mute",        "Skip",         "Wheel",     "AutoDraw",
      "SuperSkip",    "UseSOM",      "UseAgate",     "AutoMode",  "WindowWidth",
      "WindowHeight", "FullScreen"};
  for (const auto &k : expectedRetailKeys) {
    Require(cfg.values.find(k) != cfg.values.end(),
            "OptionsToConfigDat missing key: " + k);
  }
  Require(cfg.values.at("MasterVolume") == "-1.0",
          "MasterVolume default multiplier must be -1.0");
  Require(cfg.values.at("UseSOM") == "-1",
          "UseSOM enabled must be -1 (VARIANT_TRUE)");
  Require(cfg.values.at("SuperSkip") == "-1",
          "SuperSkip enabled must persist as a nonzero Config.DAT value");
  Require(cfg.values.at("AutoDraw") == "0",
          "AutoDraw disabled must persist as zero instead of being forced on");

  // DFLT + zlib round-trip
  std::vector<std::uint8_t> dfltBytes;
  std::string err;
  Require(CrossDaysPersistenceCodec::SerializeConfigDat(cfg, &dfltBytes, &err),
          "SerializeConfigDat failed: " + err);
  Require(dfltBytes.size() >= 8u && dfltBytes[0] == 'D' && dfltBytes[1] == 'F' &&
              dfltBytes[2] == 'L' && dfltBytes[3] == 'T',
          "Config.DAT must begin with DFLT magic");

  CrossDaysConfigData decodedDflt;
  Require(
      CrossDaysPersistenceCodec::ParseConfigDat(dfltBytes, &decodedDflt, &err),
      "ParseConfigDat (DFLT) failed: " + err);
  Require(decodedDflt.values == cfg.values,
          "DFLT Config.DAT round-trip mismatch");

  // Uncompressed plain-text < Config.dat > fallback (FUN_00439540)
  const std::string plainText =
      "< Config.dat >\r\n"
      "[WindowWidth]=\"800\"\r\n"
      "[WindowHeight]=\"600\"\r\n"
      "[FullScreen]=\"-1\"\r\n"
      "[TextView]=\"0\"\r\n"
      "[Skip]=\"-1\"\r\n"
      "[Mute]=\"-1\"\r\n"
      "[MasterVolume]=\"-1.0\"\r\n"
      "[BgmVolume]=\"5\"\r\n"
      "[SeVolume]=\"4\"\r\n"
      "[VoiceVolume]=\"8\"\r\n"
      "[MenVoice]=\"-1\"\r\n"
      "[Wheel]=\"0\"\r\n"
      "[AutoDraw]=\"-1\"\r\n"
      "[SuperSkip]=\"1\"\r\n"
      "[UseAgate]=\"0\"\r\n"
      "[AutoMode]=\"0\"\r\n"
      "[UseSOM]=\"0\"\r\n";
  std::vector<std::uint8_t> plainBytes(plainText.begin(), plainText.end());
  CrossDaysConfigData decodedPlain;
  Require(CrossDaysPersistenceCodec::ParseConfigDat(plainBytes, &decodedPlain,
                                                    &err),
          "ParseConfigDat plain-text fallback failed: " + err);
  Require(decodedPlain.values.size() == 17u,
          "Plain-text Config.DAT must decode all 17 keys");
  const auto rtOpt = CrossDaysUiModels::ConfigDatToOptions(decodedPlain);
  Require(!rtOpt.widescreen16x9 && rtOpt.fullscreen && !rtOpt.textViewEnabled &&
              !rtOpt.skipReadOnly && rtOpt.masterMuted && rtOpt.menVoiceEnabled &&
              !rtOpt.useSom && rtOpt.superSkipEnabled &&
              rtOpt.autoDrawAlwaysVisible,
          "ConfigDatToOptions decoded values mismatch");
  Require(CrossDaysUiModels::OptionsToConfigDat(rtOpt).values.at("SuperSkip") ==
              "-1",
          "A loaded nonzero SuperSkip value must survive Config.DAT re-save");
  auto configWithoutSuperSkip = decodedPlain;
  configWithoutSuperSkip.values.erase("SuperSkip");
  Require(!CrossDaysUiModels::ConfigDatToOptions(configWithoutSuperSkip)
               .superSkipEnabled,
          "Missing SuperSkip key must retain retail default-off behavior");
  auto configWithoutAutoDraw = decodedPlain;
  configWithoutAutoDraw.values.erase("AutoDraw");
  Require(CrossDaysUiModels::ConfigDatToOptions(configWithoutAutoDraw)
              .autoDrawAlwaysVisible,
          "Missing AutoDraw key must retain retail default-on behavior");
  Require(CrossDaysUiModels::OptionsToConfigDat(rtOpt)
                  .values.at("AutoDraw") == "-1",
          "AutoDraw default/enabled state must persist as a nonzero retail value");
  auto configAutoDrawOff = decodedPlain;
  configAutoDrawOff.values["AutoDraw"] = "0";
  const auto autoDrawOff =
      CrossDaysUiModels::ConfigDatToOptions(configAutoDrawOff);
  Require(!autoDrawOff.autoDrawAlwaysVisible &&
              CrossDaysUiModels::OptionsToConfigDat(autoDrawOff)
                      .values.at("AutoDraw") == "0",
          "Explicit AutoDraw=0 must survive Config.DAT load/save round-trip");
  configWithoutSuperSkip.values["SuperSkip"] = "0";
  Require(!CrossDaysUiModels::ConfigDatToOptions(configWithoutSuperSkip)
               .superSkipEnabled,
          "SuperSkip=0 must decode as disabled");

  // Corrupt DFLT rejection
  {
    auto bad = dfltBytes;
    bad[bad.size() - 1u] ^= 0xFFu;
    bad[bad.size() - 2u] ^= 0xFFu;
    CrossDaysConfigData tmp;
    Require(!CrossDaysPersistenceCodec::ParseConfigDat(bad, &tmp, &err),
            "Corrupt DFLT Config.DAT must be rejected");
  }

  // Config.DAT is extensible: a save containing the port's known option keys
  // must merge over the raw existing map instead of deleting unknown retail or
  // future keys. A malformed existing file must fail closed without clobbering
  // its bytes.
  {
    const fs::path tempRoot = MakeTempDir("config-unknown-merge");
    CrossDaysPersistence pers(tempRoot / "docs", tempRoot / "cfg");
    CrossDaysConfigData seed;
    seed.values["WindowWidth"] = "800";
    seed.values["SuperSkip"] = "1";
    seed.values["RetailFutureOption"] = "keep-me";
    Require(pers.SaveConfigDatAtomic(seed, &err),
            "Seed Config.DAT with unknown key failed: " + err);

    CrossDaysConfigData knownUpdates;
    knownUpdates.values["WindowWidth"] = "1280";
    knownUpdates.values["WindowHeight"] = "720";
    knownUpdates.values["TextView"] = "-1";
    Require(pers.SaveConfigDatAtomic(knownUpdates, &err),
            "Merged Config.DAT save failed: " + err);
    CrossDaysConfigData merged;
    Require(pers.LoadConfigDat(&merged, nullptr, &err),
            "Merged Config.DAT reload failed: " + err);
    Require(merged.values.at("WindowWidth") == "1280" &&
                merged.values.at("WindowHeight") == "720" &&
                merged.values.at("TextView") == "-1" &&
                merged.values.at("SuperSkip") == "1" &&
                merged.values.at("RetailFutureOption") == "keep-me",
            "Config.DAT update must override known keys and preserve unknown keys");

    std::vector<std::uint8_t> malformed;
    Require(CrossDaysPersistenceCodec::SerializeConfigDat(seed, &malformed, &err),
            "Could not serialize corrupt-DFLT fixture: " + err);
    malformed[malformed.size() - 1u] ^= 0xFFu;
    malformed[malformed.size() - 2u] ^= 0xFFu;
    {
      std::ofstream out(pers.ConfigDatPath(), std::ios::binary | std::ios::trunc);
      Require(static_cast<bool>(out), "Could not open malformed Config.DAT fixture");
      out.write(reinterpret_cast<const char *>(malformed.data()),
                static_cast<std::streamsize>(malformed.size()));
      Require(static_cast<bool>(out), "Could not write malformed Config.DAT fixture");
    }
    Require(!pers.SaveConfigDatAtomic(knownUpdates, &err),
            "Saving over an unparseable Config.DAT must fail closed");
    std::vector<std::uint8_t> afterFailure;
    Require(CrossDaysPersistence::ReadFileBytes(pers.ConfigDatPath(),
                                                &afterFailure, &err),
            "Could not read malformed Config.DAT after failed save: " + err);
    Require(afterFailure == malformed,
            "Failed merge must not overwrite the original malformed Config.DAT bytes");

    // An inaccessible/non-directory config parent is not equivalent to an
    // absent Config.DAT. Both load and merge-save must fail closed.
    const fs::path blockedConfig = tempRoot / "blocked-config-parent";
    {
      std::ofstream out(blockedConfig, std::ios::binary | std::ios::trunc);
      Require(static_cast<bool>(out), "Could not create blocked config-parent fixture");
      out << "owner-data";
    }
    CrossDaysPersistence blocked(tempRoot / "blocked-docs", blockedConfig);
    CrossDaysConfigData blockedRead;
    Require(!blocked.LoadConfigDat(&blockedRead, nullptr, &err),
            "Config.DAT path inspection errors must not be treated as an absent file");
    Require(!blocked.SaveConfigDatAtomic(knownUpdates, &err),
            "Merge-save must fail closed when Config.DAT path inspection fails");
    std::ifstream blockedIn(blockedConfig, std::ios::binary);
    const std::string blockedContents((std::istreambuf_iterator<char>(blockedIn)),
                                      std::istreambuf_iterator<char>());
    Require(blockedContents == "owner-data",
            "Path inspection failure must leave the existing config-parent file untouched");
    blockedIn.close();
    fs::remove_all(tempRoot);
  }
  std::cout << "[PASS] Test3ConfigDatAndAll15RetailKeys\n";
}

// ---------------------------------------------------------------------------
// Test 4: 100-slot Save/Load, BackSel=-1, version mismatch, unlocks, Dual
// Baselines A & B, atomic write & corruption isolation, zero thumbnails.
// ---------------------------------------------------------------------------
void Test4PersistenceSlotsUnlocksAndBaselines() {
  using namespace CrossDays;
  const fs::path ktrfCandidates[] = {
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "cross-days.ktnroute",
      fs::path(
          R"(D:\Dev\_research\CrossDays-Laboratory-20261123\qa-experimental-a6-r4\assets\cross-days.ktnroute)")};
  fs::path ktrfPath;
  for (const auto &c : ktrfCandidates) {
    if (fs::exists(c)) {
      ktrfPath = c;
      break;
    }
  }
  Require(!ktrfPath.empty(), "Could not locate cross-days.ktnroute for Test 4");

  const fs::path tempRoot = MakeTempDir("slots");
  const fs::path docsDir = tempRoot / "docs";
  const fs::path cfgDir = tempRoot / "cfg";
  CrossDaysPersistence pers(docsDir, cfgDir);

  CrossDaysKtrfSession session;
  CrossDaysKtrfScene startScene{};
  Kotonoha_KtrfError kerr{};
  Require(session.OpenFile(ktrfPath.string().c_str(), true, &kerr),
          std::string("Failed to open cross-days.ktnroute: ") + kerr.message);
  Require(session.ResetNewGame(&startScene, &kerr),
          "Failed to reset KTRF session");

  // Baseline A (fresh 0%)
  {
    const auto auditA = pers.ComputeAudit(&session);
    Require(auditA.countedScriptsRead == 0u && auditA.countedScriptsMax == 1679u,
            "Baseline A counted scripts must be 0/1679");
    Require(auditA.spCheckpointsUnlocked == 0u &&
                auditA.replayFlagsUnlocked == 0u &&
                auditA.endingsUnlockedCount == 0u && !auditA.allClear,
            "Baseline A unlocks must all be 0 / false");
    const auto spModel = CrossDaysUiModels::BuildRouteMapModel(pers);
    const auto repModel = CrossDaysUiModels::BuildReplayModel(pers);
    const auto endModel = CrossDaysUiModels::BuildEndingsModel(pers);
    Require(spModel.size() == 77u, "Canonical RouteMap must have 77 SP nodes");
    Require(repModel.size() == 30u, "Canonical Replay must have 30 REP items");
    std::size_t totalReplayEntries = 0u;
    std::set<std::string> uniqueReplayScripts;
    for (const auto &r : repModel) {
      totalReplayEntries += r.playlist.size();
      for (const auto &s : r.playlist)
        uniqueReplayScripts.insert(s);
    }
    Require(totalReplayEntries == 58u && uniqueReplayScripts.size() == 54u,
            "Canonical Replay 30 items must have 58 entries / 54 unique scripts");
    Require(endModel.size() == 23u, "Canonical Endings must have 23 entries");
  }

  // Advance session a step, set BackSel != -1, save to slots 0 & 99
  CrossDaysKtrfSession::StepResult adv{};
  Require(session.Advance("ktrf:next", &adv, &kerr) &&
              adv.kind == CrossDaysKtrfSession::StepKind::Scene &&
              adv.scene.sceneKey == "01/01-00-A01",
          "KTRF advance must prepare actual A01 save fixture");
  Require(session.State().WriteSessionInt("BackSel", 7, &kerr),
          "WriteSessionInt BackSel failed");

  std::vector<CrossDaysSLogRecord> history;
  {
    CrossDaysSLogRecord h;
    h.tag = 3;
    h.name = u"01/01-00-A00";
    h.secondary = u"SP100";
    h.integer = 0x1234; // Opaque tag-3 parameter; retail dataflow unresolved.
    CrossDaysFlgHEntry root;
    root.key = u"ROOT";
    root.identifier = -1;
    root.type = 3;
    root.integer = 0;
    h.flags.entries.push_back(root);
    CrossDaysFlgHEntry scene;
    scene.key = u"SCENE";
    scene.identifier = -1;
    scene.type = 3;
    scene.integer = 0;
    h.flags.entries.push_back(scene);
    CrossDaysFlgHEntry he;
    he.key = u"C_ROKA";
    he.identifier = -1;
    he.type = 3;
    he.integer = 1;
    h.flags.entries.push_back(he);
    history.push_back(std::move(h));

    // Tag 4 remains codec-readable for forensic tooling, but is not accepted
    // by the observed CrossDays.exe 1.00a SLog loader and must not be emitted.
    CrossDaysSLogRecord unsupportedExtension;
    unsupportedExtension.tag = 4;
    unsupportedExtension.name = u"01/01-00-A00";
    unsupportedExtension.integer = 7;
    history.push_back(std::move(unsupportedExtension));
  }

  std::string err;
  Require(pers.SaveSlotAtomic(0, session, "2026/11/26 20:00:00\xe7\xac\xac""1\xe8\xa9\xb1",
                              &err, history),
          "SaveSlotAtomic(0) failed: " + err);
  Require(pers.SaveSlotAtomic(99, session, "2026/11/26 20:01:00\xe7\xac\xac""1\xe8\xa9\xb1",
                              &err),
          "SaveSlotAtomic(99) failed: " + err);
  {
    std::vector<std::uint8_t> savedBytes;
    CrossDaysSLog savedSlog;
    Require(CrossDaysPersistence::ReadFileBytes(pers.SaveSlotPath(0),
                                                  &savedBytes, &err) &&
                CrossDaysPersistenceCodec::ParseSLog(savedBytes, &savedSlog,
                                                     &err),
            "Read back retail-compatible SLog: " + err);
    Require(savedSlog.records.size() == 2u && savedSlog.records[0].tag == 1 &&
                savedSlog.records[1].tag == 3,
            "SaveSlotAtomic must emit tag 1 + tag 3 only, never tag 4");
  }

  // Verify zero thumbnail files created in Save/
  {
    const fs::path saveDir = docsDir / "Save";
    int fileCount = 0;
    for (const auto &entry : fs::directory_iterator(saveDir)) {
      const std::string ext = entry.path().extension().string();
      Require(ext == ".DAT", "Unexpected non-DAT file in Save/: " + ext);
      ++fileCount;
    }
    Require(fileCount == 2, "Expected exactly 2 .DAT files (zero thumbnails)");
  }

  // Verify ListSaveSlots(100) + LoadSlot resets BackSel=-1 & preserves history
  {
    const auto slots = pers.ListSaveSlots(CrossDaysPersistence::kRetailMaxSaveSlots);
    Require(slots.size() == 100u && slots[0].occupied && !slots[1].occupied &&
                slots[99].occupied,
            "ListSaveSlots(100) occupancy mismatch");
    Require(slots[0].routeVersionBits == 0x3f800000u &&
                slots[0].historyRecordCount == 1u,
            "Slot 0 summary missing routeVersionBits=1.0f or historyRecordCount=1");

    CrossDaysKtrfSession loaded;
    CrossDaysKtrfScene tmpScene{};
    Require(loaded.OpenFile(ktrfPath.string().c_str(), true, &kerr) &&
                loaded.ResetNewGame(&tmpScene, &kerr),
            "Failed to init fresh session for LoadSlot");
    CrossDaysSaveSlotSummary sum{};
    Require(pers.LoadSlot(0, &loaded, &sum, &err), "LoadSlot(0) failed: " + err);
    Require(sum.routeVersionBits == 0x3f800000u && sum.historyRecordCount == 1u,
            "LoadSlot(0) summary mismatch");
    Require(loaded.BackRules().Depth() == 0u &&
                loaded.PersistedSpCheckpointCount() == 1u &&
                loaded.HasPersistedSpCheckpoint("SP100"),
            "LoadSlot must keep SP100 in the RouteMap bank, not BackRules");
    std::int64_t backSelVal = 999;
    Require(loaded.State().ReadSessionInt("BackSel", &backSelVal, &kerr) &&
                backSelVal == -1,
            "LoadSlot MUST reset session BackSel to -1 (FUN_004145b0)");
    Require(pers.SaveSlotAtomic(1, loaded, "round-trip-before-SP-jump", &err),
            "Save loaded SP bank before jump: " + err);
    {
      std::vector<std::uint8_t> bytes;
      CrossDaysSLog roundTrip;
      Require(CrossDaysPersistence::ReadFileBytes(pers.SaveSlotPath(1), &bytes,
                                                   &err) &&
                  CrossDaysPersistenceCodec::ParseSLog(bytes, &roundTrip, &err) &&
                  roundTrip.records.size() == 2u &&
                  roundTrip.records[1].tag == 3 &&
                  roundTrip.records[1].secondary == u"SP100",
              "SaveSlotAtomic must round-trip the session's persisted SP bank");
    }
    CrossDaysKtrfScene restoredCheckpoint{};
    Require(loaded.JumpToCheckpoint("SP100", &restoredCheckpoint, &kerr) &&
                restoredCheckpoint.sceneKey == "01/01-00-A00" &&
                restoredCheckpoint.route == 0 && restoredCheckpoint.scene == 0 &&
                loaded.PersistedSpCheckpointCount() == 0u,
            "RouteMap SP100 must apply its FlgH, load its script, and erase selected+successors");
    std::int64_t restoredFeeling = 0;
    Require(loaded.State().ReadSessionInt("C_ROKA", &restoredFeeling, &kerr) &&
                restoredFeeling == 1,
            "SP100 RouteMap jump must restore the checkpoint's FlgH feeling value");
    Require(pers.SaveSlotAtomic(2, loaded, "round-trip-after-SP-jump", &err),
            "Save after SP jump: " + err);
    {
      std::vector<std::uint8_t> bytes;
      CrossDaysSLog roundTrip;
      Require(CrossDaysPersistence::ReadFileBytes(pers.SaveSlotPath(2), &bytes,
                                                   &err) &&
                  CrossDaysPersistenceCodec::ParseSLog(bytes, &roundTrip, &err) &&
                  roundTrip.records.size() == 1u && roundTrip.records[0].tag == 1,
              "Saving after SP100 jump must omit selected+successor checkpoint records");
    }
  }

  // Original RouteProc 385K oracle (route18 scene85): both branches return
  // 03/03-Y0-F08, but choice 0 writes SCENE=87, otherwise SCENE=88.
  // Subsequent original route transitions differ (not a KTRF self-oracle).
  // Saved tag1 restores flags and script name independently (0x41bfd0).
  for (const int savedScene : {87, 88}) {
    CrossDaysKtrfSession probe;
    CrossDaysKtrfScene current{};
    Require(probe.OpenFile(ktrfPath.string().c_str(), true, &kerr) &&
                probe.ResetNewGame(&current, &kerr),
            "Initialize variant save probe");
    CrossDaysSLog wire;
    CrossDaysSLogRecord rec;
    rec.tag = 1;
    rec.name = u"03/03-Y0-F08";
    rec.floatBits = 0x3f800000u;
    const auto flag = [&](const char16_t *key, int value) {
      CrossDaysFlgHEntry f;
      f.key = key;
      f.identifier = -1;
      f.type = 3;
      f.integer = value;
      rec.flags.entries.push_back(f);
    };
    flag(u"ROOT", 18);
    flag(u"SCENE", savedScene);
    flag(u"BackSel", 7);
    wire.records.push_back(rec);
    const auto slot = savedScene == 87 ? 7 : 8;
    Require(CrossDaysPersistence::WriteFileBytesAtomic(pers.SaveSlotPath(slot),
                RefEncodeSLog(wire), &err), "Write independent variant save");
    CrossDaysSaveSlotSummary summary{};
    Require(pers.LoadSlot(slot, &probe, &summary, &err), err);
    Require(probe.CurrentScene(&current, &kerr) &&
                current.nodeIndex == (savedScene == 87 ? 1247u : 1248u) &&
                current.route == 18 && current.scene == savedScene &&
                current.sceneKey == "03/03-Y0-F08",
            "Restore physical variant from both saved coordinate and name");
    // Round-trip through the actual writer, not merely the independent
    // wire fixture, and prove the outgoing transition preserves the branch.
    Require(pers.SaveSlotAtomic(slot, probe, "variant roundtrip", &err), err);
    Require(pers.LoadSlot(slot, &probe, &summary, &err), err);
    Require(probe.CurrentScene(&current, &kerr) &&
                current.nodeIndex == (savedScene == 87 ? 1247u : 1248u) &&
                current.route == 18 && current.scene == savedScene &&
                current.sceneKey == "03/03-Y0-F08",
            "Roundtrip must retain exact physical F08 variant");
    int restoredRoot = -1, restoredScene = -1;
    Require(probe.State().ReadCoordinate(&restoredRoot, &restoredScene, &kerr) &&
                restoredRoot == 18 && restoredScene == savedScene,
            "Roundtrip must restore exact ROOT/SCENE flags");
    CrossDaysKtrfSession::StepResult next{};
    // Same trigger as CrossDaysGameplayBridge::AdvanceAfterSceneFinished.
    // Bare "next" does not match the authored ktrf:next transition.
    const bool advanced = probe.Advance("ktrf:next", &next, &kerr);
    std::cout << "[F08 diagnostic] node=" << current.nodeIndex
              << " ROOT=" << restoredRoot << " SCENE=" << restoredScene
              << " advanced=" << advanced << " kind=" << static_cast<int>(next.kind)
              << " next=" << next.scene.sceneKey << " error=" << kerr.message
              << std::endl;
    Require(advanced &&
                next.kind == CrossDaysKtrfSession::StepKind::Scene &&
                next.scene.route == 18 &&
                next.scene.scene == (savedScene == 87 ? 51 : 95) &&
                next.scene.sceneKey == (savedScene == 87 ?
                    "03/03-Y0-B99" : "03/03-Y0-G02"),
            "Loaded F08 variant must follow original RouteProc branch");
    std::int64_t breadcrumb = 0;
    Require(probe.State().ReadSessionInt(savedScene == 87 ?
                "BS03Y0B99" : "BS03Y0G02", &breadcrumb, &kerr) &&
                breadcrumb == savedScene,
            "Loaded F08 variant must preserve original backward breadcrumb");
  }

  // SLog tag-3 SP checkpoints must restore the exact physical F08 variant,
  // not the canonical F08 node selected by scene-key-only lookup.
  for (const int savedScene : {87, 88}) {
    CrossDaysKtrfSession probe;
    CrossDaysKtrfScene current{};
    Require(probe.OpenFile(ktrfPath.string().c_str(), true, &kerr) &&
                probe.ResetNewGame(&current, &kerr),
            "Initialize persisted SP/F08 variant probe");
    CrossDaysSLog wire;
    CrossDaysSLogRecord mainRec;
    mainRec.tag = 1;
    mainRec.name = savedScene == 87 ? u"03/03-Y0-B99" : u"03/03-Y0-G02";
    mainRec.floatBits = 0x3f800000u;
    auto addFlag = [](CrossDaysFlgH *flags, const char16_t *key, int value) {
      CrossDaysFlgHEntry f;
      f.key = key;
      f.identifier = -1;
      f.type = 3;
      f.integer = value;
      flags->entries.push_back(std::move(f));
    };
    addFlag(&mainRec.flags, u"ROOT", 18);
    addFlag(&mainRec.flags, u"SCENE", savedScene == 87 ? 51 : 95);
    wire.records.push_back(std::move(mainRec));

    CrossDaysSLogRecord checkpoint;
    checkpoint.tag = 3;
    checkpoint.name = u"03/03-Y0-F08";
    checkpoint.secondary = u"SP107";
    checkpoint.integer = 0x1234;
    addFlag(&checkpoint.flags, u"ROOT", 18);
    addFlag(&checkpoint.flags, u"SCENE", savedScene);
    addFlag(&checkpoint.flags, u"C_ROKA", savedScene);
    wire.records.push_back(std::move(checkpoint));

    const int slot = savedScene == 87 ? 20 : 21;
    Require(CrossDaysPersistence::WriteFileBytesAtomic(
                pers.SaveSlotPath(slot), RefEncodeSLog(wire), &err),
            "Write independent SP/F08 variant save");
    CrossDaysSaveSlotSummary summary{};
    Require(pers.LoadSlot(slot, &probe, &summary, &err),
            "Load SP/F08 variant save: " + err);
    Require(probe.CurrentScene(&current, &kerr) &&
                current.sceneKey ==
                    (savedScene == 87 ? "03/03-Y0-B99" : "03/03-Y0-G02") &&
                current.scene == (savedScene == 87 ? 51 : 95) &&
                probe.BackRules().Depth() == 0u &&
                probe.HasPersistedSpCheckpoint("SP107"),
            "SP checkpoint must remain separate from the current F08 branch state");
    CrossDaysKtrfScene checkpointScene{};
    Require(probe.JumpToCheckpoint("SP107", &checkpointScene, &kerr) &&
                checkpointScene.nodeIndex == (savedScene == 87 ? 1247u : 1248u) &&
                checkpointScene.route == 18 && checkpointScene.scene == savedScene &&
                checkpointScene.sceneKey == "03/03-Y0-F08" &&
                probe.PersistedSpCheckpointCount() == 0u,
            "SLog SP RouteMap jump must restore the exact physical F08 variant");
    std::int64_t feeling = 0;
    Require(probe.State().ReadSessionInt("C_ROKA", &feeling, &kerr) &&
                feeling == savedScene,
            "SLog SP RouteMap jump must restore the checkpoint FlgH value");
  }

  // SLog tag-3 RouteMap checkpoints remain separate from CDBK/BackRules. The
  // original restore applies the selected FlgH overlay, loads its script, and
  // erases the selected SP key plus lexical successors.
  {
    CrossDaysKtrfSession probe;
    CrossDaysKtrfScene current{};
    Require(probe.OpenFile(ktrfPath.string().c_str(), true, &kerr) &&
                probe.ResetNewGame(&current, &kerr),
            "Initialize ordered SP checkpoint probe");
    CrossDaysSLog wire;
    auto addFlag = [](CrossDaysFlgH *flags, const char16_t *key, int value) {
      CrossDaysFlgHEntry f;
      f.key = key;
      f.identifier = -1;
      f.type = 3;
      f.integer = value;
      flags->entries.push_back(std::move(f));
    };
    CrossDaysSLogRecord mainRec;
    mainRec.tag = 1;
    mainRec.name = u"01/01-00-A02";
    mainRec.floatBits = 0x3f800000u;
    addFlag(&mainRec.flags, u"ROOT", 0);
    addFlag(&mainRec.flags, u"SCENE", 2);
    addFlag(&mainRec.flags, u"C_ROKA", 3);
    wire.records.push_back(std::move(mainRec));
    CrossDaysSLogRecord sp009;
    sp009.tag = 3;
    sp009.name = u"01/01-00-A00";
    sp009.secondary = u"SP109";
    addFlag(&sp009.flags, u"ROOT", 0);
    addFlag(&sp009.flags, u"SCENE", 0);
    wire.records.push_back(std::move(sp009));
    CrossDaysSLogRecord sp010;
    sp010.tag = 3;
    sp010.name = u"01/01-00-A01";
    sp010.secondary = u"SP110";
    addFlag(&sp010.flags, u"ROOT", 0);
    addFlag(&sp010.flags, u"SCENE", 1);
    addFlag(&sp010.flags, u"C_ROKA", 2);
    wire.records.push_back(std::move(sp010));
    Require(CrossDaysPersistence::WriteFileBytesAtomic(
                pers.SaveSlotPath(22), RefEncodeSLog(wire), &err),
            "Write ordered SP checkpoint fixture");
    CrossDaysSaveSlotSummary summary{};
    Require(pers.LoadSlot(22, &probe, &summary, &err),
            "Load ordered SP checkpoint fixture: " + err);
    Require(probe.BackRules().Depth() == 0u &&
                probe.PersistedSpCheckpointCount() == 2u &&
                probe.HasPersistedSpCheckpoint("SP109") &&
                probe.HasPersistedSpCheckpoint("SP110"),
            "SP109/SP110 must populate the separate persisted RouteMap bank");
    CrossDaysKtrfScene jumped{};
    Require(probe.JumpToCheckpoint("SP110", &jumped, &kerr) &&
                jumped.sceneKey == "01/01-00-A01" &&
                probe.PersistedSpCheckpointCount() == 1u &&
                probe.HasPersistedSpCheckpoint("SP109"),
            "SP110 jump must remove only itself and later lexical keys");
    std::int64_t feeling = 0;
    Require(probe.State().ReadSessionInt("C_ROKA", &feeling, &kerr) &&
                feeling == 2,
            "SP110 must apply its FlgH value");
    Require(probe.JumpToCheckpoint("SP109", &jumped, &kerr) &&
                jumped.sceneKey == "01/01-00-A00" &&
                probe.PersistedSpCheckpointCount() == 0u,
            "SP109 jump must restore the earlier checkpoint and exhaust the bank");
    Require(probe.State().ReadSessionInt("C_ROKA", &feeling, &kerr) &&
                feeling == 2,
            "SP109 FlgH must retain the flag not overwritten by its own entries");
  }

  // Verify the retail save-slot/SP boundary and zero-padded lexical ordering.
  // The dispatcher routes indices below 100 to ordinary slots; 100+ enters
  // SP restore. `%03d` is minimum width, and the RB tree compares strings.
  {
    CrossDaysKtrfSession probe;
    CrossDaysKtrfScene current{};
    Require(probe.OpenFile(ktrfPath.string().c_str(), true, &kerr) &&
                probe.ResetNewGame(&current, &kerr),
            "Initialize SP boundary probe");
    CrossDaysSLog wire;
    auto addFlag = [](CrossDaysFlgH *flags, const char16_t *key, int value) {
      CrossDaysFlgHEntry f;
      f.key = key;
      f.identifier = -1;
      f.type = 3;
      f.integer = value;
      flags->entries.push_back(std::move(f));
    };
    CrossDaysSLogRecord mainRec;
    mainRec.tag = 1;
    mainRec.name = u"01/01-00-A02";
    mainRec.floatBits = 0x3f800000u;
    addFlag(&mainRec.flags, u"ROOT", 0);
    addFlag(&mainRec.flags, u"SCENE", 2);
    addFlag(&mainRec.flags, u"SP_TEST_FLAG", 1000);
    CrossDaysSLogRecord priorMainRec = mainRec;
    priorMainRec.name = u"01/01-00-A00";
    priorMainRec.flags.entries[1].integer = 0;
    priorMainRec.flags.entries[2].integer = 500;
    wire.records.push_back(std::move(priorMainRec));
    wire.records.push_back(std::move(mainRec));
    const int allSpValues[] = {0, 1, 9, 10, 99, 100, 101, 109, 110, 199, 200, 999, 1000};
    // Restore in descending std::basic_string lexical order, matching the
    // retail RB-tree comparator. SP1000 sorts between SP100 and SP101 because
    // `%03d` is minimum width, not fixed width.
    const int restoreOrder[] = {999, 200, 199, 110, 109, 101, 1000, 100};
    for (const int value : allSpValues) {
      CrossDaysSLogRecord checkpoint;
      checkpoint.tag = 3;
      checkpoint.name = u"01/01-00-A01";
      char spKey[24]{};
      std::snprintf(spKey, sizeof(spKey), "SP%03d", value);
      checkpoint.secondary = CrossDaysPersistenceCodec::Utf8ToU16(spKey);
      checkpoint.integer = value;
      addFlag(&checkpoint.flags, u"ROOT", 0);
      addFlag(&checkpoint.flags, u"SCENE", 1);
      addFlag(&checkpoint.flags, u"SP_TEST_FLAG", value);
      wire.records.push_back(std::move(checkpoint));
    }
    Require(CrossDaysPersistence::WriteFileBytesAtomic(
                pers.SaveSlotPath(23), RefEncodeSLog(wire), &err),
            "Write SP boundary fixture");
    CrossDaysSaveSlotSummary summary{};
    Require(pers.LoadSlot(23, &probe, &summary, &err),
            "Load SP boundary fixture: " + err);
    std::int64_t finalTag1Value = -1;
    Require(probe.State().ReadSessionInt("SP_TEST_FLAG", &finalTag1Value, &kerr) &&
                finalTag1Value == 1000,
            "Sequential tag-1 processing must leave the final full FlgH snapshot active");
    Require(probe.BackRules().Depth() == 0u &&
                probe.PersistedSpCheckpointCount() == 8u &&
                probe.PersistedSpRecords().size() == 13u &&
                !probe.HasPersistedSpCheckpoint("SP000") &&
                !probe.HasPersistedSpCheckpoint("SP001") &&
                !probe.HasPersistedSpCheckpoint("SP009") &&
                !probe.HasPersistedSpCheckpoint("SP010") &&
                !probe.HasPersistedSpCheckpoint("SP099") &&
                probe.HasPersistedSpCheckpoint("SP100") &&
                probe.HasPersistedSpCheckpoint("SP999") &&
                probe.HasPersistedSpCheckpoint("SP1000"),
            "Only SP100+ keys are interactive; all tag-3 records remain preserved");
    CrossDaysBackHistoryEntry retainedBack{};
    retainedBack.route = 0;
    retainedBack.scene = 2;
    retainedBack.sceneKey = "01/01-00-A02";
    Require(probe.CurrentScene(&current, &kerr),
            "Read current scene before preserving CDBK history");
    retainedBack.nodeIndex = current.nodeIndex;
    Require(probe.State().Capture(&retainedBack.sessionSnapshot, &kerr),
            "Prepare independent CDBK history before RouteMap jump");
    probe.BackRules().Push(std::move(retainedBack));
    for (std::size_t orderIndex = 0; orderIndex < std::size(restoreOrder); ++orderIndex) {
      const int value = restoreOrder[orderIndex];
      char keyBuf[8]{};
      std::snprintf(keyBuf, sizeof(keyBuf), "SP%03d", value);
      CrossDaysKtrfScene jumped{};
      Require(probe.HasPersistedSpCheckpoint(keyBuf) &&
                  probe.JumpToCheckpoint(keyBuf, &jumped, &kerr) &&
                  jumped.sceneKey == "01/01-00-A01" &&
                  probe.BackRules().Depth() == 1u &&
                  probe.PersistedSpCheckpointCount() ==
                      8u - orderIndex - 1u,
              "SP boundary lookup/restore/selected+successor erase mismatch");
      std::int64_t feeling = -1;
      const bool readFeeling =
          probe.State().ReadSessionInt("SP_TEST_FLAG", &feeling, &kerr);
      Require(readFeeling && feeling == value,
              "SP boundary FlgH value mismatch");
    }
    Require(probe.PersistedSpCheckpointCount() == 0u,
            "All interactive SP checkpoints must be erased after selected+successors");
    Require(probe.BackRules().Depth() == 1u,
            "RouteMap SP jumps must not erase the independent CDBK/BackRules history");
  }

  // Successful load replaces old live history (original 0x41bfd0 calls
  // 0x41bce0 before restoring SLog history). Prior live stack from A02
  // would incorrectly return A01 again after loading the A01 save.
  {
    CrossDaysKtrfSession probe;
    CrossDaysKtrfScene current{};
    Require(probe.OpenFile(ktrfPath.string().c_str(), true, &kerr) &&
                probe.ResetNewGame(&current, &kerr),
            "Initialize stale-history probe");
    CrossDaysKtrfSession::StepResult step{};
    Require(probe.Advance("ktrf:next", &step, &kerr) &&
                probe.Advance("ktrf:next", &step, &kerr) &&
                probe.BackRules().Depth() == 2 &&
                step.scene.sceneKey == "01/01-00-A02",
            "Prepare unrelated live A02 history");
    Require(probe.State().WriteGlobalInt("A6R23_TEST_GLOBAL", 42, &kerr),
            "Seed independent global flag");
    const auto before = probe.State().ExportSessionIntegers();
    CrossDaysSaveSlotSummary summary{};
    Require(!pers.LoadSlot(98, &probe, &summary, &err) &&
                probe.BackRules().Depth() == 2 &&
                probe.State().ExportSessionIntegers() == before,
            "Failed load must not discard live history");
    Require(pers.LoadSlot(99, &probe, &summary, &err) &&
                probe.BackRules().Depth() == 0 &&
                probe.CurrentScene(&current, &kerr) &&
                current.sceneKey == "01/01-00-A01",
            "Successful load must discard unrelated live history");
    CrossDaysKtrfSession::BackResult back{};
    Require(probe.StepBack(&back, &kerr) &&
                back.status == CrossDaysBackStatus::SteppedBack &&
                back.scene.sceneKey == "01/01-00-A00",
            "Back after Load must use loaded coordinate's original predecessor");
    std::int64_t global = 0;
    Require(probe.State().ReadGlobalInt("A6R23_TEST_GLOBAL", &global, &kerr) &&
                global == 42,
            "Load and Back must preserve global flags");
  }

  // Route version mismatch (2.0f = 0x40000000) MUST be rejected by LoadSlot!
  {
    CrossDaysSLog badVer;
    CrossDaysSLogRecord r;
    r.tag = 1;
    r.name = u"01/01-00-A00";
    r.floatBits = 0x40000000u; // 2.0f != 1.0f
    badVer.records.push_back(r);
    const auto bytes = RefEncodeSLog(badVer);
    Require(CrossDaysPersistence::WriteFileBytesAtomic(pers.SaveSlotPath(5),
                                                       bytes, &err),
            "Failed writing bad-version slot 5");
    CrossDaysKtrfSession probe;
    CrossDaysKtrfScene tmpScene{};
    Require(probe.OpenFile(ktrfPath.string().c_str(), true, &kerr) &&
                probe.ResetNewGame(&tmpScene, &kerr),
            "Failed to init probe session");
    CrossDaysSaveSlotSummary sum{};
    Require(!pers.LoadSlot(5, &probe, &sum, &err),
            "LoadSlot MUST reject mismatched routeVersionBits (2.0f)");
  }

  // The generic codec can inspect tag 4, but CrossDays.exe 1.00a's observed
  // loader rejects every nonzero tag other than 1 and 3.
  {
    CrossDaysSLog unsupportedTag;
    CrossDaysSLogRecord main;
    main.tag = 1;
    main.name = u"01/01-00-A00";
    main.floatBits = 0x3f800000u;
    unsupportedTag.records.push_back(main);
    CrossDaysSLogRecord extension;
    extension.tag = 4;
    extension.name = u"01/01-00-A00";
    extension.integer = 1;
    unsupportedTag.records.push_back(extension);
    Require(CrossDaysPersistence::WriteFileBytesAtomic(
                pers.SaveSlotPath(7), RefEncodeSLog(unsupportedTag), &err),
            "Failed writing unsupported-tag slot 7");
    CrossDaysKtrfSession probe;
    CrossDaysKtrfScene tmpScene{};
    Require(probe.OpenFile(ktrfPath.string().c_str(), true, &kerr) &&
                probe.ResetNewGame(&tmpScene, &kerr),
            "Failed to init tag-4 rejection probe");
    CrossDaysSaveSlotSummary sum{};
    Require(!pers.LoadSlot(7, &probe, &sum, &err) &&
                err.find("tag 4 is unsupported") != std::string::npos,
            "LoadSlot MUST reject tag 4 even when tag-1 route version is valid");
  }

  // Corrupt slot file isolation: returns false without mutating session
  {
    const std::vector<std::uint8_t> junk = {0xDEu, 0xADu, 0xBEu, 0xEFu, 0x00u};
    Require(CrossDaysPersistence::WriteFileBytesAtomic(pers.SaveSlotPath(6),
                                                       junk, &err),
            "Failed writing corrupt slot 6");
    CrossDaysKtrfSession probe;
    CrossDaysKtrfScene tmpScene{};
    Require(probe.OpenFile(ktrfPath.string().c_str(), true, &kerr) &&
                probe.ResetNewGame(&tmpScene, &kerr),
            "Failed to init probe session");
    CrossDaysKtrfScene before{};
    Require(probe.CurrentScene(&before, &kerr), "CurrentScene before failed");
    CrossDaysSaveSlotSummary sum{};
    Require(!pers.LoadSlot(6, &probe, &sum, &err),
            "Corrupt slot 6 must fail LoadSlot");
    CrossDaysKtrfScene after{};
    Require(probe.CurrentScene(&after, &kerr) &&
                after.sceneKey == before.sceneKey,
            "Failed LoadSlot must not mutate session");
  }

  // Slot preview must expose the final tag-1 record, matching LoadSlot's
  // sequential tag-1 processing when inspecting legacy multi-record fixtures.
  {
    CrossDaysSLog multiTag1;
    auto makeTag1 = [](const std::u16string &sceneKey, std::int32_t scene) {
      CrossDaysSLogRecord rec;
      rec.tag = 1;
      rec.name = sceneKey;
      rec.floatBits = 0x3f800000u;
      CrossDaysFlgHEntry root;
      root.key = u"ROOT";
      root.identifier = -1;
      root.type = 3;
      root.integer = 0;
      rec.flags.entries.push_back(root);
      CrossDaysFlgHEntry sceneFlag;
      sceneFlag.key = u"SCENE";
      sceneFlag.identifier = -1;
      sceneFlag.type = 3;
      sceneFlag.integer = scene;
      rec.flags.entries.push_back(sceneFlag);
      return rec;
    };
    multiTag1.records.push_back(makeTag1(u"01/01-00-A00", 0));
    multiTag1.records.push_back(makeTag1(u"01/01-00-A01", 1));
    Require(CrossDaysPersistence::WriteFileBytesAtomic(
                pers.SaveSlotPath(5), RefEncodeSLog(multiTag1), &err),
            "Failed writing multi-tag1 preview fixture");

    const auto previews = pers.ListSaveSlots(6);
    const auto preview = std::find_if(
        previews.begin(), previews.end(),
        [](const CrossDaysSaveSlotSummary &slot) { return slot.slotIndex == 5; });
    Require(preview != previews.end() && preview->occupied &&
                preview->sceneKey == "01/01-00-A01" && preview->scene == 1,
            "ListSaveSlots must expose the final tag-1 scene/coordinate");

    CrossDaysKtrfSession probe;
    CrossDaysKtrfScene tmpScene{};
    Require(probe.OpenFile(ktrfPath.string().c_str(), true, &kerr) &&
                probe.ResetNewGame(&tmpScene, &kerr),
            "Failed to init multi-tag1 load probe");
    CrossDaysSaveSlotSummary loaded{};
    Require(pers.LoadSlot(5, &probe, &loaded, &err),
            "LoadSlot multi-tag1 fixture failed: " + err);
    CrossDaysKtrfScene active{};
    Require(probe.CurrentScene(&active, &kerr) &&
                active.sceneKey == "01/01-00-A01" &&
                loaded.sceneKey == "01/01-00-A01",
            "LoadSlot must activate the same final tag-1 scene as preview");
  }

  // [End%02d]=" + EndClear + EndNo + AllClear unlock rules + atomic round-trip
  {
    pers.RegisterEndingUnlocked(0);  // [End01]="
    pers.RegisterEndingUnlocked(22); // [End23]="
    pers.SetAllClear(true);
    Require(pers.IsEndingUnlocked(0) && pers.IsEndingUnlocked(22) &&
                !pers.IsEndingUnlocked(1),
            "Ending unlock state mismatch");
    Require(pers.SaveGlobalFlagAtomic(&err),
            "SaveGlobalFlagAtomic failed: " + err);

    CrossDaysPersistence reloaded(docsDir, cfgDir);
    bool existed = false;
    Require(reloaded.LoadGlobalFlagFromDisk(&existed, &err) && existed,
            "Reload GlobalFlag.DAT failed: " + err);
    const auto audit = reloaded.ComputeAudit(&session);
    Require(audit.endingsUnlockedCount == 2u && audit.endClear &&
                audit.allClear && audit.lastEndNo == 22,
            "Reloaded GlobalFlag ending/AllClear state mismatch");
  }

  // Baseline B read-only audit against forensic GlobalFlag.DAT when present
  const fs::path forensicGlobalFlag =
      R"(D:\Dev\_research\CrossDays-Laboratory-20261123\forensic-refs\globalflag-owner-apparent-100pct\GlobalFlag.DAT)";
  bool verifiedBaselineB = false;
  if (fs::exists(forensicGlobalFlag)) {
    const fs::path roDir = tempRoot / "baseline-b-copy";
    fs::create_directories(roDir);
    std::vector<std::uint8_t> raw;
    Require(CrossDaysPersistence::ReadFileBytes(forensicGlobalFlag, &raw, &err),
            "ReadFileBytes forensic GlobalFlag.DAT failed: " + err);
    Require(raw.size() == 50560u, "Forensic GlobalFlag.DAT size != 50560");
    CrossDaysPersistence persB(roDir, cfgDir);
    Require(CrossDaysPersistence::WriteFileBytesAtomic(
                persB.GlobalFlagPath(), raw, &err),
            "Copy forensic GlobalFlag.DAT to temp failed");
    bool existed = false;
    Require(persB.LoadGlobalFlagFromDisk(&existed, &err) && existed,
            "Load forensic GlobalFlag.DAT failed: " + err);
    const auto auditB = persB.ComputeAudit(&session);
    Require(auditB.countedScriptsRead == 1679u &&
                auditB.extraOpScriptsRead == 2u &&
                auditB.spCheckpointsUnlocked == 77u &&
                auditB.replayFlagsUnlocked == 30u && auditB.allClear &&
                auditB.endingsUnlockedCount == 0u,
            "Baseline B forensic audit mismatch (expected 1679+2, 77 SP, 30 "
            "REP, AllClear=true, 0 [End%02d])");
    verifiedBaselineB = true;
  }

  fs::remove_all(tempRoot);
  std::cout << "[PASS] Test4PersistenceSlotsUnlocksAndBaselines (baseline_b="
            << (verifiedBaselineB ? "verified" : "skipped_no_local_file")
            << ")\n";
}

// ---------------------------------------------------------------------------
// Test 5: Exact retail Read-Scene timing (FUN_00417510) + Enable Skip gate
// ---------------------------------------------------------------------------
void Test5ExactReadSceneTimingAndSkipGate() {
  using namespace CrossDays;
  const fs::path tempRoot = MakeTempDir("readtiming");
  CrossDaysPersistence pers(tempRoot / "docs", tempRoot / "cfg");

  // 1. Entering a scene MUST NOT mark it as read (CrossDays.exe FUN_00417510).
  pers.OnSceneStarted("Script/01/01-00-A00.ORS");
  Require(!pers.IsScriptRead("01/01-00-A00"),
          "OnSceneStarted MUST NOT mark scene read (FUN_00417510)");
  Require(!pers.IsGlobalFlagDirty(),
          "OnSceneStarted MUST NOT dirty GlobalFlag");

  // 2. Completing with None transition MUST NOT mark read.
  CrossDaysSceneTransition noneTr{};
  noneTr.kind = SceneTransitionKind::None;
  pers.OnSceneCompleted("Script/01/01-00-A00.ORS", noneTr);
  Require(!pers.IsScriptRead("01/01-00-A00"),
          "SceneTransitionKind::None MUST NOT mark scene read");

  // 3. Completing in Replay mode MUST NOT mark read!
  pers.SetReplayReadSuppression(true);
  CrossDaysSceneTransition normalTr{};
  normalTr.kind = SceneTransitionKind::NextScene;
  pers.OnSceneCompleted("Script/01/01-00-A00.ORS", normalTr);
  Require(!pers.IsScriptRead("01/01-00-A00"),
          "Replay completion MUST NOT mark unread scene as read");

  // 4. Completing in normal forward story mode MUST mark read & dirty!
  pers.SetReplayReadSuppression(false);
  pers.OnSceneCompleted("Script/01/01-00-A00.ORS", normalTr);
  Require(pers.IsScriptRead("01/01-00-A00"),
          "Forward scene completion MUST mark scene read");
  Require(pers.IsGlobalFlagDirty(),
          "Forward scene completion MUST mark GlobalFlag dirty");

  fs::remove_all(tempRoot);
  std::cout << "[PASS] Test5ExactReadSceneTimingAndSkipGate\n";
}

// ---------------------------------------------------------------------------
// Test 6: True nested refcount Pause/Resume (§19) + real MediaPlayer
// bufferedAudioSeconds() PCM pipeline (§20)
// ---------------------------------------------------------------------------
void Test6NestedPauseAndRealMediaPlayerPcm() {
  using namespace CrossDays;
  struct DummyRuntime final : public Kotonoha::Runtime {
    DummyRuntime()
        : Kotonoha::Runtime("CrossDaysA6R5Test", "0.1", "cross-days-a6r5-test") {
    }
    void init(Kotonoha::Engine &) override {}
    void render(Kotonoha::RendererRef, float) override {}
    void update() override {}
    bool onEvent(Kotonoha::EventRef) override { return false; }
  };
  Kotonoha::EngineOptions eo;
  eo.rendererOverride = "software";
  eo.persistSettings = false;
  eo.subtitleStylePath =
      (fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" / "styles.ass").string();
  DummyRuntime dummy;
  Kotonoha::Engine engine(dummy, eo);

  auto provider = std::make_shared<InMemoryAssetProvider>();
  provider->Put("BGM/CD_BGM/a6r5bgm.OGG",
                MakeSyntheticWavPcm16Stereo(2.0, 440.0));
  const std::string preparedOrsText = "[Next]=\"00:00:06\";\r\n";
  provider->Put("Script/prepared-load.ORS",
                std::vector<Uint8>(preparedOrsText.begin(),
                                   preparedOrsText.end()));
  const std::string malformedOrsText = "[Next]=\"not-a-timecode\";\r\n";
  provider->Put("Script/malformed-load.ORS",
                std::vector<Uint8>(malformedOrsText.begin(),
                                   malformedOrsText.end()));
  CrossDaysSpeakerRegistry speakers;
  const fs::path tempRoot = MakeTempDir("media");
  CrossDaysPersistence pers(tempRoot / "docs", tempRoot / "cfg");

  CrossDaysScenePlayer player(engine, provider, speakers, nullptr, &pers);

  // Nested integer refcount pause holds (§19) composed with bitmask reasons
  Require(!player.IsPaused() && player.PauseHoldCount() == 0u &&
              player.NestedPauseHoldCount() == 0u,
          "Initial pause state must be unpaused / 0");
  player.AcquireNestedPauseHold();
  player.AcquireNestedPauseHold();
  player.AcquireNestedPauseHold();
  player.AcquirePauseHold(CrossDaysScenePlayer::PauseReason::Manual);
  player.AcquirePauseHold(CrossDaysScenePlayer::PauseReason::ModalOverlay);
  player.AcquirePauseHold(CrossDaysScenePlayer::PauseReason::FocusLoss);
  Require(player.IsPaused() && player.NestedPauseHoldCount() == 3u &&
              player.PauseHoldCount() == 6u,
          "Nested + bitmask pause hold count must equal 6");

  player.ReleaseNestedPauseHold();
  player.ReleaseNestedPauseHold();
  Require(player.IsPaused() && player.NestedPauseHoldCount() == 1u &&
              player.PauseHoldCount() == 4u,
          "Partial nested release must stay paused");
  player.ReleaseNestedPauseHold();
  player.ReleaseNestedPauseHold(); // underflow guard
  Require(player.NestedPauseHoldCount() == 0u && player.IsPaused(),
          "Underflow release must clamp to 0 while Manual/Modal/Focus held");
  player.ReleasePauseHold(CrossDaysScenePlayer::PauseReason::ModalOverlay);
  player.ReleasePauseHold(CrossDaysScenePlayer::PauseReason::FocusLoss);
  Require(player.IsPaused() && player.PauseHoldCount() == 1u,
          "Manual hold must remain active after Modal+Focus release");
  player.ReleasePauseHold(CrossDaysScenePlayer::PauseReason::Manual);
  Require(!player.IsPaused() && player.PauseHoldCount() == 0u,
          "Releasing last hold must unpause");

  // Real Kotonoha::MediaPlayer PCM BGM playback + bufferedAudioSeconds() (§20)
  // + exact read-scene timing through real ScenePlayer load/finish!
  const std::string orsText =
      "[PlayBgm]=\"00:00:00, BGM/CD_BGM/a6r5bgm, 00:02:00\";\r\n"
      "[Next]=\"00:00:06\";\r\n";
  std::string err;
  Require(player.LoadParsedScript("Script/01/01-00-A00.ORS", ParseOrs(orsText),
                                  &err, false),
          "LoadParsedScript scene 1 failed: " + err);
  const auto activePathBeforePrepare = player.NarrativeState().scriptLogicalPath;
  const double positionBeforePrepare = player.PositionSeconds();
  CrossDaysScenePlayer::PreparedScene preparedScene{};
  Require(player.PrepareSceneFromProvider("Script/prepared-load",
                                          &preparedScene, &err),
          "PrepareSceneFromProvider valid ORS failed: " + err);
  Require(player.NarrativeState().scriptLogicalPath == activePathBeforePrepare &&
              player.PositionSeconds() == positionBeforePrepare,
          "Preparing an ORS must not mutate the active scene or clock");
  Require(!player.PrepareSceneFromProvider("Script/missing-load", nullptr,
                                           &err) &&
              err.find("output is null") != std::string::npos,
          "PrepareSceneFromProvider must reject a null output without mutation");
  Require(!player.PrepareSceneFromProvider("Script/missing-load",
                                           &preparedScene, &err) &&
              err.find("not found") != std::string::npos,
          "PrepareSceneFromProvider must reject a missing ORS before commit");
  Require(!player.PrepareSceneFromProvider("Script/malformed-load",
                                           &preparedScene, &err) &&
              err.find("ORS parse error") != std::string::npos,
          "PrepareSceneFromProvider must reject malformed ORS before commit");
  Require(player.NarrativeState().scriptLogicalPath == activePathBeforePrepare &&
              player.PositionSeconds() == positionBeforePrepare,
          "Failed ORS preflight must preserve the active scene and clock");
  Require(player.CommitPreparedScene(std::move(preparedScene), &err, false),
          "CommitPreparedScene failed: " + err);
  Require(player.NarrativeState().scriptLogicalPath ==
              "Script/prepared-load.ORS" &&
              player.PositionSeconds() == 0.0,
          "CommitPreparedScene must install the prepared ORS at tick zero");
  const fs::path routePath =
      fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
      "cross-days.ktnroute";
  CrossDaysKtrfSession bridgeSession;
  CrossDaysKtrfScene bridgeStart{};
  Kotonoha_KtrfError bridgeKtrfError{};
  Require(bridgeSession.OpenFile(routePath.string().c_str(), true,
                                 &bridgeKtrfError) &&
              bridgeSession.ResetNewGame(&bridgeStart, &bridgeKtrfError),
          "Failed to initialize prepared-scene bridge fixture");
  provider->Put(bridgeStart.orsLogicalPath,
                std::vector<Uint8>(preparedOrsText.begin(),
                                   preparedOrsText.end()));
  CrossDaysGameplayBridge bridge(bridgeSession, player, &pers);
  CrossDaysScenePlayer::PreparedScene bridgePrepared{};
  Require(player.PrepareSceneFromProvider(bridgeStart.orsLogicalPath,
                                          &bridgePrepared, &err),
          "Prepare bridge current-scene ORS failed: " + err);
  GameplayBridgeAdvanceReport bridgeReport{};
  Require(bridge.LoadPreparedCurrentScene(std::move(bridgePrepared),
                                          &bridgeReport, &err),
          "LoadPreparedCurrentScene failed: " + err);
  Require(bridge.ActiveScene().sceneKey == bridgeStart.sceneKey &&
              bridgeReport.scene.sceneKey == bridgeStart.sceneKey &&
              player.NarrativeState().scriptLogicalPath ==
                  bridgeStart.orsLogicalPath,
          "Prepared bridge load must install the already-activated KTRF scene");
  Require(player.LoadParsedScript("Script/01/01-00-A00.ORS", ParseOrs(orsText),
                                  &err, false),
          "Restore ScenePlayer fixture after prepared-scene test failed: " + err);
  // Entering scene MUST NOT mark read via persistence boundary!
  Require(!pers.IsScriptRead("01/01-00-A00"),
          "ScenePlayer LoadParsedScript must NOT mark scene read on entry");

  // Advance partway: BGM MediaPlayer is active; query real bufferedAudioSeconds
  player.Advance(engine.GetRenderer(), 0.05);
  player.Advance(engine.GetRenderer(), 0.05);
  const double bufSec = player.ActiveBgmBufferedAudioSeconds();
  Require(std::isfinite(bufSec) && bufSec >= 0.0,
          "ActiveBgmBufferedAudioSeconds() must return finite non-negative "
          "value from Kotonoha::MediaPlayer::bufferedAudioSeconds()");
  const auto snapMid = player.SnapshotTelemetry();
  Require(snapMid.bgmActive && snapMid.unexpectedBackwardAudioRegressions == 0u,
          "BGM MediaPlayer must be active with 0 backward regressions");
  const std::uint64_t bgmId1 = snapMid.bgmInstanceId;

  // Finish scene -> MUST now mark read via OnSceneCompleted!
  player.Advance(engine.GetRenderer(), 0.20);
  Require(player.IsFinished(), "Scene 1 must finish at 0.25s");
  Require(pers.IsScriptRead("01/01-00-A00"),
          "ScenePlayer completion MUST mark scene read via persistence boundary");

  // Load scene 2 with same BGM & preserveBgm=true -> uninterrupted instance!
  Require(player.LoadParsedScript("Script/01/01-00-A01.ORS", ParseOrs(orsText),
                                  &err, true),
          "LoadParsedScript scene 2 failed: " + err);
  player.Advance(engine.GetRenderer(), 0.05);
  const auto snap2 = player.SnapshotTelemetry();
  Require(snap2.bgmActive && snap2.bgmInstanceId == bgmId1 &&
              snap2.unexpectedBackwardAudioRegressions == 0u,
          "Continuous BGM across scene boundary must preserve instanceId");

  player.Stop(false);
  fs::remove_all(tempRoot);
  std::cout << "[PASS] Test6NestedPauseAndRealMediaPlayerPcm (buffered_sec="
            << bufSec << ")\n";
}

// ---------------------------------------------------------------------------
// Test 7: Runtime-integrated LoadSlot ORS preflight failure is transactional.
// The real KTRF/session/persistence/bridge/player are exercised with isolated
// synthetic ORS assets. Missing and malformed final tag-1 scenes both fail
// before Persistence::LoadSlot may publish flags, BackRules or SP records.
// ---------------------------------------------------------------------------
void Test7RuntimeLoadPreflightFailureIsTransactional() {
  using namespace CrossDays;
  const fs::path ktrfPath = fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
                            "cross-days.ktnroute";
  const fs::path stylesPath = fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
                              "styles.ass";
  const std::string validOrs = "[Next]=\"00:00:06\";\r\n";
  const std::string malformedOrs = "[Next]=\"not-a-timecode\";\r\n";

  const auto runCase = [&](bool malformed) {
    const fs::path tempRoot = MakeTempDir(malformed ? "load-preflight-malformed"
                                                    : "load-preflight-missing");
    auto provider = std::make_shared<InMemoryAssetProvider>();
    provider->Put("Script/01/01-00-A00.ORS",
                  std::vector<Uint8>(validOrs.begin(), validOrs.end()));
    provider->Put("Script/01/01-00-A01.ORS",
                  std::vector<Uint8>(validOrs.begin(), validOrs.end()));

    CrossDaysLaunchConfig cfg;
    cfg.ktrfPath = ktrfPath;
    cfg.stylesAssPath = stylesPath;
    cfg.documentsDir = tempRoot / "documents";
    cfg.configDir = tempRoot / "config";
    cfg.headlessSmoke = true;
    cfg.skipIntro = true;

    Kotonoha::EngineOptions eo;
    eo.rendererOverride = "software";
    eo.persistSettings = false;
    eo.subtitleStylePath = stylesPath.string();
    CrossDaysGameRuntime rt(cfg, provider);
    Kotonoha::Engine engine(rt, eo);
    struct RuntimeGuard {
      CrossDaysGameRuntime &runtime;
      fs::path root;
      ~RuntimeGuard() {
        runtime.Shutdown();
        std::error_code ec;
        fs::remove_all(root, ec);
      }
    } guard{rt, tempRoot};

    rt.SetAuthenticFadeTransitionsInHeadless(false);
    rt.SetAuthenticMenuAnimationsInHeadless(false);
    std::string err;
    Kotonoha_KtrfError kerr{};
    CrossDaysKtrfScene savedScene{};
    Require(rt.TriggerCommand("title.new_game", &err),
            "Runtime preflight fixture New Game failed: " + err);
    Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A00",
            "Runtime preflight fixture must start at A00");

    // Give the save a distinct SP bank so an accidental LoadSlot publication
    // would be observable independently of flags, coordinate and BackRules.
    CrossDaysSLogRecord liveSp{};
    liveSp.tag = 3;
    liveSp.name = u"opaque-live-record";
    liveSp.secondary = u"LIVE-OPAQUE";
    rt.Session().ReplacePersistedSpCheckpoints({liveSp}, {});
    Require(rt.Persistence().SaveSlotAtomic(0, rt.Session(),
                                            "runtime-preflight-A00", &err),
            "Write valid A00 SLog fixture: " + err);

    // Make the slot's persisted SP identity differ from the live bank. If
    // LoadSlot ran, it would replace LIVE-OPAQUE with SAVED-ONLY.
    std::vector<std::uint8_t> slogBytes;
    Require(CrossDaysPersistence::ReadFileBytes(
                rt.Persistence().SaveSlotPath(0), &slogBytes, &err),
            "Read disposable SLog fixture: " + err);
    CrossDaysSLog savedSlog{};
    Require(CrossDaysPersistenceCodec::ParseSLog(slogBytes, &savedSlog, &err),
            "Parse disposable SLog fixture: " + err);
    auto savedSp = std::find_if(savedSlog.records.begin(), savedSlog.records.end(),
                                [](const auto &record) { return record.tag == 3; });
    Require(savedSp != savedSlog.records.end(),
            "SLog fixture must contain its live opaque tag-3 record");
    savedSp->secondary = u"SAVED-ONLY";
    Require(CrossDaysPersistenceCodec::SerializeSLog(savedSlog, &slogBytes, &err) &&
                CrossDaysPersistence::WriteFileBytesAtomic(
                    rt.Persistence().SaveSlotPath(0), slogBytes, &err),
            "Rewrite disposable SLog with distinct saved SP bank: " + err);

    Require(rt.TriggerCommand("bar.skip", &err),
            "Advance from A00 to A01 for live-state baseline: " + err);
    Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A01",
            "Live session must advance to A01 before failed load");
    rt.StepSimulation(0.25);
    Require(rt.ScenePlayer().NarrativeState().currentTick > 0u &&
                rt.Session().BackRules().Depth() >= 1u,
            "Live A01 baseline must have a nonzero clock and BackRules history");

    Require(rt.Session().State().WriteSessionInt("A6R24_TXN_SESSION", 314, &kerr),
            std::string("Seed live session sentinel: ") + kerr.message);
    Require(rt.Session().State().WriteGlobalInt("A6R24_TXN_GLOBAL", 271, &kerr),
            std::string("Seed live global sentinel: ") + kerr.message);

    Require(rt.Session().CurrentScene(&savedScene, &kerr),
            std::string("Capture live KTRF coordinate: ") + kerr.message);
    const auto sessionBefore = rt.Session().State().ExportSessionIntegers();
    const auto globalsBefore = rt.Session().State().ExportGlobalIntegers();
    const auto backDepthBefore = rt.Session().BackRules().Depth();
    const auto *backTop = rt.Session().BackRules().Peek();
    Require(backTop != nullptr, "Live BackRules stack must expose its predecessor");
    const auto backTopNode = backTop->nodeIndex;
    const auto backTopRoute = backTop->route;
    const auto backTopScene = backTop->scene;
    const auto backTopKey = backTop->sceneKey;
    const auto spRecordsBefore = rt.Session().PersistedSpRecords();
    const auto spCheckpointCountBefore =
        rt.Session().PersistedSpCheckpointCount();
    const auto playerPathBefore =
        rt.ScenePlayer().NarrativeState().scriptLogicalPath;
    const auto playerTickBefore = rt.ScenePlayer().NarrativeState().currentTick;
    const auto playerSecondsBefore = rt.ScenePlayer().PositionSeconds();
    const auto bridgeSceneBefore = rt.Bridge().ActiveScene();
    BackLogEntry sentinel{};
    sentinel.sceneKey = bridgeSceneBefore.sceneKey;
    sentinel.textUtf8 = "A6-R24 preflight must clear visual BackLog";
    rt.UiModels().AppendBackLog(sentinel);
    Require(!rt.UiModels().BackLog().empty(),
            "Seed visual BackLog before runtime LoadSlot preflight");

    if (malformed) {
      provider->Put("Script/01/01-00-A00.ORS",
                    std::vector<Uint8>(malformedOrs.begin(), malformedOrs.end()));
    } else {
      provider->Erase("Script/01/01-00-A00.ORS");
    }

    Require(rt.TriggerCommand("bar.load", &err),
            "Open Load overlay for runtime preflight failure: " + err);
    Require(rt.CurrentScreen() == InteractiveScreen::Load &&
                rt.ScenePlayer().IsPaused(),
            "Load overlay must own the expected modal pause hold");
    Require(rt.TriggerCommand("load.slot.0", &err),
            "Dispatch LoadSlot for runtime preflight failure: " + err);
    const std::string loadError = rt.LastError();
    Require(malformed ? loadError.find("ORS parse error") != std::string::npos
                      : loadError.find("not found") != std::string::npos,
            "Runtime must expose the deterministic ORS preflight failure (got: " +
                loadError + ")");

    CrossDaysKtrfScene currentAfter{};
    Require(rt.Session().CurrentScene(&currentAfter, &kerr),
            std::string("Read KTRF coordinate after failed load: ") + kerr.message);
    const auto *backTopAfter = rt.Session().BackRules().Peek();
    const auto &spRecordsAfter = rt.Session().PersistedSpRecords();
    const auto previews = rt.Persistence().ListSaveSlots(1);
    Require(!previews.empty() && previews[0].occupied &&
                previews[0].sceneKey == "01/01-00-A00",
            "Failed runtime preflight must leave the valid A00 SLog slot intact");
    Require(rt.Session().State().ExportSessionIntegers() == sessionBefore &&
                rt.Session().State().ExportGlobalIntegers() == globalsBefore &&
                currentAfter.nodeIndex == savedScene.nodeIndex &&
                currentAfter.route == savedScene.route &&
                currentAfter.scene == savedScene.scene &&
                currentAfter.sceneKey == savedScene.sceneKey,
            "Failed ORS preflight must not publish KTRF coordinate or session/global flags");
    Require(rt.Session().BackRules().Depth() == backDepthBefore &&
                backTopAfter != nullptr && backTopAfter->nodeIndex == backTopNode &&
                backTopAfter->route == backTopRoute &&
                backTopAfter->scene == backTopScene &&
                backTopAfter->sceneKey == backTopKey,
            "Failed ORS preflight must preserve the live BackRules stack and top entry");
    Require(spRecordsAfter.size() == spRecordsBefore.size() &&
                !spRecordsAfter.empty() &&
                spRecordsAfter.front().secondary == u"LIVE-OPAQUE" &&
                rt.Session().PersistedSpCheckpointCount() ==
                    spCheckpointCountBefore &&
                !rt.Session().HasPersistedSpCheckpoint("SAVED-ONLY"),
            "Failed ORS preflight must preserve the live SP bank instead of publishing saved tag-3 records");
    Require(rt.ScenePlayer().NarrativeState().scriptLogicalPath == playerPathBefore &&
                rt.ScenePlayer().NarrativeState().currentTick == playerTickBefore &&
                std::abs(rt.ScenePlayer().PositionSeconds() - playerSecondsBefore) <
                    1e-9 &&
                rt.Bridge().ActiveScene().nodeIndex == bridgeSceneBefore.nodeIndex &&
                rt.Bridge().ActiveScene().sceneKey == bridgeSceneBefore.sceneKey,
            "Failed ORS preflight must preserve the active player scene, clock and bridge scene");
    Require(rt.UiModels().BackLog().empty(),
            "Runtime must clear visual BackLog before ORS preflight, matching retail LoadSlot ordering");

    std::cout << "[PASS] Test7RuntimeLoadPreflightFailureIsTransactional ("
              << (malformed ? "malformed" : "missing") << ")\n";
  };

  runCase(false);
  runCase(true);
}

// ---------------------------------------------------------------------------
// Test 8: RouteMap tag-3 checkpoints remain retryable after ORS load failure.
// Retail applies the selected FlgH overlay before loading the script, but only
// erases the selected SP key and lexical successors after script load succeeds.
// ---------------------------------------------------------------------------
void Test8RouteMapCheckpointRetryAfterOrsFailure() {
  using namespace CrossDays;
  const fs::path tempRoot = MakeTempDir("route-map-sp-retry");
  const fs::path ktrfPath = fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
                            "cross-days.ktnroute";
  const fs::path stylesPath = fs::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
                              "styles.ass";
  const std::string validOrs = "[Next]=\"00:00:06\";\r\n";
  auto provider = std::make_shared<InMemoryAssetProvider>();
  provider->Put("Script/01/01-00-A00.ORS",
                std::vector<Uint8>(validOrs.begin(), validOrs.end()));
  provider->Put("Script/01/01-00-A01.ORS",
                std::vector<Uint8>(validOrs.begin(), validOrs.end()));

  CrossDaysLaunchConfig cfg;
  cfg.ktrfPath = ktrfPath;
  cfg.stylesAssPath = stylesPath;
  cfg.documentsDir = tempRoot / "documents";
  cfg.configDir = tempRoot / "config";
  cfg.headlessSmoke = true;
  cfg.skipIntro = true;
  Kotonoha::EngineOptions eo;
  eo.rendererOverride = "software";
  eo.persistSettings = false;
  eo.subtitleStylePath = stylesPath.string();
  CrossDaysGameRuntime rt(cfg, provider);
  Kotonoha::Engine engine(rt, eo);
  struct RuntimeGuard {
    CrossDaysGameRuntime &runtime;
    fs::path root;
    ~RuntimeGuard() {
      runtime.Shutdown();
      std::error_code ec;
      fs::remove_all(root, ec);
    }
  } guard{rt, tempRoot};

  rt.SetAuthenticFadeTransitionsInHeadless(false);
  rt.SetAuthenticMenuAnimationsInHeadless(false);
  std::string err;
  Require(rt.TriggerCommand("title.new_game", &err),
          "RouteMap SP retry fixture New Game failed: " + err);
  rt.StepSimulation(0.125);
  Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A00" &&
              rt.ScenePlayer().NarrativeState().currentTick > 0u,
          "RouteMap SP retry fixture must have a live A00 player clock");

  Kotonoha_KtrfError kerr{};
  CrossDaysKtrfScene a00{}, a01{};
  Require(rt.Session().ResolveSceneKey("01/01-00-A00", &a00, &kerr) &&
              rt.Session().ResolveSceneKey("01/01-00-A01", &a01, &kerr),
          std::string("Resolve synthetic RouteMap targets: ") + kerr.message);
  const auto makeCheckpoint = [](const std::string &key,
                                 const CrossDaysKtrfScene &scene) {
    CrossDaysSLogRecord record{};
    record.tag = 3;
    record.name = CrossDaysPersistenceCodec::Utf8ToU16(scene.sceneKey);
    record.secondary = CrossDaysPersistenceCodec::Utf8ToU16(key);
    CrossDaysKtrfSession::PersistedSpCheckpoint checkpoint{};
    checkpoint.key = key;
    checkpoint.record = record;
    checkpoint.scene = scene;
    return checkpoint;
  };
  auto sp099 = makeCheckpoint("SP099", a00);
  auto sp100 = makeCheckpoint("SP100", a01);
  auto sp101 = makeCheckpoint("SP101", a00);
  CrossDaysFlgHEntry sentinelFlag{};
  sentinelFlag.key = CrossDaysPersistenceCodec::Utf8ToU16("A6R24_SP_SENTINEL");
  sentinelFlag.type = 3;
  sentinelFlag.integer = 77;
  sp100.record.flags.entries.push_back(sentinelFlag);
  std::vector<CrossDaysSLogRecord> records{
      sp099.record, sp100.record, sp101.record};
  std::vector<CrossDaysKtrfSession::PersistedSpCheckpoint> checkpoints{
      sp099, sp100, sp101};
  rt.Session().ReplacePersistedSpCheckpoints(std::move(records),
                                             std::move(checkpoints));

  const auto playerPathBefore =
      rt.ScenePlayer().NarrativeState().scriptLogicalPath;
  const auto playerTickBefore = rt.ScenePlayer().NarrativeState().currentTick;
  const auto playerSecondsBefore = rt.ScenePlayer().PositionSeconds();
  const auto bridgeSceneBefore = rt.Bridge().ActiveScene();
  provider->Erase("Script/01/01-00-A01.ORS");

  GameplayBridgeAdvanceReport report{};
  Require(!rt.Bridge().JumpToCheckpoint("SP100", &report, &err) &&
              err.find("not found") != std::string::npos,
          "Missing RouteMap checkpoint ORS must fail visibly and deterministically");
  CrossDaysKtrfScene afterFailedJump{};
  Require(rt.Session().CurrentScene(&afterFailedJump, &kerr) &&
              afterFailedJump.sceneKey == "01/01-00-A01",
          "Retail RouteMap failure ordering must retain the applied target ROOT/SCENE FlgH");
  std::int64_t appliedSentinel = 0;
  Require(rt.Session().State().ReadSessionInt("A6R24_SP_SENTINEL",
                                               &appliedSentinel, &kerr) &&
              appliedSentinel == 77,
          "Retail RouteMap failure must retain the FlgH overlay applied before script load");
  Require(rt.Session().HasPersistedSpCheckpoint("SP099") &&
              rt.Session().HasPersistedSpCheckpoint("SP100") &&
              rt.Session().HasPersistedSpCheckpoint("SP101") &&
              rt.Session().PersistedSpRecords().size() == 3u,
          "Failed RouteMap script load must not consume selected SP100 or lexical successor SP101");
  Require(rt.ScenePlayer().NarrativeState().scriptLogicalPath == playerPathBefore &&
              rt.ScenePlayer().NarrativeState().currentTick == playerTickBefore &&
              std::abs(rt.ScenePlayer().PositionSeconds() - playerSecondsBefore) <
                  1e-9 &&
              rt.Bridge().ActiveScene().sceneKey == bridgeSceneBefore.sceneKey,
          "Failed RouteMap script load must leave active player scene and clock untouched");

  // The same retained checkpoint must be retryable after the ORS becomes
  // available. Success then consumes SP100 and all lexical successors only.
  provider->Put("Script/01/01-00-A01.ORS",
                std::vector<Uint8>(validOrs.begin(), validOrs.end()));
  Require(rt.Bridge().JumpToCheckpoint("SP100", &report, &err),
          "Retry retained SP100 after restoring its ORS: " + err);
  Require(rt.Bridge().ActiveScene().sceneKey == "01/01-00-A01" &&
              rt.ScenePlayer().NarrativeState().scriptLogicalPath ==
                  "Script/01/01-00-A01.ORS" &&
              rt.Session().HasPersistedSpCheckpoint("SP099") &&
              !rt.Session().HasPersistedSpCheckpoint("SP100") &&
              !rt.Session().HasPersistedSpCheckpoint("SP101") &&
              rt.Session().PersistedSpRecords().size() == 1u,
          "Successful RouteMap retry must load A01 and erase SP100 plus successors while retaining SP099");

  std::cout << "[PASS] Test8RouteMapCheckpointRetryAfterOrsFailure\n";
}

} // namespace

int main() {
  try {
    Test1IndependentFlgHCodec();
    Test2IndependentSLogAndRetailSaves();
    Test3ConfigDatAndAll15RetailKeys();
    Test4PersistenceSlotsUnlocksAndBaselines();
    Test5ExactReadSceneTimingAndSkipGate();
    Test6NestedPauseAndRealMediaPlayerPcm();
    Test7RuntimeLoadPreflightFailureIsTransactional();
    Test8RouteMapCheckpointRetryAfterOrsFailure();
    std::cout << "ALL CrossDays A6-R5 Persistence & Runtime Parity Tests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "[FAIL] " << ex.what() << "\n";
    return 1;
  }
}
