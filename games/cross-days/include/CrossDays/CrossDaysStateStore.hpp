#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <CrossDays/CrossDaysPersistenceCodec.hpp>

extern "C" {
#include <Kotonoha/routing/KtrfAdapter.h>
}

namespace CrossDays {

// Isolated Cross Days variable store bound to Kotonoha's generic
// Kotonoha_KtrfRuntime via Kotonoha_KtrfAdapter. Keeps session, global, and
// internal variables strictly separated and supports transactional snapshots.
class CrossDaysStateStore final {
public:
  struct Snapshot {
    std::vector<Kotonoha_KtrfRuntimeValue> runtimeVariables;
    std::map<std::string, std::int64_t> detachedSession;
    std::map<std::string, std::int64_t> detachedGlobal;
  };

  bool Bind(Kotonoha_KtrfAdapter *adapter, Kotonoha_KtrfError *error);
  void Unbind();
  bool IsBound() const noexcept { return adapter_ != nullptr; }

  bool HasRuntimeSession(const std::string &symbol) const;
  bool HasRuntimeGlobal(const std::string &symbol) const;

  bool ReadSessionInt(const std::string &symbol, std::int64_t *value,
                      Kotonoha_KtrfError *error) const;
  bool WriteSessionInt(const std::string &symbol, std::int64_t value,
                       Kotonoha_KtrfError *error);
  bool AddSessionInt(const std::string &symbol, std::int64_t delta,
                     Kotonoha_KtrfError *error);

  bool ReadGlobalInt(const std::string &symbol, std::int64_t *value,
                     Kotonoha_KtrfError *error) const;
  bool WriteGlobalInt(const std::string &symbol, std::int64_t value,
                      Kotonoha_KtrfError *error);

  // Applies one retail FlgH entry using its original VARIANT type (I4/R4/
  // BSTR/BOOL), targeting the matching session/global/internal KTRF symbol.
  bool ApplyPersistedFlag(const CrossDaysFlgHEntry &entry,
                          Kotonoha_KtrfError *error);

  bool ReadCoordinate(int *route, int *scene, Kotonoha_KtrfError *error) const;
  bool WriteCoordinate(int route, int scene, Kotonoha_KtrfError *error);

  // Resets all session variables to 0 (mirrors RouteProc host vtable+0x2c).
  bool ClearSessionVariables(Kotonoha_KtrfError *error);

  bool Capture(Snapshot *out, Kotonoha_KtrfError *error) const;
  bool Restore(const Snapshot &snapshot, Kotonoha_KtrfError *error);

  std::map<std::string, std::int64_t> ExportSessionIntegers() const;
  std::map<std::string, std::int64_t> ExportGlobalIntegers() const;

private:
  friend class CrossDaysKtrfSession;
  static bool SetError(Kotonoha_KtrfError *error, Kotonoha_KtrfErrorCode code,
                       const char *message);
  static bool RuntimeValueToInt(const Kotonoha_KtrfRuntimeValue &value,
                                std::int64_t *out, Kotonoha_KtrfError *error);

  bool ReadIndexed(const std::unordered_map<std::string, std::uint32_t> &index,
                   const std::map<std::string, std::int64_t> &detached,
                   const std::string &symbol, std::int64_t *value,
                   Kotonoha_KtrfError *error) const;
  bool WriteIndexed(const std::unordered_map<std::string, std::uint32_t> &index,
                    std::map<std::string, std::int64_t> *detached,
                    const std::string &symbol, std::int64_t value,
                    Kotonoha_KtrfError *error);

  Kotonoha_KtrfAdapter *adapter_ = nullptr;
  std::unordered_map<std::string, std::uint32_t> sessionIndex_;
  std::unordered_map<std::string, std::uint32_t> globalIndex_;
  std::unordered_map<std::string, std::uint32_t> internalIndex_;
  std::map<std::string, std::int64_t> detachedSession_;
  std::map<std::string, std::int64_t> detachedGlobal_;
  std::deque<std::string> persistedStringStorage_;
};

} // namespace CrossDays
