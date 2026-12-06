#include <CrossDays/CrossDaysPersistenceCodec.hpp>

#include <zlib.h>

#include <cstring>
#include <limits>
#include <sstream>

namespace CrossDays {
namespace {

class ByteReader {
public:
  explicit ByteReader(const std::vector<std::uint8_t> &bytes) : bytes_(bytes) {}

  bool Take(std::size_t count, const std::uint8_t **data, std::string *error) {
    if (data == nullptr || count > bytes_.size() - offset_) {
      if (error != nullptr)
        *error = "truncated Cross Days persistence payload";
      return false;
    }
    *data = bytes_.data() + offset_;
    offset_ += count;
    return true;
  }

  std::size_t Offset() const noexcept { return offset_; }
  std::size_t Size() const noexcept { return bytes_.size(); }

private:
  const std::vector<std::uint8_t> &bytes_;
  std::size_t offset_ = 0u;
};

bool Fail(std::string *error, const char *message) {
  if (error != nullptr)
    *error = message;
  return false;
}

bool ReadVarint(ByteReader *reader, std::int32_t *out, std::string *error) {
  if (reader == nullptr || out == nullptr)
    return Fail(error, "invalid Cross Days varint argument");
  const std::uint8_t *raw = nullptr;
  if (!reader->Take(1u, &raw, error))
    return false;
  std::uint8_t current = raw[0];
  const bool negative = (current & 0x40u) != 0u;
  std::uint32_t value = current & 0x3fu;
  unsigned groups = 1u;
  while ((current & 0x80u) != 0u) {
    if (groups >= 5u)
      return Fail(error, "Cross Days varint exceeds 5-byte canonical limit");
    if (!reader->Take(1u, &raw, error))
      return false;
    current = raw[0];
    value = (value << 7u) | static_cast<std::uint32_t>(current & 0x7fu);
    ++groups;
  }
  if (negative) {
    *out = static_cast<std::int32_t>(~value);
    return true;
  }
  if (value > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())) {
    return Fail(error, "positive Cross Days varint exceeds int32 range");
  }
  *out = static_cast<std::int32_t>(value);
  return true;
}

bool WriteVarint(std::int32_t value, std::vector<std::uint8_t> *out,
                 std::string *error) {
  if (out == nullptr)
    return Fail(error, "Cross Days varint output buffer is null");
  const bool negative = value < 0;
  const std::uint32_t raw = static_cast<std::uint32_t>(value);
  const std::uint32_t mag = negative ? ~raw : raw;
  const std::uint8_t sign = negative ? 0x40u : 0u;

  if (mag < 0x40u) {
    out->push_back(static_cast<std::uint8_t>((mag & 0x3fu) | sign));
  } else if (mag < 0x2000u) {
    out->push_back(static_cast<std::uint8_t>(((mag >> 7u) & 0x3fu) | 0x80u | sign));
    out->push_back(static_cast<std::uint8_t>(mag & 0x7fu));
  } else if (mag < 0x100000u) {
    out->push_back(static_cast<std::uint8_t>(((mag >> 14u) & 0x3fu) | 0x80u | sign));
    out->push_back(static_cast<std::uint8_t>(((mag >> 7u) & 0x7fu) | 0x80u));
    out->push_back(static_cast<std::uint8_t>(mag & 0x7fu));
  } else if (mag < 0x8000000u) {
    out->push_back(static_cast<std::uint8_t>(((mag >> 21u) & 0x3fu) | 0x80u | sign));
    out->push_back(static_cast<std::uint8_t>(((mag >> 14u) & 0x7fu) | 0x80u));
    out->push_back(static_cast<std::uint8_t>(((mag >> 7u) & 0x7fu) | 0x80u));
    out->push_back(static_cast<std::uint8_t>(mag & 0x7fu));
  } else {
    out->push_back(static_cast<std::uint8_t>(((mag >> 28u) & 0x3fu) | 0x80u | sign));
    out->push_back(static_cast<std::uint8_t>(((mag >> 21u) & 0x7fu) | 0x80u));
    out->push_back(static_cast<std::uint8_t>(((mag >> 14u) & 0x7fu) | 0x80u));
    out->push_back(static_cast<std::uint8_t>(((mag >> 7u) & 0x7fu) | 0x80u));
    out->push_back(static_cast<std::uint8_t>(mag & 0x7fu));
  }
  return true;
}

bool ReadU32LE(ByteReader *reader, std::uint32_t *out, std::string *error) {
  const std::uint8_t *raw = nullptr;
  if (reader == nullptr || out == nullptr || !reader->Take(4u, &raw, error))
    return false;
  *out = static_cast<std::uint32_t>(raw[0]) |
         (static_cast<std::uint32_t>(raw[1]) << 8u) |
         (static_cast<std::uint32_t>(raw[2]) << 16u) |
         (static_cast<std::uint32_t>(raw[3]) << 24u);
  return true;
}

void WriteU32LE(std::uint32_t value, std::vector<std::uint8_t> *out) {
  out->push_back(static_cast<std::uint8_t>(value & 0xffu));
  out->push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
  out->push_back(static_cast<std::uint8_t>((value >> 16u) & 0xffu));
  out->push_back(static_cast<std::uint8_t>((value >> 24u) & 0xffu));
}

bool ReadXorString(ByteReader *reader, std::size_t capacity,
                   std::u16string *out, std::string *error) {
  if (reader == nullptr || out == nullptr)
    return Fail(error, "invalid Cross Days XOR string argument");
  std::int32_t length = 0;
  if (!ReadVarint(reader, &length, error))
    return false;
  if (length < 0 || static_cast<std::size_t>(length) >= capacity)
    return Fail(error, "Cross Days XOR string length exceeds capacity");
  const std::size_t units = static_cast<std::size_t>(length);
  const std::uint8_t *raw = nullptr;
  if (!reader->Take(units * 2u, &raw, error))
    return false;
  out->clear();
  out->reserve(units);
  for (std::size_t i = 0u; i < units; ++i) {
    const std::uint16_t encoded =
        static_cast<std::uint16_t>(raw[i * 2u]) |
        static_cast<std::uint16_t>(raw[i * 2u + 1u] << 8u);
    out->push_back(static_cast<char16_t>(encoded ^ static_cast<std::uint16_t>(i)));
  }
  return true;
}

bool WriteXorString(const std::u16string &value, std::size_t capacity,
                    std::vector<std::uint8_t> *out, std::string *error) {
  if (out == nullptr)
    return Fail(error, "Cross Days XOR string output buffer is null");
  if (value.size() >= capacity ||
      value.size() > static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max())) {
    return Fail(error, "Cross Days XOR string exceeds writer capacity");
  }
  if (!WriteVarint(static_cast<std::int32_t>(value.size()), out, error))
    return false;
  for (std::size_t i = 0u; i < value.size(); ++i) {
    const std::uint16_t encoded =
        static_cast<std::uint16_t>(value[i]) ^ static_cast<std::uint16_t>(i);
    out->push_back(static_cast<std::uint8_t>(encoded & 0xffu));
    out->push_back(static_cast<std::uint8_t>((encoded >> 8u) & 0xffu));
  }
  return true;
}

bool ReadMagic(ByteReader *reader, const char expected[5], std::string *error) {
  const std::uint8_t *raw = nullptr;
  if (!reader->Take(4u, &raw, error))
    return false;
  if (std::memcmp(raw, expected, 4u) != 0)
    return Fail(error, "Cross Days persistence magic mismatch");
  return true;
}

bool ParseFlgHNode(ByteReader *reader, CrossDaysFlgH *out, std::string *error) {
  if (!ReadMagic(reader, "FlgH", error))
    return false;
  std::int32_t count = 0;
  if (!ReadVarint(reader, &count, error))
    return false;
  if (count < 0 ||
      static_cast<std::size_t>(count) > CrossDaysPersistenceCodec::kMaxFlgHEntries) {
    return Fail(error, "Cross Days FlgH entry count out of safe bounds");
  }
  out->entries.clear();
  out->entries.reserve(static_cast<std::size_t>(count));
  for (std::int32_t i = 0; i < count; ++i) {
    CrossDaysFlgHEntry entry;
    if (!ReadXorString(reader, 0x400u, &entry.key, error) ||
        !ReadVarint(reader, &entry.identifier, error) ||
        !ReadVarint(reader, &entry.type, error)) {
      return false;
    }
    switch (entry.type) {
    case 3:
    case 11:
      if (!ReadVarint(reader, &entry.integer, error))
        return false;
      break;
    case 4:
      if (!ReadU32LE(reader, &entry.floatBits, error))
        return false;
      break;
    case 8:
      if (!ReadXorString(reader, 0x400u, &entry.stringValue, error))
        return false;
      break;
    default:
      return Fail(error, "unsupported Cross Days FlgH value type");
    }
    out->entries.push_back(std::move(entry));
  }
  return true;
}

bool SerializeFlgHNode(const CrossDaysFlgH &node,
                       std::vector<std::uint8_t> *out, std::string *error) {
  if (node.entries.size() > CrossDaysPersistenceCodec::kMaxFlgHEntries)
    return Fail(error, "Cross Days FlgH entry count exceeds writer limit");
  out->insert(out->end(), {'F', 'l', 'g', 'H'});
  if (!WriteVarint(static_cast<std::int32_t>(node.entries.size()), out, error))
    return false;
  for (const auto &entry : node.entries) {
    const std::int32_t vt =
        (entry.type == 3 || entry.type == 4 || entry.type == 8 ||
         entry.type == 11)
            ? entry.type
            : 3;
    if (!WriteXorString(entry.key, 0x400u, out, error) ||
        !WriteVarint(entry.identifier, out, error) ||
        !WriteVarint(vt, out, error)) {
      return false;
    }
    switch (vt) {
    case 3:
      if (!WriteVarint(entry.integer, out, error))
        return false;
      break;
    case 11: {
      const std::int32_t promoted =
          static_cast<std::int32_t>(static_cast<std::int16_t>(entry.integer));
      if (!WriteVarint(promoted, out, error))
        return false;
      break;
    }
    case 4:
      WriteU32LE(entry.floatBits, out);
      break;
    case 8:
      if (!WriteXorString(entry.stringValue, 0x400u, out, error))
        return false;
      break;
    }
  }
  return true;
}

} // namespace

bool CrossDaysPersistenceCodec::ParseFlgH(const std::vector<std::uint8_t> &bytes,
                                          CrossDaysFlgH *out,
                                          std::string *error) {
  if (error != nullptr)
    error->clear();
  if (out == nullptr)
    return Fail(error, "FlgH output pointer is null");
  ByteReader reader(bytes);
  CrossDaysFlgH parsed;
  if (!ParseFlgHNode(&reader, &parsed, error))
    return false;
  if (reader.Offset() != reader.Size())
    return Fail(error, "trailing bytes after Cross Days FlgH payload");
  *out = std::move(parsed);
  return true;
}

bool CrossDaysPersistenceCodec::SerializeFlgH(const CrossDaysFlgH &node,
                                              std::vector<std::uint8_t> *out,
                                              std::string *error) {
  if (error != nullptr)
    error->clear();
  if (out == nullptr)
    return Fail(error, "FlgH output buffer is null");
  std::vector<std::uint8_t> encoded;
  if (!SerializeFlgHNode(node, &encoded, error))
    return false;
  *out = std::move(encoded);
  return true;
}

bool CrossDaysPersistenceCodec::ParseSLog(const std::vector<std::uint8_t> &bytes,
                                          CrossDaysSLog *out,
                                          std::string *error) {
  if (error != nullptr)
    error->clear();
  if (out == nullptr)
    return Fail(error, "SLog output pointer is null");
  ByteReader reader(bytes);
  if (!ReadMagic(&reader, "SLog", error))
    return false;
  CrossDaysSLog parsed;
  while (true) {
    std::int32_t tag = 0;
    if (!ReadVarint(&reader, &tag, error))
      return false;
    if (tag == 0)
      break;
    if (parsed.records.size() >= kMaxSLogRecords)
      return Fail(error, "Cross Days SLog record count exceeds safe limit");
    CrossDaysSLogRecord rec;
    rec.tag = tag;
    switch (tag) {
    case 1:
      if (!ReadXorString(&reader, 0x400u, &rec.name, error) ||
          !ReadU32LE(&reader, &rec.floatBits, error) ||
          !ParseFlgHNode(&reader, &rec.flags, error)) {
        return false;
      }
      break;
    case 3:
      if (!ReadXorString(&reader, 0x400u, &rec.name, error) ||
          !ReadXorString(&reader, 0x40u, &rec.secondary, error) ||
          !ReadVarint(&reader, &rec.integer, error) ||
          !ParseFlgHNode(&reader, &rec.flags, error)) {
        return false;
      }
      break;
    case 4:
      if (!ReadXorString(&reader, 0x400u, &rec.name, error) ||
          !ReadVarint(&reader, &rec.integer, error)) {
        return false;
      }
      break;
    default:
      return Fail(error, "undefined Cross Days SLog record tag");
    }
    parsed.records.push_back(std::move(rec));
  }
  if (reader.Offset() != reader.Size())
    return Fail(error, "trailing bytes after Cross Days SLog terminator");
  *out = std::move(parsed);
  return true;
}

bool CrossDaysPersistenceCodec::SerializeSLog(const CrossDaysSLog &node,
                                              std::vector<std::uint8_t> *out,
                                              std::string *error) {
  if (error != nullptr)
    error->clear();
  if (out == nullptr)
    return Fail(error, "SLog output buffer is null");
  std::vector<std::uint8_t> encoded{'S', 'L', 'o', 'g'};
  for (const auto &rec : node.records) {
    if (!WriteVarint(rec.tag, &encoded, error))
      return false;
    switch (rec.tag) {
    case 1:
      if (!WriteXorString(rec.name, 0x400u, &encoded, error))
        return false;
      WriteU32LE(rec.floatBits, &encoded);
      if (!SerializeFlgHNode(rec.flags, &encoded, error))
        return false;
      break;
    case 3:
      if (!WriteXorString(rec.name, 0x400u, &encoded, error) ||
          !WriteXorString(rec.secondary, 0x40u, &encoded, error) ||
          !WriteVarint(rec.integer, &encoded, error) ||
          !SerializeFlgHNode(rec.flags, &encoded, error)) {
        return false;
      }
      break;
    case 4:
      if (!WriteXorString(rec.name, 0x400u, &encoded, error) ||
          !WriteVarint(rec.integer, &encoded, error)) {
        return false;
      }
      break;
    default:
      return Fail(error, "undefined Cross Days SLog record tag");
    }
  }
  if (!WriteVarint(0, &encoded, error))
    return false;
  *out = std::move(encoded);
  return true;
}

bool CrossDaysPersistenceCodec::ParseConfigDat(
    const std::vector<std::uint8_t> &bytes, CrossDaysConfigData *out,
    std::string *error) {
  if (error != nullptr)
    error->clear();
  if (out == nullptr)
    return Fail(error, "Config.DAT output pointer is null");
  if (bytes.size() < 6u)
    return Fail(error, "Cross Days Config.DAT too small");

  std::string decoded;
  if (std::memcmp(bytes.data(), "DFLT", 4u) == 0) {
    z_stream zs{};
    if (inflateInit(&zs) != Z_OK)
      return Fail(error, "failed to initialize zlib inflate for Config.DAT");
    zs.next_in = const_cast<Bytef *>(bytes.data() + 4u);
    zs.avail_in = static_cast<uInt>(bytes.size() - 4u);

    char chunk[1024];
    int rc = Z_OK;
    while (rc != Z_STREAM_END) {
      zs.next_out = reinterpret_cast<Bytef *>(chunk);
      zs.avail_out = sizeof(chunk);
      rc = inflate(&zs, Z_NO_FLUSH);
      if (rc != Z_OK && rc != Z_STREAM_END) {
        inflateEnd(&zs);
        return Fail(error, "corrupt zlib payload in Cross Days Config.DAT");
      }
      const std::size_t produced = sizeof(chunk) - zs.avail_out;
      if (decoded.size() + produced > kMaxConfigDecodedBytes) {
        inflateEnd(&zs);
        return Fail(error, "Cross Days Config.DAT decoded size exceeds limit");
      }
      decoded.append(chunk, produced);
    }
    const bool hasTrailing = zs.avail_in != 0u;
    inflateEnd(&zs);
    if (hasTrailing)
      return Fail(error, "trailing bytes after Config.DAT zlib stream");
  } else {
    // Exact CrossDays.exe FUN_00439540 fallback: when magic != "DFLT", retail
    // accepts uncompressed plain-text Config.DAT starting with "< Config.dat >".
    if (bytes.size() > kMaxConfigDecodedBytes)
      return Fail(error, "Cross Days plain-text Config.DAT exceeds limit");
    decoded.assign(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    if (decoded.find("< Config.dat >") == std::string::npos)
      return Fail(error, "Cross Days Config.DAT missing DFLT magic");
  }

  if (decoded.find("< Config.dat >") == std::string::npos)
    return Fail(error, "Cross Days Config.DAT missing '< Config.dat >' header");

  CrossDaysConfigData parsed;
  std::istringstream iss(decoded);
  std::string line;
  while (std::getline(iss, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    const auto lb = line.find('[');
    const auto rb = line.find("]=\"");
    if (lb == 0u && rb != std::string::npos) {
      const auto qEnd = line.find('"', rb + 3u);
      if (qEnd != std::string::npos) {
        const std::string key = line.substr(1u, rb - 1u);
        const std::string val = line.substr(rb + 3u, qEnd - (rb + 3u));
        if (!key.empty()) {
          parsed.values[key] = val;
        }
      }
    }
  }
  *out = std::move(parsed);
  return true;
}

bool CrossDaysPersistenceCodec::SerializeConfigDat(
    const CrossDaysConfigData &config, std::vector<std::uint8_t> *out,
    std::string *error) {
  if (error != nullptr)
    error->clear();
  if (out == nullptr)
    return Fail(error, "Config.DAT output buffer is null");

  std::string text = "< Config.dat >\n";
  for (const auto &kv : config.values) {
    text += "[" + kv.first + "]=\"" + kv.second + "\"\n";
  }

  uLongf compBound = compressBound(static_cast<uLong>(text.size()));
  std::vector<std::uint8_t> encoded(4u + compBound);
  std::memcpy(encoded.data(), "DFLT", 4u);
  if (compress2(encoded.data() + 4u, &compBound,
                reinterpret_cast<const Bytef *>(text.data()),
                static_cast<uLong>(text.size()), Z_DEFAULT_COMPRESSION) != Z_OK) {
    return Fail(error, "zlib compress failed for Cross Days Config.DAT");
  }
  encoded.resize(4u + compBound);
  *out = std::move(encoded);
  return true;
}

std::string CrossDaysPersistenceCodec::U16ToUtf8(const std::u16string &value) {
  std::string out;
  out.reserve(value.size());
  for (char16_t ch : value) {
    const std::uint32_t cp = static_cast<std::uint32_t>(ch);
    if (cp <= 0x7fu) {
      out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7ffu) {
      out.push_back(static_cast<char>(0xc0u | (cp >> 6u)));
      out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
    } else {
      out.push_back(static_cast<char>(0xe0u | (cp >> 12u)));
      out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3fu)));
      out.push_back(static_cast<char>(0x80u | (cp & 0x3fu)));
    }
  }
  return out;
}

std::u16string CrossDaysPersistenceCodec::Utf8ToU16(const std::string &value) {
  std::u16string out;
  out.reserve(value.size());
  std::size_t i = 0u;
  while (i < value.size()) {
    const std::uint8_t b = static_cast<std::uint8_t>(value[i]);
    if (b < 0x80u) {
      out.push_back(static_cast<char16_t>(b));
      ++i;
    } else if ((b & 0xe0u) == 0xc0u && i + 1u < value.size()) {
      const char16_t cp = static_cast<char16_t>(
          ((b & 0x1fu) << 6u) | (static_cast<std::uint8_t>(value[i + 1u]) & 0x3fu));
      out.push_back(cp);
      i += 2u;
    } else if ((b & 0xf0u) == 0xe0u && i + 2u < value.size()) {
      const char16_t cp = static_cast<char16_t>(
          ((b & 0x0fu) << 12u) |
          ((static_cast<std::uint8_t>(value[i + 1u]) & 0x3fu) << 6u) |
          (static_cast<std::uint8_t>(value[i + 2u]) & 0x3fu));
      out.push_back(cp);
      i += 3u;
    } else {
      out.push_back(u'?');
      ++i;
    }
  }
  return out;
}

} // namespace CrossDays
