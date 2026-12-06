#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace CrossDays {

enum class CmapParseStatus : std::uint8_t {
  Ok = 0,
  InvalidArgument,
  HeaderTruncated,
  InvalidDimensions,
  ArithmeticOverflow,
  PayloadSizeMismatch
};

struct CmapParseError {
  CmapParseStatus status = CmapParseStatus::Ok;
  std::string message;

  bool Ok() const noexcept { return status == CmapParseStatus::Ok; }
  void Clear() {
    status = CmapParseStatus::Ok;
    message.clear();
  }
  void Set(CmapParseStatus code, std::string text) {
    status = code;
    message = std::move(text);
  }
};

// Safe read-only Cross Days CMAP hitbox parser.
// Binary format: little-endian int32 width, little-endian int32 height,
// followed by width * height uint8 region/hitbox IDs (exact payload match:
// 8 + width * height == size).
class CrossDaysCmap final {
public:
  static constexpr std::size_t kHeaderSize = 8u;
  static constexpr std::int32_t kMaxDimension = 16384;

  bool Parse(const std::uint8_t *bytes, std::size_t size,
             CmapParseError *error = nullptr);

  void Clear();

  bool Valid() const noexcept {
    return width_ > 0 && height_ > 0 && !regions_.empty();
  }
  std::int32_t Width() const noexcept { return width_; }
  std::int32_t Height() const noexcept { return height_; }
  const std::vector<std::uint8_t> &Regions() const noexcept { return regions_; }

  // Returns hitbox ID (0..255) at (x, y), or -1 if out of bounds or empty.
  int HitAt(int x, int y) const noexcept;

  // Returns sorted unique hitbox IDs present in this CMAP.
  std::vector<std::uint8_t> UniqueHitboxIds() const;

  // Returns pixel count matching hitboxId.
  std::size_t CountPixels(std::uint8_t hitboxId) const noexcept;

private:
  std::int32_t width_ = 0;
  std::int32_t height_ = 0;
  std::vector<std::uint8_t> regions_;
};

} // namespace CrossDays
