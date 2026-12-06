#include <CrossDays/CrossDaysCmap.hpp>

#include <array>
#include <limits>

namespace CrossDays {
namespace {

std::int32_t ReadLeI32(const std::uint8_t *bytes) noexcept {
  const std::uint32_t raw = static_cast<std::uint32_t>(bytes[0]) |
                            (static_cast<std::uint32_t>(bytes[1]) << 8u) |
                            (static_cast<std::uint32_t>(bytes[2]) << 16u) |
                            (static_cast<std::uint32_t>(bytes[3]) << 24u);
  if (raw <= static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()))
    return static_cast<std::int32_t>(raw);
  return -1 - static_cast<std::int32_t>(
                  std::numeric_limits<std::uint32_t>::max() - raw);
}

} // namespace

void CrossDaysCmap::Clear() {
  width_ = 0;
  height_ = 0;
  regions_.clear();
}

bool CrossDaysCmap::Parse(const std::uint8_t *bytes, std::size_t size,
                          CmapParseError *error) {
  if (error != nullptr)
    error->Clear();
  Clear();

  if (bytes == nullptr && size > 0u) {
    if (error != nullptr)
      error->Set(CmapParseStatus::InvalidArgument,
                 "CrossDaysCmap::Parse received null pointer");
    return false;
  }
  if (size < kHeaderSize) {
    if (error != nullptr)
      error->Set(CmapParseStatus::HeaderTruncated,
                 "CMAP buffer shorter than 8-byte dimension header");
    return false;
  }

  const std::int32_t width = ReadLeI32(bytes);
  const std::int32_t height = ReadLeI32(bytes + 4u);
  if (width <= 0 || height <= 0 || width > kMaxDimension ||
      height > kMaxDimension) {
    if (error != nullptr)
      error->Set(CmapParseStatus::InvalidDimensions,
                 "CMAP dimensions out of valid range: " +
                     std::to_string(width) + "x" + std::to_string(height));
    return false;
  }

  const std::size_t w = static_cast<std::size_t>(width);
  const std::size_t h = static_cast<std::size_t>(height);
  if (w > std::numeric_limits<std::size_t>::max() / h) {
    if (error != nullptr)
      error->Set(CmapParseStatus::ArithmeticOverflow,
                 "CMAP width * height overflows size_t");
    return false;
  }
  const std::size_t pixelCount = w * h;
  if (pixelCount > std::numeric_limits<std::size_t>::max() - kHeaderSize) {
    if (error != nullptr)
      error->Set(CmapParseStatus::ArithmeticOverflow,
                 "CMAP total byte size overflows size_t");
    return false;
  }

  const std::size_t expectedSize = kHeaderSize + pixelCount;
  if (size != expectedSize) {
    if (error != nullptr)
      error->Set(CmapParseStatus::PayloadSizeMismatch,
                 "CMAP payload size mismatch: expected " +
                     std::to_string(expectedSize) + " bytes, got " +
                     std::to_string(size));
    return false;
  }

  regions_.assign(bytes + kHeaderSize, bytes + size);
  width_ = width;
  height_ = height;
  return true;
}

int CrossDaysCmap::HitAt(int x, int y) const noexcept {
  if (!Valid() || x < 0 || y < 0 || x >= width_ || y >= height_)
    return -1;
  const std::size_t index =
      static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) +
      static_cast<std::size_t>(x);
  return static_cast<int>(regions_[index]);
}

std::vector<std::uint8_t> CrossDaysCmap::UniqueHitboxIds() const {
  std::array<bool, 256> seen{};
  for (std::uint8_t v : regions_)
    seen[v] = true;
  std::vector<std::uint8_t> out;
  for (std::size_t i = 0u; i < seen.size(); ++i) {
    if (seen[i])
      out.push_back(static_cast<std::uint8_t>(i));
  }
  return out;
}

std::size_t CrossDaysCmap::CountPixels(std::uint8_t hitboxId) const noexcept {
  std::size_t count = 0u;
  for (std::uint8_t v : regions_) {
    if (v == hitboxId)
      ++count;
  }
  return count;
}

} // namespace CrossDays
