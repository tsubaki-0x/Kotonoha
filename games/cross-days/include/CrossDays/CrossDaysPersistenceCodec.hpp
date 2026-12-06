#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace CrossDays {

// Independent Cross Days binary persistence codecs verified directly against
// REF-EXE-JP-585K (CrossDays.exe):
//  - FlgH (FUN_00433020 / FUN_00431cda): GlobalFlag.DAT and embedded save flags
//  - SLog (FUN_0041bfd0 / FUN_0041aae0): Save/SaveFile00%d.DAT
//  - Config.DAT (FUN_00439540): DFLT + zlib-compressed key-value INI
struct CrossDaysFlgHEntry {
  std::u16string key;
  std::int32_t identifier = -1;
  std::int32_t type = 3; // 3=VT_I4, 4=VT_R4, 8=VT_BSTR, 11=VT_BOOL
  std::int32_t integer = 0;
  std::uint32_t floatBits = 0u;
  std::u16string stringValue;
};

struct CrossDaysFlgH {
  std::vector<CrossDaysFlgHEntry> entries;
};

struct CrossDaysSLogRecord {
  std::int32_t tag = 0; // 1=scene state, 3=checkpoint, 4=choice record
  std::u16string name;
  std::u16string secondary;
  std::uint32_t floatBits = 0u;
  std::int32_t integer = 0;
  CrossDaysFlgH flags;
};

struct CrossDaysSLog {
  std::vector<CrossDaysSLogRecord> records;
};

struct CrossDaysConfigData {
  std::map<std::string, std::string> values;
};

class CrossDaysPersistenceCodec final {
public:
  static constexpr std::size_t kMaxFlgHEntries = 65536u;
  static constexpr std::size_t kMaxSLogRecords = 4096u;
  static constexpr std::size_t kMaxConfigDecodedBytes = 65536u;

  static bool ParseFlgH(const std::vector<std::uint8_t> &bytes,
                        CrossDaysFlgH *out, std::string *error = nullptr);
  static bool SerializeFlgH(const CrossDaysFlgH &node,
                            std::vector<std::uint8_t> *out,
                            std::string *error = nullptr);

  static bool ParseSLog(const std::vector<std::uint8_t> &bytes,
                        CrossDaysSLog *out, std::string *error = nullptr);
  static bool SerializeSLog(const CrossDaysSLog &node,
                            std::vector<std::uint8_t> *out,
                            std::string *error = nullptr);

  static bool ParseConfigDat(const std::vector<std::uint8_t> &bytes,
                             CrossDaysConfigData *out,
                             std::string *error = nullptr);
  static bool SerializeConfigDat(const CrossDaysConfigData &config,
                                 std::vector<std::uint8_t> *out,
                                 std::string *error = nullptr);

  static std::string U16ToUtf8(const std::u16string &value);
  static std::u16string Utf8ToU16(const std::string &value);
};

} // namespace CrossDays
