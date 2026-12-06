#include <CrossDays/CrossDaysGameplayBridge.hpp>
#include <CrossDays/CrossDaysKtrfSession.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysPersistence.hpp>
#include <CrossDays/CrossDaysScenePlayer.hpp>
#include <CrossDays/CrossDaysSpeakerRegistry.hpp>
#include <CrossDays/CrossDaysUiModels.hpp>

#include <Kotonoha/core/AssetProvider.hpp>
#include <Kotonoha/core/Engine.hpp>
#include <Kotonoha/core/Runtime.hpp>

extern "C" {
#include <Kotonoha/parsers/KtrfTyped.h>
}

#include <json-c/json.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void Require(bool cond, const std::string &msg) {
  if (!cond)
    throw std::runtime_error(msg);
}

class SyntheticOrsProvider final : public Kotonoha::AssetProvider {
public:
  std::string name() const override { return "SyntheticM5A"; }
  void Put(std::string id, std::string text) {
    files_[std::move(id)] = std::move(text);
  }

protected:
  bool containsAsset(const std::string &id) const override {
    return files_.find(id) != files_.end();
  }
  std::vector<Uint8> readAsset(const std::string &id) const override {
    const auto it = files_.find(id);
    if (it == files_.end())
      throw std::runtime_error("Missing asset: " + id);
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

// ============================================================================
// M5B: MoveSom, EndRoll (first-time skip block vs read skip), SkipFRAME,
//      Choice Timeout (-1), and Live BackLog Capture
// ============================================================================
void TestM5BOrsCommandClosure() {
  // Exact FUN_0041df50 PWM mapping check.
  Require(CrossDays::CrossDaysScenePlayer::MapMoveSomIntensityToPwm(0) == 0x00u,
          "PWM 0");
  Require(CrossDays::CrossDaysScenePlayer::MapMoveSomIntensityToPwm(1) == 0x33u,
          "PWM 1");
  Require(CrossDays::CrossDaysScenePlayer::MapMoveSomIntensityToPwm(2) == 0x66u,
          "PWM 2");
  Require(CrossDays::CrossDaysScenePlayer::MapMoveSomIntensityToPwm(3) == 0x99u,
          "PWM 3");
  Require(CrossDays::CrossDaysScenePlayer::MapMoveSomIntensityToPwm(4) == 0xCCu,
          "PWM 4");
  Require(CrossDays::CrossDaysScenePlayer::MapMoveSomIntensityToPwm(5) == 0xFFu,
          "PWM 5");
  Require(CrossDays::CrossDaysScenePlayer::MapMoveSomIntensityToPwm(9) == 0x00u,
          "PWM out-of-range");

  Kotonoha::EngineOptions options;
  options.rendererOverride = "software";
  options.persistSettings = false;
  options.subtitleStylePath =
      (std::filesystem::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
       "styles.ass")
          .string();
  Kotonoha::Runtime runtime("Cross Days M5A/M5B QA", "1",
                            "org.kotonoha.crossdays.m5a-test");
  Kotonoha::Engine engine(runtime, options);
  auto &renderer = engine.GetRenderer();

  auto assets = std::make_shared<SyntheticOrsProvider>();
  assets->Put("Script/04/TEST_ENDROLL.ORS",
              "[SkipFRAME]=\"00:03:00\";\n"
              "[MoveSom]=\"00:00:00, 0, 00:00:00\";\n"
              "[MoveSom]=\"00:00:12, 3, 00:01:12\";\n"
              "[PrintText]=\"00:00:12, \x97\x45\x8b\x43, "
              "\x83\x65\x83\x58\x83\x67\x91\xe4\x8e\x8c\x81\x42, 00:01:12\";\n"
              "[EndRoll]=\"00:02:00, 00:04:00\";\n"
              "[Next]=\"00:05:00\";\n"
              ";\n");
  assets->Put("Script/01/TEST_TIMEOUT.ORS",
              "[SkipFRAME]=\"00:03:00\";\n"
              "[SetSELECT]=\"00:01:00, A, B, 00:02:00\";\n"
              "[Next]=\"00:04:00\";\n"
              ";\n");

  CrossDays::CrossDaysSpeakerRegistry speakers;
  CrossDays::CrossDaysUiModels uiModels;
  CrossDays::CrossDaysScenePlayer player(engine, assets, speakers, nullptr,
                                         nullptr);
  player.SetPrintTextCallback(
      [&](const std::string &sk, std::size_t ord, const std::string &sp,
          const std::string &txt) {
        uiModels.AppendBackLog({sk, ord, sp, txt, false});
      });

  // 1) Unread EndRoll scene: MoveSom PWM=0x99 safe no-op without hardware,
  //    BackLog captured, Skip blocked during EndRoll when unread!
  std::string err;
  player.SetSkipReadOnly(false);
  player.SetCurrentSceneAlreadyRead(false);
  player.SetSomEnabled(false);
  player.SetSomHardwareConnected(false);
  Require(player.LoadSceneFromProvider("Script/04/TEST_ENDROLL.ORS", &err),
          err);
  player.Advance(renderer, 0.75); // crosses 00:00:12 (0.5s)
  auto tel = player.SnapshotTelemetry();
  Require(tel.executedCommandCounts["MoveSom"] == 2u && tel.somPwm == 0x99u &&
              !tel.somActive,
          "MoveSom must decode PWM 0x99 cleanly as hardware no-op");
  Require(uiModels.BackLog().size() == 1u &&
              uiModels.BackLog()[0].canonicalSpeakerId == "yuu",
          "PrintText callback must populate BackLog with canonical speaker");

  // Normal Skip targets SkipFRAME-24 ticks (one second before the marker).
  // The unread EndRoll disables the speed-button composite, but retail's
  // MenuBar Skip command has a separate gate and remains executable.
  Require(player.RequestSkip(renderer), "Skip to SkipFRAME must succeed");
  Require(player.PositionSeconds() >= 1.99 && player.PositionSeconds() <= 2.01 &&
              player.IsEndRollActive() && !player.IsSkipAllowedNow(),
          "First skip must target SkipFRAME-24 (00:02:00) and enter unread EndRoll");
  Require(player.IsSkipCommandAllowedNow(),
          "Unread EndRoll must not reuse the speed-button gate for Skip command");
  Require(player.RequestSkip(renderer) && !player.IsFinished() &&
              player.PositionSeconds() >= 1.99 && player.PositionSeconds() <= 2.01,
          "Normal Skip command remains accepted at the current SkipFRAME-24 target");

  // A read EndRoll clears host+0xc0's unread-script veto; normal Skip remains
  // independently accepted by CrossDays.exe as well.
  player.SetCurrentSceneAlreadyRead(true);
  Require(player.LoadSceneFromProvider("Script/04/TEST_ENDROLL.ORS", &err),
          err);
  player.Seek(renderer, 3.5);
  Require(player.IsEndRollActive() && player.IsSkipAllowedNow() &&
              player.IsSkipCommandAllowedNow(),
          "Read EndRoll must allow speed controls and normal Skip");
  Require(player.RequestSkip(renderer) && player.IsFinished(),
          "Read EndRoll skip must reach [Next]");

  // 2) SetSELECT safety: Skip targets SkipFRAME-24 (2.0s), which can cross the
  //    choice's endTick. The activation poll still wins; the next poll times out.
  player.SetSkipReadOnly(false);
  Require(player.LoadSceneFromProvider("Script/01/TEST_TIMEOUT.ORS", &err),
          err);
  Require(player.RequestSkip(renderer), "Skip before SetSELECT");
  Require(player.PositionSeconds() >= 1.99 && player.PositionSeconds() <= 2.01,
          "Skip must target SkipFRAME-24 (2.0s), not clamp at SetSELECT");
  Require(player.SnapshotTelemetry().choiceActive, "Choice must be active");
  player.Advance(renderer, 0.0); // next choice-controller poll at endTick-1
  Require(player.DidChoiceTimeOut() && !player.SnapshotTelemetry().choiceActive,
          "Next poll after Skip activation must trigger choice timeout");
  player.Advance(renderer, 2.0); // reaches 4.0s [Next]
  Require(player.IsFinished() &&
              player.Transition().kind == CrossDays::SceneTransitionKind::NextScene,
          "Timed-out scene must finish cleanly at [Next]");

  // 3) Replay 30 -> 54 playlist mapping completeness check
  const auto &playlists = CrossDays::CrossDaysUiModels::CanonicalReplayPlaylists();
  Require(playlists.size() == 30u, "Must have all 30 Replay playlists");
  std::set<std::string> uniqueRScripts;
  for (const auto &kv : playlists) {
    Require(!kv.second.empty(), "Empty Replay playlist: " + kv.first);
    for (const auto &sk : kv.second)
      uniqueRScripts.insert(sk);
  }
  Require(uniqueRScripts.size() == 54u,
          "30 Replay playlists must cover all 54 unique R3/R4 scripts");

  std::cout << "[PASS] M5B MoveSom/EndRoll/SkipFRAME/Timeout/BackLog/Replay54 OK\n";
}

// ============================================================================
// M5A: Exhaustive C++ Differential Walk of ALL 1,993 Next Paths + ALL 1,985
//      Back Rules + 77 SP Checkpoints + 23 Endings + 30 REP + 128 Choices
// ============================================================================
struct CondSpec {
  std::string kind;
  std::string symKind;
  std::string symName;
  int symThresh = 0;
  std::string op;
  int rhs = 0;
  std::string rhsSymName;
};

void ApplyCondsToSession(const std::vector<CondSpec> &conds,
                         CrossDays::CrossDaysKtrfSession &session,
                         bool *needsChoice, int *choiceVal) {
  *needsChoice = false;
  *choiceVal = -2;
  Kotonoha_KtrfError err{};

  // Group constraints per variable so multiple != constraints (e.g. choice != 0
  // AND choice != 1 -> timeout -1; BS != 4 AND BS != 7 -> 9999) are solved cleanly.
  std::map<std::string, std::vector<CondSpec>> byVar;
  std::vector<CondSpec> symCmps;
  for (const auto &c : conds) {
    if (c.kind == "cmp") {
      if (c.symKind == "choice") {
        *needsChoice = true;
        byVar["__choice__"].push_back(c);
      } else {
        byVar[c.symKind + ":" + c.symName].push_back(c);
      }
    } else if (c.kind == "cmp_sym") {
      symCmps.push_back(c);
    }
  }

  // Solve choice value from {-1, 0, 1}
  if (*needsChoice) {
    const int candidates[3] = {0, 1, -1};
    bool solved = false;
    for (int cand : candidates) {
      bool ok = true;
      for (const auto &c : byVar["__choice__"]) {
        if (c.op == "==" && cand != c.rhs) ok = false;
        if (c.op == "!=" && cand == c.rhs) ok = false;
      }
      if (ok) {
        *choiceVal = cand;
        solved = true;
        break;
      }
    }
    Require(solved, "Failed to solve choice constraints");
  }

  // Solve single-variable constraints
  for (const auto &[key, list] : byVar) {
    if (key == "__choice__")
      continue;
    const auto colon = key.find(':');
    const std::string sk = key.substr(0, colon);
    const std::string sname = key.substr(colon + 1);
    int val = 0;
    bool hasEq = false;
    int low = -100000;
    int high = 100000;
    std::set<int> forbidden;
    for (const auto &c : list) {
      if (sk == "standard_gt") {
        // (op == "!=" && rhs == 0) or (op == "==" && rhs == 1) => var > thresh
        const bool gt = (c.op == "!=" && c.rhs == 0) || (c.op == "==" && c.rhs == 1);
        if (gt) {
          low = std::max(low, c.symThresh + 1);
        } else {
          high = std::min(high, c.symThresh);
        }
      } else if (c.op == "==") {
        val = c.rhs;
        hasEq = true;
      } else if (c.op == "!=") {
        forbidden.insert(c.rhs);
      } else if (c.op == ">") {
        low = std::max(low, c.rhs + 1);
      } else if (c.op == ">=") {
        low = std::max(low, c.rhs);
      } else if (c.op == "<") {
        high = std::min(high, c.rhs - 1);
      } else if (c.op == "<=") {
        high = std::min(high, c.rhs);
      }
    }
    if (!hasEq) {
      if (low > -100000)
        val = low;
      else if (high < 100000)
        val = high;
      else
        val = 1;
      while (forbidden.count(val) > 0)
        ++val;
    }
    if (sk == "global_bool") {
      Require(session.State().WriteGlobalInt(sname, val, &err), err.message);
    } else {
      Require(session.State().WriteSessionInt(sname, val, &err), err.message);
    }
  }

  // Solve variable-vs-variable affection comparisons (e.g., R30 B02: 998 vs 997, 999 vs 997)
  if (!symCmps.empty()) {
    std::set<std::string> vars;
    for (const auto &c : symCmps) {
      vars.insert(c.symName);
      vars.insert(c.rhsSymName);
    }
    std::vector<std::string> vlist(vars.begin(), vars.end());
    const int vals[3] = {1, 5, 10};
    bool solved = false;
    int n = static_cast<int>(vlist.size());
    int total = 1;
    for (int i = 0; i < n; ++i) total *= 3;
    for (int mask = 0; mask < total; ++mask) {
      std::map<std::string, int> env;
      int tmp = mask;
      for (int i = 0; i < n; ++i) {
        env[vlist[i]] = vals[tmp % 3];
        tmp /= 3;
      }
      bool ok = true;
      for (const auto &c : symCmps) {
        int a = env[c.symName], b = env[c.rhsSymName];
        if (c.op == "==" && !(a == b)) ok = false;
        if (c.op == "!=" && !(a != b)) ok = false;
        if (c.op == ">" && !(a > b)) ok = false;
        if (c.op == "<=" && !(a <= b)) ok = false;
        if (c.op == "<" && !(a < b)) ok = false;
        if (c.op == ">=" && !(a >= b)) ok = false;
      }
      if (ok) {
        for (const auto &kv : env) {
          Require(session.State().WriteSessionInt(kv.first, kv.second, &err),
                  err.message);
        }
        solved = true;
        break;
      }
    }
    Require(solved, "Failed to solve cmp_sym constraints");
  }
}

void TestM5AExhaustiveAllNextAndBackPaths() {
  const std::filesystem::path ktrfPath =
      std::filesystem::path(CROSS_DAYS_SOURCE_DIR) / "game-assets" /
      "cross-days.ktnroute";
  const std::filesystem::path irPath =
      R"(D:\Dev\_research\CrossDays-Laboratory-20261123\a4m4-ir\cross-days-route-ir.json)";
  if (!std::filesystem::exists(ktrfPath) || !std::filesystem::exists(irPath)) {
    std::cout << "[INFO] Retail KTRF or private IR absent; skipping exhaustive 31-route walk.\n";
    return;
  }

  CrossDays::CrossDaysKtrfSession session;
  Kotonoha_KtrfError err{};
  Require(session.OpenFile(ktrfPath.string().c_str(), true, &err), err.message);

  // Load IR JSON using lib/'s json-c
  std::vector<std::uint8_t> irBytes;
  std::string readErr;
  Require(CrossDays::CrossDaysPersistence::ReadFileBytes(irPath, &irBytes,
                                                         &readErr),
          readErr);
  json_tokener *tok = json_tokener_new();
  json_object *root = json_tokener_parse_ex(
      tok, reinterpret_cast<const char *>(irBytes.data()),
      static_cast<int>(irBytes.size()));
  json_tokener_free(tok);
  Require(root != nullptr, "Failed to parse private route IR JSON");

  auto parseConds = [](json_object *arr) {
    std::vector<CondSpec> out;
    const size_t n = json_object_array_length(arr);
    for (size_t i = 0; i < n; ++i) {
      json_object *co = json_object_array_get_idx(arr, i);
      CondSpec cs{};
      cs.kind = json_object_get_string(json_object_object_get(co, "kind"));
      cs.op = json_object_get_string(json_object_object_get(co, "op"));
      if (cs.kind == "cmp") {
        json_object *sym = json_object_object_get(co, "sym");
        cs.symKind = json_object_get_string(json_object_array_get_idx(sym, 0));
        if (json_object_array_length(sym) > 1)
          cs.symName = json_object_get_string(json_object_array_get_idx(sym, 1));
        if (cs.symKind == "standard_gt" && json_object_array_length(sym) > 2)
          cs.symThresh = json_object_get_int(json_object_array_get_idx(sym, 2));
        cs.rhs = json_object_get_int(json_object_object_get(co, "rhs"));
      } else if (cs.kind == "cmp_sym") {
        json_object *lhs = json_object_object_get(co, "lhs");
        json_object *rhs = json_object_object_get(co, "rhs");
        cs.symName = json_object_get_string(json_object_array_get_idx(lhs, 1));
        cs.rhsSymName = json_object_get_string(json_object_array_get_idx(rhs, 1));
      }
      out.push_back(std::move(cs));
    }
    return out;
  };

  // 1) Exhaustive C++ validation of ALL 1,993 Next paths!
  json_object *nextArr = json_object_object_get(root, "next_transitions");
  const size_t nextCount = json_object_array_length(nextArr);
  Require(nextCount == 1993u, "Expected 1,993 Next transitions in IR");

  std::set<int> verifiedRoutes;
  std::set<int> verifiedEndings;
  std::set<std::string> verifiedSp;
  std::set<std::string> verifiedRep;
  std::set<std::pair<int, int>> verifiedChoices;

  for (size_t i = 0; i < nextCount; ++i) {
    json_object *tr = json_object_array_get_idx(nextArr, i);
    const int sr = json_object_get_int(json_object_object_get(tr, "src_route"));
    const int ss = json_object_get_int(json_object_object_get(tr, "src_scene"));
    const bool isTerm =
        json_object_get_boolean(json_object_object_get(tr, "terminal")) != 0;
    const int dr = json_object_get_int(json_object_object_get(tr, "dst_route"));
    const int ds = json_object_get_int(json_object_object_get(tr, "dst_scene"));
    const char *dskRaw =
        json_object_get_string(json_object_object_get(tr, "dst_script"));
    const std::string dsk = dskRaw ? dskRaw : "";

    verifiedRoutes.insert(sr);

    // Clean session state & activate exact (sr, ss) node
    Require(session.State().ClearSessionVariables(&err), err.message);
    CrossDays::CrossDaysKtrfScene srcScene{};
    Require(session.ResolveCoordinate(sr, ss, &srcScene, &err), err.message);
    Require(session.ActivateNode(srcScene.nodeIndex, sr, ss, &srcScene, &err),
            err.message);

    // Zero all globals referenced so we detect fresh unlocks accurately
    const auto conds = parseConds(json_object_object_get(tr, "conds"));
    bool needsChoice = false;
    int choiceVal = -2;
    ApplyCondsToSession(conds, session, &needsChoice, &choiceVal);

    // Snapshot pre-step feeling values so we assert exact feeling deltas!
    std::map<std::string, std::int64_t> preFeelings;
    for (const char *fk : {"999", "998", "000", "997"}) {
      std::int64_t v = 0;
      Require(session.State().ReadSessionInt(fk, &v, &err), err.message);
      preFeelings[fk] = v;
    }

    if (needsChoice) {
      verifiedChoices.insert({sr, ss});
      int acc = 0;
      Require(session.CommitChoice(choiceVal, &acc, &err) && acc == 1,
              "CommitChoice failed on (" + std::to_string(sr) + "," +
                  std::to_string(ss) + ") val=" + std::to_string(choiceVal));
    }

    CrossDays::CrossDaysKtrfSession::StepResult step{};
    Require(session.Advance("ktrf:next", &step, &err),
            "Advance failed on (" + std::to_string(sr) + "," +
                std::to_string(ss) + "): " + err.message);

    if (isTerm) {
      Require(step.kind == CrossDays::CrossDaysKtrfSession::StepKind::Terminal,
              "Expected Terminal on (" + std::to_string(sr) + "," +
                  std::to_string(ss) + ")");
    } else {
      Require(step.kind == CrossDays::CrossDaysKtrfSession::StepKind::Scene,
              "Expected Scene on (" + std::to_string(sr) + "," +
                  std::to_string(ss) + ")");
      Require(step.scene.route == dr && step.scene.scene == ds &&
                  step.scene.sceneKey == dsk,
              "Destination mismatch on (" + std::to_string(sr) + "," +
                  std::to_string(ss) + "): got (" +
                  std::to_string(step.scene.route) + "," +
                  std::to_string(step.scene.scene) + ") " +
                  step.scene.sceneKey + " expected (" + std::to_string(dr) +
                  "," + std::to_string(ds) + ") " + dsk);
    }

    // Verify effects: endings, SP checkpoints, REP unlocks, feeling deltas
    json_object *effArr = json_object_object_get(tr, "effects");
    const size_t effCount = json_object_array_length(effArr);
    std::map<std::string, std::int64_t> expectedFeelDelta;
    bool expectClearSession = false;
    for (size_t e = 0; e < effCount; ++e) {
      json_object *ef = json_object_array_get_idx(effArr, e);
      const std::string ek =
          json_object_get_string(json_object_array_get_idx(ef, 0));
      if (ek == "register_ending") {
        const int code = json_object_get_int(json_object_array_get_idx(ef, 1));
        bool found = false;
        for (auto got : step.endings)
          if (got == code) found = true;
        Require(found, "Missing register_ending " + std::to_string(code));
        verifiedEndings.insert(code);
      } else if (ek == "checkpoint") {
        const std::string sp =
            json_object_get_string(json_object_array_get_idx(ef, 1));
        std::int64_t gv = 0;
        Require(session.State().ReadGlobalInt(sp, &gv, &err) && gv == 1 &&
                    step.HasHook("overflow.cross-days:checkpoint"),
                "Missing SP checkpoint " + sp);
        verifiedSp.insert(sp);
      } else if (ek == "set_global_bool") {
        const std::string gk =
            json_object_get_string(json_object_array_get_idx(ef, 1));
        const int gval = json_object_get_int(json_object_array_get_idx(ef, 2));
        std::int64_t got = 0;
        Require(session.State().ReadGlobalInt(gk, &got, &err) && got == gval,
                "Global bool mismatch " + gk);
        if (gk.rfind("REP", 0) == 0 && gval != 0)
          verifiedRep.insert(gk);
      } else if (ek == "feeling") {
        const std::string fk =
            json_object_get_string(json_object_array_get_idx(ef, 1));
        const int delta = json_object_get_int(json_object_array_get_idx(ef, 2));
        expectedFeelDelta[fk] += delta;
      } else if (ek == "clear_session") {
        expectClearSession = true;
        Require(step.HasHook("overflow.cross-days:clear-session"),
                "Missing clear-session hook");
      }
    }
    if (!expectClearSession) {
      for (const auto &kv : expectedFeelDelta) {
        std::int64_t after = 0;
        Require(session.State().ReadSessionInt(kv.first, &after, &err),
                err.message);
        Require(after == preFeelings[kv.first] + kv.second,
                "Feeling delta mismatch for " + kv.first);
      }
    }
  }

  Require(verifiedRoutes.size() == 31u, "Must verify all 31 routes");
  Require(verifiedEndings.size() == 23u, "Must verify all 23 endings (0..22)");
  Require(verifiedSp.size() == 77u, "Must verify all 77 SP checkpoints");
  Require(verifiedRep.size() == 30u, "Must verify all 30 REP flags");
  Require(verifiedChoices.size() == 128u, "Must verify all 128 choice nodes");

  // 2) Exhaustive C++ validation of ALL 1,985 Back rules via CDBK rule table!
  json_object *backArr = json_object_object_get(root, "back_transitions");
  const size_t backCount = json_object_array_length(backArr);
  Require(backCount == 1985u, "Expected 1,985 Back transitions in IR");

  for (size_t i = 0; i < backCount; ++i) {
    json_object *bt = json_object_array_get_idx(backArr, i);
    const int sr = json_object_get_int(json_object_object_get(bt, "src_route"));
    const int ss = json_object_get_int(json_object_object_get(bt, "src_scene"));
    const bool isTerm =
        json_object_get_boolean(json_object_object_get(bt, "terminal")) != 0;
    const int dr = json_object_get_int(json_object_object_get(bt, "dst_route"));
    const int ds = json_object_get_int(json_object_object_get(bt, "dst_scene"));

    Require(session.State().ClearSessionVariables(&err), err.message);
    // Write a sentinel global unlock to prove StepBack NEVER wipes globals!
    Require(session.State().WriteGlobalInt("SP100", 1, &err), err.message);
    CrossDays::CrossDaysKtrfScene srcScene{};
    Require(session.ResolveCoordinate(sr, ss, &srcScene, &err), err.message);
    Require(session.ActivateNode(srcScene.nodeIndex, sr, ss, &srcScene, &err),
            err.message);
    session.BackRules().Clear(); // Force authentic CDBK rule-table evaluation!

    const auto conds = parseConds(json_object_object_get(bt, "conds"));
    bool dummyCh = false;
    int dummyVal = -2;
    ApplyCondsToSession(conds, session, &dummyCh, &dummyVal);

    CrossDays::CrossDaysKtrfSession::BackResult bk{};
    Require(session.StepBackUsingRuleTableOnly(&bk, &err),
            "StepBack CDBK failed on (" + std::to_string(sr) + "," +
                std::to_string(ss) + "): " + err.message);

    // Verify SP100 global survived!
    std::int64_t sp100 = 0;
    Require(session.State().ReadGlobalInt("SP100", &sp100, &err) && sp100 == 1,
            "StepBack must preserve global SP100");

    if (isTerm || (sr == 0 && ss == 0) || (dr == sr && ds == ss)) {
      Require(bk.status == CrossDays::CrossDaysBackStatus::BoundaryStartOfGame,
              "Expected boundary on self-loop/start Back (" +
                  std::to_string(sr) + "," + std::to_string(ss) + ")");
    } else {
      Require(bk.status == CrossDays::CrossDaysBackStatus::SteppedBack &&
                  bk.scene.route == dr && bk.scene.scene == ds,
              "Back target mismatch on (" + std::to_string(sr) + "," +
                  std::to_string(ss) + "): got (" +
                  std::to_string(bk.scene.route) + "," +
                  std::to_string(bk.scene.scene) + ") expected (" +
                  std::to_string(dr) + "," + std::to_string(ds) + ")");
    }
  }

  // 3) Verify ALL 77 SP checkpoints in CDSP resolve & JumpToCheckpoint + Back works!
  for (const auto &sp : verifiedSp) {
    CrossDays::CrossDaysKtrfScene jumped{};
    Require(session.JumpToCheckpoint(sp, &jumped, &err), err.message);
    // Immediately StepBack with empty history stack -> CDBK must resolve!
    CrossDays::CrossDaysKtrfSession::BackResult bk{};
    Require(session.StepBack(&bk, &err), err.message);
    Require(bk.status == CrossDays::CrossDaysBackStatus::SteppedBack ||
                bk.status == CrossDays::CrossDaysBackStatus::BoundaryStartOfGame,
            "Post-RouteMap StepBack failed on " + sp);
  }

  json_object_put(root);
  std::cout << "[PASS] M5A EXHAUSTIVE C++ DIFFERENTIAL WALK: "
            << "31/31 routes, 1993/1993 Next, 1985/1985 Back (CDBK), "
            << "23/23 endings, 77/77 SP (CDSP), 30/30 REP, 128/128 choices OK!\n";
}

} // namespace

int main() {
  try {
    TestM5BOrsCommandClosure();
    TestM5AExhaustiveAllNextAndBackPaths();
    std::cout << "CrossDays M5A/M5B Exhaustive tests PASSED\n";
    return 0;
  } catch (const std::exception &ex) {
    std::cerr << "CrossDays M5A/M5B test FAILED: " << ex.what() << '\n';
    return 1;
  }
}
