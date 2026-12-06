#include <CrossDays/CrossDaysKtrfProfile.hpp>
#include <CrossDays/CrossDaysStateStore.hpp>

#include <Kotonoha/localization/Encoding.hpp>

#include <cstdio>
#include <cstring>
#include <limits>

namespace CrossDays {
namespace {

std::uint32_t VariableCount(const Kotonoha_KtrfDocument *document) {
  if (document == nullptr)
    return 0u;
  const Kotonoha_KtrfSection *section =
      Kotonoha_KtrfFindSection(document, "VARS");
  return section != nullptr ? section->item_count : 0u;
}

bool ExtractSymbol(const char *raw, size_t size, const char *prefix,
                   std::string *symbol) {
  const size_t prefixSize = std::strlen(prefix);
  if (raw == nullptr || symbol == nullptr || size < prefixSize ||
      std::memcmp(raw, prefix, prefixSize) != 0) {
    return false;
  }
  symbol->assign(raw + prefixSize, size - prefixSize);
  return !symbol->empty();
}

} // namespace

bool CrossDaysStateStore::SetError(Kotonoha_KtrfError *error,
                                   Kotonoha_KtrfErrorCode code,
                                   const char *message) {
  if (error != nullptr) {
    error->code = code;
    std::snprintf(error->message, sizeof(error->message), "%s",
                  message != nullptr ? message : "Cross Days KTRF state error");
  }
  return false;
}

bool CrossDaysStateStore::RuntimeValueToInt(
    const Kotonoha_KtrfRuntimeValue &value, std::int64_t *out,
    Kotonoha_KtrfError *error) {
  if (out == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "KTRF integer output is null");
  }
  switch (value.kind) {
  case KOTONOHA_KTRF_RUNTIME_BOOL:
    *out = value.as.boolean_value != 0 ? 1 : 0;
    return true;
  case KOTONOHA_KTRF_RUNTIME_INT64:
    *out = value.as.int64_value;
    return true;
  case KOTONOHA_KTRF_RUNTIME_UINT64:
    if (value.as.uint64_value >
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
      return SetError(error, KOTONOHA_KTRF_ERROR_RANGE,
                      "KTRF variable exceeds signed integer range");
    }
    *out = static_cast<std::int64_t>(value.as.uint64_value);
    return true;
  case KOTONOHA_KTRF_RUNTIME_FLOAT64:
    *out = static_cast<std::int64_t>(value.as.float64_value);
    return true;
  default:
    return SetError(error, KOTONOHA_KTRF_ERROR_FORMAT,
                    "KTRF variable is not numeric");
  }
}

bool CrossDaysStateStore::Bind(Kotonoha_KtrfAdapter *adapter,
                               Kotonoha_KtrfError *error) {
  Unbind();
  if (error != nullptr) {
    error->code = KOTONOHA_KTRF_OK;
    error->message[0] = '\0';
  }
  const auto &profile = CrossDaysKtrfRuntimeProfile();
  if (adapter == nullptr || adapter->document == nullptr ||
      adapter->router.document == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "Cross Days KTRF state store requires a bound adapter");
  }

  adapter_ = adapter;
  const std::uint32_t count = VariableCount(adapter_->document);
  for (std::uint32_t i = 0u; i < count; ++i) {
    Kotonoha_KtrfVariable variable{};
    const char *raw = nullptr;
    size_t size = 0u;
    if (!Kotonoha_KtrfGetVariable(adapter_->document, i, &variable, error) ||
        !Kotonoha_KtrfGetString(adapter_->document, variable.id_str, &raw,
                                &size, error)) {
      Unbind();
      return false;
    }
    std::string symbol;
    if (ExtractSymbol(raw, size, profile.sessionVariablePrefix, &symbol)) {
      sessionIndex_.emplace(std::move(symbol), i);
    } else if (ExtractSymbol(raw, size, profile.globalVariablePrefix,
                             &symbol)) {
      globalIndex_.emplace(std::move(symbol), i);
    } else if (ExtractSymbol(raw, size, profile.internalVariablePrefix,
                             &symbol)) {
      internalIndex_.emplace(std::move(symbol), i);
    }
  }

  if (!HasRuntimeSession(profile.routeSymbol) ||
      !HasRuntimeSession(profile.sceneSymbol)) {
    Unbind();
    return SetError(error, KOTONOHA_KTRF_ERROR_FORMAT,
                    "Cross Days KTRF document lacks ROOT/SCENE variables");
  }
  return true;
}

void CrossDaysStateStore::Unbind() {
  adapter_ = nullptr;
  sessionIndex_.clear();
  globalIndex_.clear();
  internalIndex_.clear();
  detachedSession_.clear();
  detachedGlobal_.clear();
  persistedStringStorage_.clear();
}

bool CrossDaysStateStore::HasRuntimeSession(const std::string &symbol) const {
  return sessionIndex_.find(symbol) != sessionIndex_.end();
}

bool CrossDaysStateStore::HasRuntimeGlobal(const std::string &symbol) const {
  return globalIndex_.find(symbol) != globalIndex_.end();
}

bool CrossDaysStateStore::ReadIndexed(
    const std::unordered_map<std::string, std::uint32_t> &index,
    const std::map<std::string, std::int64_t> &detached,
    const std::string &symbol, std::int64_t *value,
    Kotonoha_KtrfError *error) const {
  if (adapter_ == nullptr || value == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "KTRF state store is not bound or output is null");
  }
  const auto it = index.find(symbol);
  if (it != index.end()) {
    Kotonoha_KtrfRuntimeValue runtimeValue{};
    if (!Kotonoha_KtrfRuntimeGetVariable(&adapter_->router.runtime, it->second,
                                         &runtimeValue, error)) {
      return false;
    }
    return RuntimeValueToInt(runtimeValue, value, error);
  }
  const auto detachedIt = detached.find(symbol);
  *value = detachedIt != detached.end() ? detachedIt->second : 0;
  return true;
}

bool CrossDaysStateStore::WriteIndexed(
    const std::unordered_map<std::string, std::uint32_t> &index,
    std::map<std::string, std::int64_t> *detached, const std::string &symbol,
    std::int64_t value, Kotonoha_KtrfError *error) {
  if (adapter_ == nullptr || detached == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "KTRF state store is not bound");
  }
  const auto it = index.find(symbol);
  if (it != index.end()) {
    Kotonoha_KtrfRuntimeValue runtimeValue{};
    runtimeValue.kind = KOTONOHA_KTRF_RUNTIME_INT64;
    runtimeValue.as.int64_value = value;
    return Kotonoha_KtrfRuntimeSetVariable(&adapter_->router.runtime,
                                           it->second, &runtimeValue,
                                           error) != 0;
  }
  (*detached)[symbol] = value;
  return true;
}

bool CrossDaysStateStore::ReadSessionInt(const std::string &symbol,
                                         std::int64_t *value,
                                         Kotonoha_KtrfError *error) const {
  return ReadIndexed(sessionIndex_, detachedSession_, symbol, value, error);
}

bool CrossDaysStateStore::WriteSessionInt(const std::string &symbol,
                                          std::int64_t value,
                                          Kotonoha_KtrfError *error) {
  return WriteIndexed(sessionIndex_, &detachedSession_, symbol, value, error);
}

bool CrossDaysStateStore::AddSessionInt(const std::string &symbol,
                                        std::int64_t delta,
                                        Kotonoha_KtrfError *error) {
  std::int64_t current = 0;
  if (!ReadSessionInt(symbol, &current, error))
    return false;
  if ((delta > 0 && current > std::numeric_limits<std::int64_t>::max() - delta) ||
      (delta < 0 && current < std::numeric_limits<std::int64_t>::min() - delta)) {
    return SetError(error, KOTONOHA_KTRF_ERROR_RANGE,
                    "Cross Days integer addition overflow");
  }
  return WriteSessionInt(symbol, current + delta, error);
}

bool CrossDaysStateStore::ReadGlobalInt(const std::string &symbol,
                                        std::int64_t *value,
                                        Kotonoha_KtrfError *error) const {
  return ReadIndexed(globalIndex_, detachedGlobal_, symbol, value, error);
}

bool CrossDaysStateStore::WriteGlobalInt(const std::string &symbol,
                                         std::int64_t value,
                                         Kotonoha_KtrfError *error) {
  return WriteIndexed(globalIndex_, &detachedGlobal_, symbol, value, error);
}

bool CrossDaysStateStore::ApplyPersistedFlag(const CrossDaysFlgHEntry &entry,
                                             Kotonoha_KtrfError *error) {
  if (adapter_ == nullptr)
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "KTRF state store is not bound");
  const std::string symbol = Kotonoha::Utf16ToUtf8(entry.key);
  const auto sessionIt = sessionIndex_.find(symbol);
  const auto globalIt = globalIndex_.find(symbol);
  const auto internalIt = internalIndex_.find(symbol);
  std::uint32_t variableIndex = KOTONOHA_KTRF_NULL_INDEX;
  if (sessionIt != sessionIndex_.end())
    variableIndex = sessionIt->second;
  else if (globalIt != globalIndex_.end())
    variableIndex = globalIt->second;
  else if (internalIt != internalIndex_.end())
    variableIndex = internalIt->second;
  else if (entry.type == 3 || entry.type == 11)
    return WriteSessionInt(symbol, entry.integer, error);
  else if (entry.type == 4 || entry.type == 8)
    return true; // Preserve the opaque entry in SLog; no KTRF runtime symbol exists.
  else
    return SetError(error, KOTONOHA_KTRF_ERROR_RANGE,
                    "typed persisted FlgH symbol is absent from KTRF runtime");

  Kotonoha_KtrfRuntimeValue value{};
  switch (entry.type) {
  case 3:
    value.kind = KOTONOHA_KTRF_RUNTIME_INT64;
    value.as.int64_value = entry.integer;
    break;
  case 11:
    value.kind = KOTONOHA_KTRF_RUNTIME_BOOL;
    value.as.boolean_value = entry.integer != 0;
    break;
  case 4:
    value.kind = KOTONOHA_KTRF_RUNTIME_FLOAT64;
    {
      float decoded = 0.0f;
      std::memcpy(&decoded, &entry.floatBits, sizeof(decoded));
      value.as.float64_value = static_cast<double>(decoded);
    }
    break;
  case 8:
    persistedStringStorage_.push_back(Kotonoha::Utf16ToUtf8(entry.stringValue));
    value.kind = KOTONOHA_KTRF_RUNTIME_STRING;
    value.as.string_value.data = persistedStringStorage_.back().data();
    value.as.string_value.size = persistedStringStorage_.back().size();
    break;
  default:
    return SetError(error, KOTONOHA_KTRF_ERROR_UNSUPPORTED,
                    "unsupported persisted FlgH type");
  }
  return Kotonoha_KtrfRuntimeSetVariable(&adapter_->router.runtime,
                                        variableIndex, &value, error) != 0;
}

bool CrossDaysStateStore::ReadCoordinate(int *route, int *scene,
                                         Kotonoha_KtrfError *error) const {
  if (route == nullptr || scene == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "coordinate output pointer is null");
  }
  const auto &profile = CrossDaysKtrfRuntimeProfile();
  std::int64_t r = 0;
  std::int64_t s = 0;
  if (!ReadSessionInt(profile.routeSymbol, &r, error) ||
      !ReadSessionInt(profile.sceneSymbol, &s, error)) {
    return false;
  }
  *route = static_cast<int>(r);
  *scene = static_cast<int>(s);
  return true;
}

bool CrossDaysStateStore::WriteCoordinate(int route, int scene,
                                          Kotonoha_KtrfError *error) {
  const auto &profile = CrossDaysKtrfRuntimeProfile();
  return WriteSessionInt(profile.routeSymbol, route, error) &&
         WriteSessionInt(profile.sceneSymbol, scene, error);
}

bool CrossDaysStateStore::ClearSessionVariables(Kotonoha_KtrfError *error) {
  if (adapter_ == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "KTRF state store is not bound");
  }
  Kotonoha_KtrfRuntimeValue zero{};
  zero.kind = KOTONOHA_KTRF_RUNTIME_INT64;
  zero.as.int64_value = 0;
  for (const auto &kv : sessionIndex_) {
    if (!Kotonoha_KtrfRuntimeSetVariable(&adapter_->router.runtime, kv.second,
                                         &zero, error)) {
      return false;
    }
  }
  detachedSession_.clear();
  return true;
}

bool CrossDaysStateStore::Capture(Snapshot *out,
                                  Kotonoha_KtrfError *error) const {
  if (adapter_ == nullptr || out == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "snapshot argument is null or state store unbound");
  }
  const std::uint32_t count = adapter_->router.runtime.variable_count;
  out->runtimeVariables.resize(count);
  for (std::uint32_t i = 0u; i < count; ++i) {
    if (!Kotonoha_KtrfRuntimeGetVariable(&adapter_->router.runtime, i,
                                         &out->runtimeVariables[i], error)) {
      return false;
    }
  }
  out->detachedSession = detachedSession_;
  out->detachedGlobal = detachedGlobal_;
  return true;
}

bool CrossDaysStateStore::Restore(const Snapshot &snapshot,
                                  Kotonoha_KtrfError *error) {
  if (adapter_ == nullptr) {
    return SetError(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                    "KTRF state store is not bound");
  }
  if (snapshot.runtimeVariables.size() !=
      adapter_->router.runtime.variable_count) {
    return SetError(error, KOTONOHA_KTRF_ERROR_FORMAT,
                    "snapshot variable count mismatch");
  }
  for (std::uint32_t i = 0u; i < snapshot.runtimeVariables.size(); ++i) {
    if (!Kotonoha_KtrfRuntimeSetVariable(&adapter_->router.runtime, i,
                                         &snapshot.runtimeVariables[i],
                                         error)) {
      return false;
    }
  }
  detachedSession_ = snapshot.detachedSession;
  detachedGlobal_ = snapshot.detachedGlobal;
  return true;
}

std::map<std::string, std::int64_t>
CrossDaysStateStore::ExportSessionIntegers() const {
  std::map<std::string, std::int64_t> out = detachedSession_;
  if (adapter_ == nullptr)
    return out;
  for (const auto &kv : sessionIndex_) {
    std::int64_t val = 0;
    Kotonoha_KtrfError ignored{};
    if (ReadSessionInt(kv.first, &val, &ignored)) {
      out[kv.first] = val;
    }
  }
  return out;
}

std::map<std::string, std::int64_t>
CrossDaysStateStore::ExportGlobalIntegers() const {
  std::map<std::string, std::int64_t> out = detachedGlobal_;
  if (adapter_ == nullptr)
    return out;
  for (const auto &kv : globalIndex_) {
    std::int64_t val = 0;
    Kotonoha_KtrfError ignored{};
    if (ReadGlobalInt(kv.first, &val, &ignored)) {
      out[kv.first] = val;
    }
  }
  return out;
}

} // namespace CrossDays
