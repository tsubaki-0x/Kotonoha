#include <CrossDays/CrossDaysBackRules.hpp>

#include <cstdio>
#include <cstring>
#include <utility>

namespace CrossDays {
namespace {

std::uint32_t ReadU32(const std::uint8_t *p) {
  return static_cast<std::uint32_t>(p[0]) |
         (static_cast<std::uint32_t>(p[1]) << 8u) |
         (static_cast<std::uint32_t>(p[2]) << 16u) |
         (static_cast<std::uint32_t>(p[3]) << 24u);
}

std::int32_t ReadI32(const std::uint8_t *p) {
  const std::uint32_t u = ReadU32(p);
  std::int32_t s = 0;
  std::memcpy(&s, &u, sizeof(s));
  return s;
}

bool SetBackError(Kotonoha_KtrfError *error, Kotonoha_KtrfErrorCode code,
                  const char *msg) {
  if (error != nullptr) {
    error->code = code;
    std::snprintf(error->message, sizeof(error->message), "%s",
                  msg != nullptr ? msg : "Cross Days CDBK error");
  }
  return false;
}

bool ReadCString(const std::uint8_t *table, std::size_t tableSize,
                 std::uint32_t offset, std::string *out) {
  if (offset >= tableSize || out == nullptr)
    return false;
  std::size_t end = offset;
  while (end < tableSize && table[end] != 0u) {
    ++end;
  }
  if (end >= tableSize)
    return false;
  out->assign(reinterpret_cast<const char *>(table + offset), end - offset);
  return true;
}

} // namespace

void CrossDaysBackRules::Clear() { stack_.clear(); }

void CrossDaysBackRules::ClearRuleTable() {
  rulesByCoord_.clear();
  totalRules_ = 0u;
}

bool CrossDaysBackRules::LoadFromKtrfDocument(
    const Kotonoha_KtrfDocument *document, Kotonoha_KtrfError *error) {
  ClearRuleTable();
  if (document == nullptr)
    return true;
  const Kotonoha_KtrfSection *sec = Kotonoha_KtrfFindSection(document, "CDBK");
  if (sec == nullptr)
    return true; // Optional section absent in minimal synthetic fixtures.
  if (sec->payload == nullptr || sec->decoded_size < 24u) {
    return SetBackError(error, KOTONOHA_KTRF_ERROR_FORMAT,
                        "CDBK section truncated");
  }
  const auto *p = sec->payload;
  const std::uint32_t ruleCount = ReadU32(p + 0u);
  const std::uint32_t condCount = ReadU32(p + 4u);
  const std::uint32_t effCount = ReadU32(p + 8u);
  const std::uint32_t strSize = ReadU32(p + 12u);
  const std::uint32_t version = ReadU32(p + 16u);
  if (version != 1u) {
    return SetBackError(error, KOTONOHA_KTRF_ERROR_FORMAT,
                        "unsupported CDBK version");
  }
  const std::size_t rulesBytes = static_cast<std::size_t>(ruleCount) * 36u;
  const std::size_t condsBytes = static_cast<std::size_t>(condCount) * 12u;
  const std::size_t effsBytes = static_cast<std::size_t>(effCount) * 12u;
  const std::size_t expectedSize =
      24u + rulesBytes + condsBytes + effsBytes + strSize;
  if (expectedSize != static_cast<std::size_t>(sec->decoded_size) ||
      strSize == 0u) {
    return SetBackError(error, KOTONOHA_KTRF_ERROR_FORMAT,
                        "CDBK section size mismatch");
  }

  const auto *rulesBase = p + 24u;
  const auto *condsBase = rulesBase + rulesBytes;
  const auto *effsBase = condsBase + condsBytes;
  const auto *strBase = effsBase + effsBytes;

  for (std::uint32_t i = 0u; i < ruleCount; ++i) {
    const auto *rb = rulesBase + static_cast<std::size_t>(i) * 36u;
    CrossDaysBackRule rule{};
    rule.srcRoute = ReadI32(rb + 0u);
    rule.srcScene = ReadI32(rb + 4u);
    rule.dstRoute = ReadI32(rb + 8u);
    rule.dstScene = ReadI32(rb + 12u);
    const std::uint32_t flags = ReadU32(rb + 16u);
    rule.terminal = (flags & 1u) != 0u;
    rule.clearsSession = (flags & 2u) != 0u;
    const std::uint32_t cStart = ReadU32(rb + 20u);
    const std::uint32_t cCnt = ReadU32(rb + 24u);
    const std::uint32_t eStart = ReadU32(rb + 28u);
    const std::uint32_t eCnt = ReadU32(rb + 32u);
    if (cStart > condCount || cCnt > condCount - cStart || eStart > effCount ||
        eCnt > effCount - eStart) {
      ClearRuleTable();
      return SetBackError(error, KOTONOHA_KTRF_ERROR_RANGE,
                          "CDBK condition/effect slice out of bounds");
    }

    rule.conds.reserve(cCnt);
    for (std::uint32_t c = 0u; c < cCnt; ++c) {
      const auto *cb = condsBase + static_cast<std::size_t>(cStart + c) * 12u;
      CrossDaysBackCondition cond{};
      if (!ReadCString(strBase, strSize, ReadU32(cb + 0u), &cond.symbol)) {
        ClearRuleTable();
        return SetBackError(error, KOTONOHA_KTRF_ERROR_RANGE,
                            "CDBK condition string out of bounds");
      }
      const std::uint32_t opCode = ReadU32(cb + 4u);
      cond.op = opCode == 0u ? CrossDaysBackCondOp::Equal
                             : CrossDaysBackCondOp::NotEqual;
      cond.rhs = ReadI32(cb + 8u);
      rule.conds.push_back(std::move(cond));
    }

    rule.effects.reserve(eCnt);
    for (std::uint32_t e = 0u; e < eCnt; ++e) {
      const auto *eb = effsBase + static_cast<std::size_t>(eStart + e) * 12u;
      CrossDaysBackEffect eff{};
      const std::uint32_t strOff = ReadU32(eb + 0u);
      const std::uint32_t kindCode = ReadU32(eb + 4u);
      eff.value = ReadI32(eb + 8u);
      if (kindCode > 3u) {
        ClearRuleTable();
        return SetBackError(error, KOTONOHA_KTRF_ERROR_FORMAT,
                            "CDBK unknown effect kind");
      }
      eff.kind = static_cast<CrossDaysBackEffectKind>(kindCode);
      if (eff.kind != CrossDaysBackEffectKind::ClearSession &&
          !ReadCString(strBase, strSize, strOff, &eff.symbol)) {
        ClearRuleTable();
        return SetBackError(error, KOTONOHA_KTRF_ERROR_RANGE,
                            "CDBK effect string out of bounds");
      }
      rule.effects.push_back(std::move(eff));
    }

    rulesByCoord_[{rule.srcRoute, rule.srcScene}].push_back(std::move(rule));
    ++totalRules_;
  }
  return true;
}

const CrossDaysBackRule *
CrossDaysBackRules::MatchRule(int route, int scene,
                              const CrossDaysStateStore &state) const {
  const auto it = rulesByCoord_.find({route, scene});
  if (it == rulesByCoord_.end())
    return nullptr;
  for (const auto &rule : it->second) {
    bool ok = true;
    for (const auto &cond : rule.conds) {
      std::int64_t val = 0;
      Kotonoha_KtrfError ignored{};
      if (!state.ReadSessionInt(cond.symbol, &val, &ignored)) {
        val = 0;
      }
      const bool eq = (val == static_cast<std::int64_t>(cond.rhs));
      if ((cond.op == CrossDaysBackCondOp::Equal && !eq) ||
          (cond.op == CrossDaysBackCondOp::NotEqual && eq)) {
        ok = false;
        break;
      }
    }
    if (ok)
      return &rule;
  }
  return nullptr;
}

bool CrossDaysBackRules::ApplyRuleEffects(const CrossDaysBackRule &rule,
                                          CrossDaysStateStore *state,
                                          Kotonoha_KtrfError *error) {
  if (state == nullptr)
    return false;
  for (const auto &eff : rule.effects) {
    switch (eff.kind) {
    case CrossDaysBackEffectKind::SetSessionInt:
    case CrossDaysBackEffectKind::SetSessionBool:
      if (!state->WriteSessionInt(eff.symbol, eff.value, error))
        return false;
      break;
    case CrossDaysBackEffectKind::AddFeeling:
      if (!state->AddSessionInt(eff.symbol, eff.value, error))
        return false;
      break;
    case CrossDaysBackEffectKind::ClearSession:
      if (!state->ClearSessionVariables(error))
        return false;
      break;
    }
  }
  return true;
}

void CrossDaysBackRules::Push(CrossDaysBackHistoryEntry entry) {
  stack_.push_back(std::move(entry));
}

const CrossDaysBackHistoryEntry *CrossDaysBackRules::Peek() const noexcept {
  return stack_.empty() ? nullptr : &stack_.back();
}

bool CrossDaysBackRules::Pop(CrossDaysBackHistoryEntry *out) {
  if (stack_.empty())
    return false;
  if (out != nullptr) {
    *out = std::move(stack_.back());
  }
  stack_.pop_back();
  return true;
}

} // namespace CrossDays
