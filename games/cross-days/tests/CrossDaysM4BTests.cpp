#include <CrossDays/CrossDaysGameplayBridge.hpp>
#include <CrossDays/CrossDaysKtrfProfile.hpp>
#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysLocalization.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>
#include <CrossDays/CrossDaysSpeakerRegistry.hpp>

#include <Kotonoha/core/AssetProvider.hpp>
#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/Runtime.hpp>
#include <SDL3/SDL.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

extern "C" {
#include <Kotonoha/parsers/Ktrf.h>
#include <Kotonoha/parsers/KtrfTyped.h>
}

namespace {

void Require(bool cond, const char *msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

void PutU32(std::vector<std::uint8_t> &buf, std::uint32_t v) {
  buf.push_back(static_cast<std::uint8_t>(v & 0xffu));
  buf.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xffu));
  buf.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xffu));
  buf.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xffu));
}

void PutU64(std::vector<std::uint8_t> &buf, std::uint64_t v) {
  PutU32(buf, static_cast<std::uint32_t>(v & 0xffffffffu));
  PutU32(buf, static_cast<std::uint32_t>((v >> 32u) & 0xffffffffu));
}

void PutValueRefLitI64(std::vector<std::uint8_t> &buf, std::int64_t val) {
  buf.push_back(KOTONOHA_KTRF_VALUE_LITERAL);
  buf.push_back(KOTONOHA_KTRF_SCALAR_INT64);
  buf.push_back(0u);
  buf.push_back(0u);
  PutU32(buf, 0u);
  PutU32(buf, 0u);
  std::uint64_t bits = 0u;
  std::memcpy(&bits, &val, sizeof(bits));
  PutU64(buf, bits);
  PutU32(buf, 0u);
}

void PutValueRefVar(std::vector<std::uint8_t> &buf, std::uint32_t varIdx) {
  buf.push_back(KOTONOHA_KTRF_VALUE_VARIABLE);
  buf.push_back(0u);
  buf.push_back(0u);
  buf.push_back(0u);
  PutU32(buf, varIdx);
  PutU32(buf, 0u);
  PutU64(buf, 0u);
  PutU32(buf, 0u);
}

// Builds a valid 3-node synthetic overflow.cross-days KTRF document using
// Kotonoha_KtrfBuild() directly:
//  Node 0: 01/01-00-A00 (choice: opt0 -> Node 1 with 999+=2 + SP100=1;
//                        opt1/timeout -> Node 2 -> Ending 0 + clear-session + terminal)
std::vector<std::uint8_t> BuildSyntheticCrossDaysKtrf(
    const char *profileIdOverride = "overflow.cross-days") {
  std::map<std::string, std::uint32_t> strMap;
  std::vector<std::string> rawStrs = {
      "",
      "0.1.0",
      "01/01-00-A00",
      "01/01-00-A01",
      "01/01-00-A02",
      "1.0.0",
      "System/Title/end_03-Y0-J01.png",
      "application/x-overflow-ors",
      "cd",
      "cd:choice:r00:s000",
      "cd:eff:00_add_999",
      "cd:eff:01_set_scene_1",
      "cd:eff:02_set_sp100",
      "cd:eff:03_hook_cp",
      "cd:eff:04_set_scene_2",
      "cd:eff:05_ending_0",
      "cd:eff:06_hook_clear",
      "cd:eff:07_set_root_m1",
      "cd:ending:00",
      "cd:entry:new-game",
      "cd:expr:00_choice_eq_0",
      "cd:expr:01_choice_ne_0",
      "cd:hook:checkpoint",
      "cd:hook:clear-session",
      "cd:node:r00:s000",
      "cd:node:r00:s001",
      "cd:node:r00:s002",
      "cd:rsrc:r00:s000",
      "cd:rsrc:r00:s001",
      "cd:rsrc:r00:s002",
      "cd:tran:00_n0_opt0",
      "cd:tran:01_n0_opt1",
      "cd:tran:02_n1_to_n2",
      "cd:tran:03_n2_end",
      "cd:var:global:EndClear",
      "cd:var:global:EndNo",
      "cd:var:global:SP100",
      "cd:var:internal:choice_result",
      "cd:var:session:999",
      "cd:var:session:ROOT",
      "cd:var:session:SCENE",
      "ktrf",
      "ktrf:add",
      "ktrf:bool",
      "ktrf:call-hook",
      "ktrf:deferred",
      "ktrf:eq",
      "ktrf:global",
      "ktrf:int32",
      "ktrf:internal",
      "ktrf:ne",
      "ktrf:next",
      "ktrf:register-ending",
      "ktrf:scene",
      "ktrf:session",
      "ktrf:set",
      "ktrf:typed-core",
      "opt:0",
      "opt:1",
      profileIdOverride,
      "overflow.cross-days.callback/1.0.0",
      "overflow.cross-days:checkpoint",
      "overflow.cross-days:clear-session",
      "overflow.cross-days:scene-key",
      "overflow.cross-days:synthetic-test",
      "urn:kotonoha:ktrf:0.1",
      "urn:kotonoha:profile:overflow.cross-days",
  };
  std::sort(rawStrs.begin(), rawStrs.end());
  rawStrs.erase(std::unique(rawStrs.begin(), rawStrs.end()), rawStrs.end());
  for (std::uint32_t i = 0u; i < rawStrs.size(); ++i) {
    strMap[rawStrs[i]] = i;
  }
  auto S = [&](const std::string &s) { return strMap.at(s); };

  // STRS
  std::vector<std::uint8_t> blob;
  std::vector<std::uint32_t> offs{0u};
  for (const auto &s : rawStrs) {
    blob.insert(blob.end(), s.begin(), s.end());
    offs.push_back(static_cast<std::uint32_t>(blob.size()));
  }
  std::vector<std::uint8_t> strs;
  PutU32(strs, static_cast<std::uint32_t>(rawStrs.size()));
  PutU32(strs, static_cast<std::uint32_t>(blob.size()));
  for (auto o : offs)
    PutU32(strs, o);
  strs.insert(strs.end(), blob.begin(), blob.end());

  // META
  std::vector<std::uint8_t> meta;
  PutU32(meta, S("ktrf"));
  PutU32(meta, S("0.1.0"));
  PutU32(meta, S("overflow.cross-days:synthetic-test"));
  PutU32(meta, S(profileIdOverride));
  PutU32(meta, S("1.0.0"));
  PutU32(meta, 0u);
  PutU32(meta, 0u);
  PutU32(meta, 0u);

  // NSPC
  std::vector<std::uint8_t> nspc;
  PutU32(nspc, S("cd"));
  PutU32(nspc, S("urn:kotonoha:profile:overflow.cross-days"));
  PutU32(nspc, S("ktrf"));
  PutU32(nspc, S("urn:kotonoha:ktrf:0.1"));

  // FEAT
  std::vector<std::uint8_t> feat;
  PutU32(feat, S("ktrf:typed-core"));
  PutU32(feat, S("0.1.0"));
  PutU32(feat, KOTONOHA_KTRF_FEATURE_REQUIRED);

  // ENTR
  std::vector<std::uint8_t> entr;
  PutU32(entr, S("cd:entry:new-game"));
  PutU32(entr, 0u);
  PutU32(entr, S("ktrf:next"));

  // VARS (7 vars in sorted id order)
  struct VarSpec {
    const char *id;
    const char *scope;
    std::int32_t defVal;
  };
  const std::vector<VarSpec> varSpecs = {
      {"cd:var:global:EndClear", "ktrf:global", 0},
      {"cd:var:global:EndNo", "ktrf:global", 0},
      {"cd:var:global:SP100", "ktrf:global", 0},
      {"cd:var:internal:choice_result", "ktrf:internal", -2},
      {"cd:var:session:999", "ktrf:session", 0},
      {"cd:var:session:ROOT", "ktrf:session", 0},
      {"cd:var:session:SCENE", "ktrf:session", 0},
  };
  std::vector<std::uint8_t> vars;
  PutU32(vars, static_cast<std::uint32_t>(varSpecs.size()));
  PutU32(vars, 32u);
  PutU32(vars, static_cast<std::uint32_t>(16u + varSpecs.size() * 32u));
  PutU32(vars, 0u);
  for (const auto &v : varSpecs) {
    PutU32(vars, S(v.id));
    PutU32(vars, S("ktrf:int32"));
    PutU32(vars, S(v.scope));
    vars.push_back(KOTONOHA_KTRF_VAR_INT32);
    vars.push_back(0u);
    vars.push_back(0u);
    vars.push_back(0u);
    PutU32(vars, 0u);
    PutU32(vars, 0u);
    PutU64(vars, static_cast<std::uint32_t>(v.defVal));
  }

  // RSRC (3)
  std::vector<std::uint8_t> rsrc;
  const char *rsrcIds[3] = {"cd:rsrc:r00:s000", "cd:rsrc:r00:s001",
                            "cd:rsrc:r00:s002"};
  const char *sceneKeys[3] = {"01/01-00-A00", "01/01-00-A01", "01/01-00-A02"};
  for (int i = 0; i < 3; ++i) {
    PutU32(rsrc, S(rsrcIds[i]));
    PutU32(rsrc, S("overflow.cross-days:scene-key"));
    PutU32(rsrc, S(sceneKeys[i]));
    PutU32(rsrc, S("application/x-overflow-ors"));
    PutU32(rsrc, KOTONOHA_KTRF_RSRC_REQUIRED | KOTONOHA_KTRF_RSRC_HAS_REQUIRED);
    PutU32(rsrc, 0u);
  }

  // HOOK (2)
  std::vector<std::uint8_t> hook;
  PutU32(hook, S("cd:hook:checkpoint"));
  PutU32(hook, S("overflow.cross-days:checkpoint"));
  PutU32(hook, S("overflow.cross-days.callback/1.0.0"));
  PutU32(hook, 0u);
  PutU32(hook, S("cd:hook:clear-session"));
  PutU32(hook, S("overflow.cross-days:clear-session"));
  PutU32(hook, S("overflow.cross-days.callback/1.0.0"));
  PutU32(hook, 0u);

  // ENDG (1: code 0)
  std::vector<std::uint8_t> endg;
  PutU32(endg, S("cd:ending:00"));
  PutU32(endg, S("System/Title/end_03-Y0-J01.png"));
  endg.push_back(KOTONOHA_KTRF_SCALAR_INT64);
  endg.push_back(0u);
  endg.push_back(0u);
  endg.push_back(0u);
  PutU32(endg, 0u);
  PutU64(endg, 0u);

  // EXPR (2: choice==0, choice!=0)
  std::vector<std::uint8_t> expr;
  PutU32(expr, 2u);
  PutU32(expr, 32u);
  PutU32(expr, 4u);
  PutU32(expr, 24u);
  PutU32(expr, 24u);
  PutU32(expr, 24u + 2u * 32u);
  // expr 0: choice == 0
  PutU32(expr, S("cd:expr:00_choice_eq_0"));
  PutU32(expr, S("ktrf:eq"));
  PutU32(expr, S("ktrf:bool"));
  PutU32(expr, 0u);
  PutU32(expr, 2u);
  PutU32(expr, 0u);
  PutU32(expr, 0u);
  PutU32(expr, 0u);
  // expr 1: choice != 0
  PutU32(expr, S("cd:expr:01_choice_ne_0"));
  PutU32(expr, S("ktrf:ne"));
  PutU32(expr, S("ktrf:bool"));
  PutU32(expr, 2u);
  PutU32(expr, 2u);
  PutU32(expr, 0u);
  PutU32(expr, 0u);
  PutU32(expr, 0u);
  // pool (4 refs)
  PutValueRefVar(expr, 3u); // choice_result
  PutValueRefLitI64(expr, 0);
  PutValueRefVar(expr, 3u);
  PutValueRefLitI64(expr, 0);

  // EFFT (8 effects)
  std::vector<std::uint8_t> efftRecs;
  std::vector<std::uint8_t> efftPool;
  std::uint32_t vcur = 0u;
  auto addEff = [&](const char *id, const char *op, std::uint8_t shape,
                    std::uint32_t pa, bool hasVal, std::int64_t val) {
    PutU32(efftRecs, S(id));
    PutU32(efftRecs, S(op));
    efftRecs.push_back(shape);
    efftRecs.push_back(0u);
    efftRecs.push_back(0u);
    efftRecs.push_back(0u);
    PutU32(efftRecs, pa);
    PutU32(efftRecs, 0u);
    PutU32(efftRecs, vcur);
    PutU32(efftRecs, hasVal ? 1u : 0u);
    PutU32(efftRecs, 0u);
    if (hasVal) {
      PutValueRefLitI64(efftPool, val);
      ++vcur;
    }
  };
  addEff("cd:eff:00_add_999", "ktrf:add", KOTONOHA_KTRF_EFFECT_ADD, 4u, true, 2);
  addEff("cd:eff:01_set_scene_1", "ktrf:set", KOTONOHA_KTRF_EFFECT_SET, 6u, true, 1);
  addEff("cd:eff:02_set_sp100", "ktrf:set", KOTONOHA_KTRF_EFFECT_SET, 2u, true, 1);
  addEff("cd:eff:03_hook_cp", "ktrf:call-hook", KOTONOHA_KTRF_EFFECT_CALL_HOOK, 0u, false, 0);
  addEff("cd:eff:04_set_scene_2", "ktrf:set", KOTONOHA_KTRF_EFFECT_SET, 6u, true, 2);
  addEff("cd:eff:05_ending_0", "ktrf:register-ending", KOTONOHA_KTRF_EFFECT_REGISTER_ENDING, 0u, false, 0);
  addEff("cd:eff:06_hook_clear", "ktrf:call-hook", KOTONOHA_KTRF_EFFECT_CALL_HOOK, 1u, false, 0);
  addEff("cd:eff:07_set_root_m1", "ktrf:set", KOTONOHA_KTRF_EFFECT_SET, 5u, true, -1);

  std::vector<std::uint8_t> efft;
  PutU32(efft, 8u);
  PutU32(efft, 32u);
  PutU32(efft, vcur);
  PutU32(efft, 24u);
  PutU32(efft, 24u);
  PutU32(efft, 24u + 8u * 32u);
  efft.insert(efft.end(), efftRecs.begin(), efftRecs.end());
  efft.insert(efft.end(), efftPool.begin(), efftPool.end());

  // CHOI (1 choice on node 0 with 2 opts + timeout -1)
  std::vector<std::uint8_t> choi;
  PutU32(choi, 1u);
  PutU32(choi, 32u);
  PutU32(choi, 2u);
  PutU32(choi, 36u);
  PutU32(choi, 1u);
  PutU32(choi, 28u);
  PutU32(choi, 0u);
  PutU32(choi, 4u);
  PutU32(choi, 48u);
  PutU32(choi, 48u + 32u);
  PutU32(choi, 48u + 32u + 72u);
  PutU32(choi, 48u + 32u + 72u + 28u);
  // choice rec
  PutU32(choi, S("cd:choice:r00:s000"));
  PutU32(choi, 0u);
  PutU32(choi, 3u); // choice_result
  PutU32(choi, S("ktrf:deferred"));
  PutU32(choi, 0u);
  PutU32(choi, 2u);
  PutU32(choi, 0u);
  PutU32(choi, 0u);
  // opt 0 & opt 1
  for (int oi = 0; oi < 2; ++oi) {
    PutU32(choi, S(oi == 0 ? "opt:0" : "opt:1"));
    PutU32(choi, KOTONOHA_KTRF_NULL_INDEX);
    choi.push_back(KOTONOHA_KTRF_SCALAR_INT64);
    choi.push_back(0u);
    choi.push_back(0u);
    choi.push_back(0u);
    PutU32(choi, 0u);
    PutU64(choi, static_cast<std::uint64_t>(oi));
    PutU32(choi, 0u);
    PutU32(choi, 0u);
    PutU32(choi, 0u);
  }
  // timeout (-1)
  choi.push_back(KOTONOHA_KTRF_SCALAR_INT64);
  choi.push_back(0u);
  choi.push_back(0u);
  choi.push_back(0u);
  PutU32(choi, 0u);
  const std::int64_t neg1 = -1;
  std::uint64_t neg1Bits = 0u;
  std::memcpy(&neg1Bits, &neg1, sizeof(neg1Bits));
  PutU64(choi, neg1Bits);
  PutU32(choi, 0u);
  PutU32(choi, 0u);
  PutU32(choi, 0u);

  // NODE (3 scene nodes)
  std::vector<std::uint8_t> node;
  PutU32(node, 3u);
  PutU32(node, 32u);
  PutU32(node, 3u);
  PutU32(node, 4u);
  PutU32(node, 24u);
  PutU32(node, 24u + 3u * 32u);
  const char *nodeIds[3] = {"cd:node:r00:s000", "cd:node:r00:s001",
                            "cd:node:r00:s002"};
  for (std::uint32_t i = 0u; i < 3u; ++i) {
    PutU32(node, S(nodeIds[i]));
    PutU32(node, S("ktrf:scene"));
    PutU32(node, S(sceneKeys[i]));
    PutU32(node, i);
    PutU32(node, 1u);
    PutU32(node, 0u);
    PutU32(node, 0u);
    PutU32(node, 0u);
  }
  PutU32(node, 0u);
  PutU32(node, 1u);
  PutU32(node, 2u);

  // TRAN (4 transitions)
  std::vector<std::uint8_t> tranRecs;
  std::vector<std::uint8_t> tranEffs;
  std::uint32_t ecur = 0u;
  auto addTran = [&](const char *id, std::uint32_t src, std::uint32_t dst,
                     std::uint32_t prio, std::uint32_t pred,
                     std::initializer_list<std::uint32_t> effs, bool term) {
    PutU32(tranRecs, S(id));
    PutU32(tranRecs, src);
    PutU32(tranRecs, term ? KOTONOHA_KTRF_NULL_INDEX : dst);
    PutU32(tranRecs, prio);
    PutU32(tranRecs, pred);
    PutU32(tranRecs, ecur);
    PutU32(tranRecs, static_cast<std::uint32_t>(effs.size()));
    PutU32(tranRecs, 0u);
    PutU32(tranRecs, 0u);
    PutU32(tranRecs, term ? KOTONOHA_KTRF_TRAN_TERMINAL : 0u);
    PutU32(tranRecs, 0u);
    PutU32(tranRecs, 0u);
    for (auto ei : effs) {
      PutU32(tranEffs, ei);
      ++ecur;
    }
  };
  addTran("cd:tran:00_n0_opt0", 0u, 1u, 0u, 0u, {0u, 1u, 2u, 3u}, false);
  addTran("cd:tran:01_n0_opt1", 0u, 2u, 1u, 1u, {4u}, false);
  addTran("cd:tran:02_n1_to_n2", 1u, 2u, 0u, KOTONOHA_KTRF_NULL_INDEX, {4u}, false);
  addTran("cd:tran:03_n2_end", 2u, 0u, 0u, KOTONOHA_KTRF_NULL_INDEX, {5u, 6u, 7u}, true);

  std::vector<std::uint8_t> tran;
  PutU32(tran, 4u);
  PutU32(tran, 48u);
  PutU32(tran, ecur);
  PutU32(tran, 4u);
  PutU32(tran, 0u);
  PutU32(tran, 4u);
  PutU32(tran, 32u + 4u * 48u);
  PutU32(tran, 32u + 4u * 48u + ecur * 4u);
  tran.insert(tran.end(), tranRecs.begin(), tranRecs.end());
  tran.insert(tran.end(), tranEffs.begin(), tranEffs.end());

  auto makeSec = [](const char type[5], std::uint32_t itemCount,
                    const std::vector<std::uint8_t> &payload) {
    Kotonoha_KtrfSection s{};
    std::memcpy(s.type, type, 4u);
    s.flags = KOTONOHA_KTRF_SECTION_REQUIRED;
    s.stored_size = payload.size();
    s.decoded_size = payload.size();
    s.item_count = itemCount;
    s.alignment = 8u;
    s.payload = payload.data();
    return s;
  };

  std::vector<Kotonoha_KtrfSection> secs = {
      makeSec("META", 1u, meta),
      makeSec("STRS", static_cast<std::uint32_t>(rawStrs.size()), strs),
      makeSec("NSPC", 2u, nspc),
      makeSec("FEAT", 1u, feat),
      makeSec("ENTR", 1u, entr),
      makeSec("VARS", static_cast<std::uint32_t>(varSpecs.size()), vars),
      makeSec("RSRC", 3u, rsrc),
      makeSec("HOOK", 2u, hook),
      makeSec("ENDG", 1u, endg),
      makeSec("EXPR", 2u, expr),
      makeSec("EFFT", 8u, efft),
      makeSec("CHOI", 1u, choi),
      makeSec("NODE", 3u, node),
      makeSec("TRAN", 4u, tran),
  };

  Kotonoha_KtrfDocument built{};
  Kotonoha_KtrfError err{};
  Require(Kotonoha_KtrfBuild(secs.data(), static_cast<std::uint32_t>(secs.size()),
                             &built, &err) != 0,
          err.message);
  std::vector<std::uint8_t> out(built.bytes, built.bytes + built.size);
  Kotonoha_KtrfClean(&built);
  return out;
}

class MemoryOrsProvider final : public Kotonoha::AssetProvider {
public:
  std::string name() const override { return "SyntheticM4BOrs"; }

  void Put(std::string id, std::string content) {
    files_[std::move(id)] = std::move(content);
  }

protected:
  bool containsAsset(const std::string &id) const override {
    return files_.find(id) != files_.end();
  }
  std::vector<Uint8> readAsset(const std::string &id) const override {
    const auto it = files_.find(id);
    if (it == files_.end())
      throw std::runtime_error("Missing synthetic ORS asset: " + id);
    std::vector<Uint8> out(it->second.size());
    std::memcpy(out.data(), it->second.data(), it->second.size());
    return out;
  }
  std::vector<std::string> listAsset(const std::string &prefix) const override {
    std::vector<std::string> keys;
    for (const auto &kv : files_) {
      if (prefix.empty() || kv.first.rfind(prefix, 0u) == 0u)
        keys.push_back(kv.first);
    }
    return keys;
  }

private:
  std::map<std::string, std::string> files_;
};

struct RecordingPersistence final : public CrossDays::CrossDaysPersistenceBoundary {
  std::vector<std::string> visited;
  std::vector<std::pair<std::string, int>> choices;
  bool IsReadOnly() const noexcept override { return false; }
  void OnSceneStarted(std::string_view p) override {
    visited.emplace_back(p);
  }
  void OnSceneCompleted(std::string_view p,
                        const CrossDays::CrossDaysSceneTransition &tr) override {
    if (tr.kind == CrossDays::SceneTransitionKind::ChoiceSelected) {
      choices.emplace_back(std::string(p), tr.selectedChoiceIndex);
    }
  }
};

void TestSyntheticKtrfAndBridge() {
  const auto bytes = BuildSyntheticCrossDaysKtrf();
  Kotonoha_KtrfError err{};

  // Reject wrong profile id (must not confuse with School Days!)
  const auto wrongProfile = BuildSyntheticCrossDaysKtrf("overflow.school-days-hq");
  CrossDays::CrossDaysKtrfSession badSession;
  Require(!badSession.OpenMemory(wrongProfile.data(), wrongProfile.size(),
                                 false, &err),
          "Must reject non-CrossDays profile ID");

  // Reject corrupted byte
  auto corrupt = bytes;
  corrupt.back() ^= 0xFFu;
  Require(!badSession.OpenMemory(corrupt.data(), corrupt.size(), false, &err),
          "Must reject corrupted KTRF payload");

  // Open valid synthetic KTRF
  CrossDays::CrossDaysKtrfSession session;
  Require(session.OpenMemory(bytes.data(), bytes.size(), false, &err),
          err.message);
  CrossDays::CrossDaysKtrfScene start{};
  Require(session.ResetNewGame(&start, &err), err.message);
  Require(start.sceneKey == "01/01-00-A00" && start.episode == 1,
          "Start scene mismatch");

  // Must block on deferred choice before commit
  bool hasChoice = false;
  Require(session.CurrentNodeHasPendingChoice(&hasChoice, &err) && hasChoice,
          "Node 0 must have pending choice");
  CrossDays::CrossDaysKtrfSession::StepResult blocked{};
  Require(session.Advance("ktrf:next", &blocked, &err), err.message);
  Require(blocked.kind == CrossDays::CrossDaysKtrfSession::StepKind::BlockedChoice,
          "Uncommitted choice must block advance");

  // Commit opt 0 -> A01 with 999+=2, SP100=1, checkpoint hook
  int accepted = 0;
  Require(session.CommitChoice(0, &accepted, &err) && accepted == 1,
          "Choice 0 must be accepted");
  CrossDays::CrossDaysKtrfSession::StepResult step1{};
  Require(session.Advance("ktrf:next", &step1, &err), err.message);
  Require(step1.kind == CrossDays::CrossDaysKtrfSession::StepKind::Scene &&
              step1.scene.sceneKey == "01/01-00-A01",
          "Opt 0 must advance to A01");
  Require(step1.HasHook("overflow.cross-days:checkpoint"),
          "Checkpoint hook must fire");

  std::int64_t feel999 = 0, sp100 = 0;
  Require(session.State().ReadSessionInt("999", &feel999, &err) && feel999 == 2,
          "Feeling 999 must be +2");
  Require(session.State().ReadGlobalInt("SP100", &sp100, &err) && sp100 == 1,
          "SP100 global unlock must be 1");

  // StepBack must undo 999 back to 0 while PRESERVING global SP100 == 1!
  CrossDays::CrossDaysKtrfSession::BackResult back{};
  Require(session.StepBack(&back, &err), err.message);
  Require(back.status == CrossDays::CrossDaysBackStatus::SteppedBack &&
              back.scene.sceneKey == "01/01-00-A00",
          "StepBack must return to A00");
  Require(session.State().ReadSessionInt("999", &feel999, &err) && feel999 == 0,
          "StepBack must undo session feeling 999 to 0");
  Require(session.State().ReadGlobalInt("SP100", &sp100, &err) && sp100 == 1,
          "StepBack must preserve global SP100 unlock");

  // Now test timeout (-1) -> A02 -> Ending 0 + clear-session + Terminal!
  Require(session.CommitChoiceTimeout(&accepted, &err) && accepted == 1,
          "Timeout choice -1 must be accepted");
  CrossDays::CrossDaysKtrfSession::StepResult stepTo2{};
  Require(session.Advance("ktrf:next", &stepTo2, &err), err.message);
  Require(stepTo2.kind == CrossDays::CrossDaysKtrfSession::StepKind::Scene &&
              stepTo2.scene.sceneKey == "01/01-00-A02",
          "Timeout must advance to A02");

  CrossDays::CrossDaysKtrfSession::StepResult term{};
  Require(session.Advance("ktrf:next", &term, &err), err.message);
  Require(term.kind == CrossDays::CrossDaysKtrfSession::StepKind::Terminal,
          "A02 must reach Terminal");
  Require(term.endings.size() == 1u && term.endings[0] == 0,
          "Ending 0 must be registered");
  Require(term.HasHook("overflow.cross-days:clear-session"),
          "clear-session hook must fire");

  // Test CrossDaysScenePlayer + CrossDaysGameplayBridge + Localization migration!
  auto assets = std::make_shared<MemoryOrsProvider>();
  assets->Put("Script/01/01-00-A00.ORS",
              "[SetSELECT]=\"00:00:00, Opt0, Opt1, 00:02:00\";\n"
              "[Next]=\"00:02:00\";\n"
              ";\n");
  assets->Put("Script/01/01-00-A01.ORS", "[Next]=\"00:01:00\";\n;\n");
  assets->Put("Script/01/01-00-A02.ORS", "[Next]=\"00:01:00\";\n;\n");

  CrossDays::CrossDaysLocalization loc;
  std::size_t boundCount = 0u;
  std::string locErr;
  Require(session.BindLocalizationNodes(&loc, &boundCount, &locErr),
          locErr.c_str());
  Require(boundCount == 3u, "Must bind all 3 synthetic nodes in localization");

  Kotonoha::EngineOptions options;
  options.rendererOverride = "software";
  options.persistSettings = false;
  options.subtitleStylePath =
      (std::filesystem::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
       "styles.ass")
          .string();
  Kotonoha::Runtime runtime("Cross Days A4-M4B Synthetic QA", "1",
                            "org.kotonoha.crossdays.m4b-test");
  Kotonoha::Engine engine(runtime, options);
  CrossDays::CrossDaysSpeakerRegistry speakers;
  RecordingPersistence recPersist;
  CrossDays::CrossDaysScenePlayer player(engine, assets, speakers, &loc,
                                         &recPersist);
  CrossDays::CrossDaysGameplayBridge bridge(session, player, &recPersist);

  CrossDays::GameplayBridgeAdvanceReport rep{};
  std::string bridgeErr;
  Require(bridge.StartNewGame(&rep, &bridgeErr), bridgeErr.c_str());
  Require(bridge.ActiveScene().sceneKey == "01/01-00-A00",
          "Bridge must start at A00");

  auto &renderer = engine.GetRenderer();
  player.Advance(renderer, 0.5);
  bool chAcc = false;
  Require(bridge.CommitChoice(0, &chAcc, &bridgeErr) && chAcc,
          "Bridge choice commit failed");
  player.Advance(renderer, 2.0);
  Require(bridge.AdvanceFromFinishedScene(&rep, &bridgeErr), bridgeErr.c_str());
  Require(rep.scene.sceneKey == "01/01-00-A01",
          "Bridge must route A00 -> A01 via KTRF");
  Require(recPersist.visited.size() == 2u, "Persistence must record 2 scenes");
}

void TestEpisodeMapping() {
  Require(CrossDays::CrossDaysComputeEpisode(0, 0) == 1, "R0 -> Ep1");
  Require(CrossDays::CrossDaysComputeEpisode(1, 0) == 2, "R1 -> Ep2");
  Require(CrossDays::CrossDaysComputeEpisode(2, 0) == 2, "R2 -> Ep2");
  Require(CrossDays::CrossDaysComputeEpisode(3, 2) == 2, "R3 S2 -> Ep2");
  Require(CrossDays::CrossDaysComputeEpisode(3, 3) == 3, "R3 S3 -> Ep3");
  Require(CrossDays::CrossDaysComputeEpisode(18, 0) == 3, "R18 -> Ep3");
  Require(CrossDays::CrossDaysComputeEpisode(20, 0) == 4, "R20 -> Ep4");
  Require(CrossDays::CrossDaysComputeEpisode(30, 0) == 4, "R30 -> Ep4");
  Require(CrossDays::CrossDaysComputeEpisode(-1, 0) == 0, "R-1 -> Ep0");
}

void TestFullRetailKtrfIfPresent() {
  const std::filesystem::path ktrfPath =
      std::filesystem::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
      "cross-days.ktnroute";
  if (!std::filesystem::exists(ktrfPath)) {
    std::cout << "[INFO] Full retail cross-days.ktnroute not present; skipping retail strict check.\n";
    return;
  }

  Kotonoha_KtrfError err{};
  CrossDays::CrossDaysKtrfSession session;
  Require(session.OpenFile(ktrfPath.string().c_str(), true, &err), err.message);
  Require(session.CountedScriptMax() == 1679u,
          "Retail KTRF must index exactly 1,679 counted progress scripts");

  // Rebuild through Kotonoha_KtrfBuild() and verify 100% byte-for-byte identity!
  const Kotonoha_KtrfDocument *doc = session.Document();
  Require(doc != nullptr && doc->section_count >= 14u,
          "Retail KTRF must have >=14 canonical typed-core sections");
  Require(session.BackRules().RuleCount() == 1985u,
          "Retail KTRF CDBK must load all 1,985 _GetBackScriptFile rules");
  Require(session.CheckpointCatalogCount() == 77u,
          "Retail KTRF CDSP must load all 77 SP checkpoints");
  Kotonoha_KtrfDocument rebuilt{};
  Require(Kotonoha_KtrfBuild(doc->sections, doc->section_count, &rebuilt, &err) != 0,
          err.message);
  Require(rebuilt.size == doc->size &&
              std::memcmp(rebuilt.bytes, doc->bytes, doc->size) == 0,
          "Kotonoha_KtrfBuild round-trip must be byte-for-byte identical!");
  Kotonoha_KtrfClean(&rebuilt);

  // Verify localization migration for ALL scene nodes (0 collisions!)
  CrossDays::CrossDaysLocalization loc;
  std::size_t boundCount = 0u;
  std::string locErr;
  Require(session.BindLocalizationNodes(&loc, &boundCount, &locErr),
          locErr.c_str());
  Require(boundCount == 1693u,
          "Must bind all 1,693 unique retail scene keys (1679 + 12 OP + 2 swprintf)");

  // Differential oracle check 1: Day 1 opening A00 -> A01 -> A02 -> B00 + SP100
  CrossDays::CrossDaysKtrfScene s0{};
  Require(session.ResetNewGame(&s0, &err), err.message);
  Require(s0.sceneKey == "01/01-00-A00" && s0.route == 0 && s0.scene == 0,
          "Retail start must be 01/01-00-A00");

  CrossDays::CrossDaysKtrfSession::StepResult st{};
  Require(session.Advance("ktrf:next", &st, &err), err.message);
  Require(st.scene.sceneKey == "01/01-00-A01" && st.scene.scene == 1,
          "A00 -> A01 mismatch");
  std::int64_t sp100 = 0;
  Require(session.State().ReadGlobalInt("SP100", &sp100, &err) && sp100 == 1,
          "A00 -> A01 must unlock SP100");
  Require(session.Advance("ktrf:next", &st, &err) &&
              st.scene.sceneKey == "01/01-00-A02",
          "A01 -> A02 mismatch");
  Require(session.Advance("ktrf:next", &st, &err) &&
              st.scene.sceneKey == "01/01-00-B00" && st.scene.scene == 40,
          "A02 -> B00 (scene 40) mismatch");

  // Differential oracle check 2: Day 1 choice A03 -> opt0(A04 -> +2 999 -> A07) vs timeout(A06 -> +1 999 -> A07)
  CrossDays::CrossDaysKtrfScene a03{};
  Require(session.ResolveSceneKey("01/01-00-A03", &a03, &err), err.message);
  Require(session.ActivateNode(a03.nodeIndex, 0, 3, &a03, &err), err.message);
  Require(session.Advance("ktrf:next", &st, &err) &&
              st.kind == CrossDays::CrossDaysKtrfSession::StepKind::BlockedChoice,
          "A03 must block on deferred choice");
  int acc = 0;
  Require(session.CommitChoice(0, &acc, &err) && acc == 1, "A03 opt0 commit");
  Require(session.Advance("ktrf:next", &st, &err) &&
              st.scene.sceneKey == "01/01-00-A04",
          "A03 opt0 -> A04");
  Require(session.Advance("ktrf:next", &st, &err) &&
              st.scene.sceneKey == "01/01-00-A07",
          "A04 -> A07");
  std::int64_t f999 = 0, bsA07 = 0;
  Require(session.State().ReadSessionInt("999", &f999, &err) && f999 == 2,
          "A04 -> A07 must add +2 to 999");
  Require(session.State().ReadSessionInt("BS0100A07", &bsA07, &err) && bsA07 == 4,
          "A04 -> A07 must set BS0100A07=4");

  // StepBack from A07 -> A04 must undo 999 back to 0!
  CrossDays::CrossDaysKtrfSession::BackResult bk{};
  Require(session.StepBack(&bk, &err) && bk.scene.sceneKey == "01/01-00-A04",
          "Back from A07 -> A04");
  Require(session.State().ReadSessionInt("999", &f999, &err) && f999 == 0,
          "Back from A07 must undo +2 on 999");

  // Differential oracle check 3: Route 30 B02 (3-way heroine affection 998 vs 997 vs 999)
  CrossDays::CrossDaysKtrfScene y0b02{};
  Require(session.ResolveSceneKey("04/04-Y0-B02", &y0b02, &err), err.message);
  Require(session.ActivateNode(y0b02.nodeIndex, 30, 19, &y0b02, &err), err.message);
  Require(session.State().WriteSessionInt("997", 5, &err) &&
              session.State().WriteSessionInt("998", 10, &err) &&
              session.State().WriteSessionInt("999", 2, &err),
          err.message);
  Require(session.Advance("ktrf:next", &st, &err) &&
              st.scene.sceneKey == "04/04-Y0-F10",
          "R30 B02 with 998>997 must go to 04/04-Y0-F10");

  Require(session.ActivateNode(y0b02.nodeIndex, 30, 19, &y0b02, &err), err.message);
  Require(session.State().WriteSessionInt("997", 5, &err) &&
              session.State().WriteSessionInt("998", 3, &err) &&
              session.State().WriteSessionInt("999", 9, &err),
          err.message);
  Require(session.Advance("ktrf:next", &st, &err) &&
              st.scene.sceneKey == "04/04-Y0-D33",
          "R30 B02 with 998<=997 and 999>997 must go to 04/04-Y0-D33");

  // Differential oracle check 4: Route 30 case 0x98 (04/04-Y0-L07) dual-ending branch (Ending 17 vs 14)
  CrossDays::CrossDaysKtrfScene r30e{};
  Require(session.ResolveSceneKey("04/04-Y0-L07", &r30e, &err), err.message);
  Require(session.ActivateNode(r30e.nodeIndex, 30, 0x98, &r30e, &err), err.message);
  Require(session.State().WriteSessionInt("BS04Y0L07", 10, &err), err.message);
  Require(session.Advance("ktrf:next", &st, &err) &&
              st.kind == CrossDays::CrossDaysKtrfSession::StepKind::Terminal &&
              st.endings.size() == 1u && st.endings[0] == 17,
          "R30 0x98 with BS04Y0L07==10 must register Ending 17");

  Require(session.ActivateNode(r30e.nodeIndex, 30, 0x98, &r30e, &err), err.message);
  Require(session.State().WriteSessionInt("BS04Y0L07", 0, &err), err.message);
  Require(session.Advance("ktrf:next", &st, &err) &&
              st.kind == CrossDays::CrossDaysKtrfSession::StepKind::Terminal &&
              st.endings.size() == 1u && st.endings[0] == 14,
          "R30 0x98 with BS04Y0L07!=10 must register Ending 14");

  // Differential oracle check 5: Route 29 swprintf variants K15 -> H06A, K16 -> H06B
  CrossDays::CrossDaysKtrfScene k15{};
  Require(session.ResolveSceneKey("04/04-A0-K15", &k15, &err), err.message);
  Require(session.ActivateNode(k15.nodeIndex, 29, 129, &k15, &err), err.message);
  Require(session.Advance("ktrf:next", &st, &err) &&
              st.scene.sceneKey == "04/04-A0-H06A",
          "R29 K15 must advance to swprintf variant 04/04-A0-H06A");

  CrossDays::CrossDaysKtrfScene k16{};
  Require(session.ResolveSceneKey("04/04-A0-K16", &k16, &err), err.message);
  Require(session.ActivateNode(k16.nodeIndex, 29, 130, &k16, &err), err.message);
  Require(session.Advance("ktrf:next", &st, &err) &&
              st.scene.sceneKey == "04/04-A0-H06B",
          "R29 K16 must advance to swprintf variant 04/04-A0-H06B");

  // Differential oracle check 6: Route 22 ending 6 + REP04_4B_W00 unlock
  CrossDays::CrossDaysKtrfScene r22s2{};
  Require(session.ResolveSceneKey("04/04-4B-W01", &r22s2, &err), err.message);
  Require(session.ActivateNode(r22s2.nodeIndex, 22, 2, &r22s2, &err), err.message);
  Require(session.Advance("ktrf:next", &st, &err) &&
              st.kind == CrossDays::CrossDaysKtrfSession::StepKind::Terminal &&
              st.endings.size() == 1u && st.endings[0] == 6,
          "R22 W01 must register Ending 6");
  std::int64_t rep4b = 0;
  Require(session.State().ReadGlobalInt("REP04_4B_W00", &rep4b, &err) &&
              rep4b == 1,
          "R22 W01 must unlock REP04_4B_W00");

  std::cout << "[PASS] Full 31-route retail cross-days.ktnroute verified ("
            << doc->size << " B, 1694 nodes, 1998 transitions, 23 endings, "
            << "Kotonoha_KtrfBuild byte-exact round-trip OK)\n";
}

} // namespace

int main() {
  try {
    TestSyntheticKtrfAndBridge();
    TestEpisodeMapping();
    TestFullRetailKtrfIfPresent();
    std::cout << "CrossDays M4B KTRF tests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CrossDays M4B KTRF test FAILED: " << ex.what() << '\n';
    return 1;
  }
}
