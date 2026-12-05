#pragma once

#include <Kotonoha/Filesystem/Sources/SDLFileSource.hpp>
#include <Kotonoha/Filesystem/StoragePaths.hpp>
#include <Kotonoha/core/SDL.hpp>
#include <Kotonoha/media/MediaDecoder.hpp>
#include <Kotonoha/routing/SchoolDaysPlatform.hpp>
#if defined(KOTONOHA_SCHOOL_DAYS_EMBEDDED_ASSETS)
#include "SchoolDaysEmbeddedAssets.hpp"
#endif

#include <SDL3/SDL.h>

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <vector>

namespace SchoolDays {

inline Kotonoha::SurfacePtr DecodeIconBytes(const std::vector<Uint8> &bytes) {
  if (bytes.size() < 8)
    return {};
  // Direct PNG or other format supported by MediaDecoder.
  if (bytes[0] == 0x89 && bytes[1] == 'P' && bytes[2] == 'N' &&
      bytes[3] == 'G') {
    return Kotonoha::MediaDecoder::decodePicture(bytes);
  }
  // Windows ICO container: pick the highest-resolution valid PNG or 32bpp DIB.
  if (bytes.size() >= 22 && bytes[0] == 0 && bytes[1] == 0 && bytes[2] == 1 &&
      bytes[3] == 0) {
    const std::uint16_t count =
        static_cast<std::uint16_t>(bytes[4] | (bytes[5] << 8));
    int bestDim = 0;
    std::size_t bestOff = 0, bestLen = 0;
    for (std::uint16_t i = 0; i < count; ++i) {
      const std::size_t entry = 6u + static_cast<std::size_t>(i) * 16u;
      if (entry + 16u > bytes.size())
        break;
      const int w = bytes[entry] == 0 ? 256 : bytes[entry];
      const int h = bytes[entry + 1] == 0 ? 256 : bytes[entry + 1];
      const std::uint32_t len =
          static_cast<std::uint32_t>(bytes[entry + 8]) |
          (static_cast<std::uint32_t>(bytes[entry + 9]) << 8) |
          (static_cast<std::uint32_t>(bytes[entry + 10]) << 16) |
          (static_cast<std::uint32_t>(bytes[entry + 11]) << 24);
      const std::uint32_t off =
          static_cast<std::uint32_t>(bytes[entry + 12]) |
          (static_cast<std::uint32_t>(bytes[entry + 13]) << 8) |
          (static_cast<std::uint32_t>(bytes[entry + 14]) << 16) |
          (static_cast<std::uint32_t>(bytes[entry + 15]) << 24);
      if (off + len > bytes.size() || len < 8)
        continue;
      const int dim = w > h ? w : h;
      if (dim >= bestDim) {
        bestDim = dim;
        bestOff = off;
        bestLen = len;
      }
    }
    if (bestDim > 0) {
      const Uint8 *slice = bytes.data() + bestOff;
      if (slice[0] == 0x89 && slice[1] == 'P' && slice[2] == 'N' &&
          slice[3] == 'G') {
        std::vector<Uint8> png(slice, slice + bestLen);
        return Kotonoha::MediaDecoder::decodePicture(png);
      }
      // 32bpp uncompressed BI_RGB DIB (exact format of retail SchoolDays.ico).
      if (bestLen >= 40) {
        std::uint32_t headerSize = 0, compression = 0;
        std::int32_t width = 0, heightDouble = 0;
        std::uint16_t bpp = 0;
        std::memcpy(&headerSize, slice + 0, 4);
        std::memcpy(&width, slice + 4, 4);
        std::memcpy(&heightDouble, slice + 8, 4);
        std::memcpy(&bpp, slice + 14, 2);
        std::memcpy(&compression, slice + 16, 4);
        const int height = heightDouble > 0 ? heightDouble / 2 : -heightDouble / 2;
        if (headerSize >= 40 && compression == 0 && bpp == 32 && width > 0 &&
            height > 0 && width <= 1024 && height <= 1024) {
          const std::size_t pixelBytes =
              static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
          if (headerSize + pixelBytes <= bestLen) {
            Kotonoha::SurfacePtr surface(
                SDL_CreateSurface(width, height, SDL_PIXELFORMAT_RGBA32));
            if (surface) {
              const Uint8 *src = slice + headerSize;
              auto *dst = static_cast<Uint8 *>(surface->pixels);
              for (int y = 0; y < height; ++y) {
                const int srcRow = heightDouble > 0 ? (height - 1 - y) : y;
                const Uint8 *inRow =
                    src + static_cast<std::size_t>(srcRow) * width * 4u;
                Uint8 *outRow =
                    dst + static_cast<std::size_t>(y) * surface->pitch;
                for (int x = 0; x < width; ++x) {
                  outRow[x * 4 + 0] = inRow[x * 4 + 2]; // R
                  outRow[x * 4 + 1] = inRow[x * 4 + 1]; // G
                  outRow[x * 4 + 2] = inRow[x * 4 + 0]; // B
                  outRow[x * 4 + 3] = inRow[x * 4 + 3]; // A
                }
              }
              return surface;
            }
          }
        }
      }
    }
  }
  return {};
}

inline std::vector<Uint8> ReadIconFile(const std::filesystem::path &path) {
  Kotonoha::Filesystem::SDLFileSource source(path);
  const std::int64_t sz = source.size();
  if (sz <= 0 || sz > static_cast<std::int64_t>(16u << 20))
    return {};
  std::vector<Uint8> buffer(static_cast<std::size_t>(sz));
  if (source.read(buffer.data(), buffer.size()) != sz)
    return {};
  return buffer;
}

inline void ApplyWindowIcon(SDL_Window *window) noexcept {
#if KOTONOHA_SCHOOL_DAYS_LINUX_DESKTOP
  if (!window)
    return;
  try {
    const std::filesystem::path names[] = {
        "SchoolDays.png",
        "SchoolDays.ico",
    };
    for (const auto &name : names) {
      if (const auto path = Kotonoha::FileResolver::findEngineAsset(name)) {
        const auto raw = ReadIconFile(*path);
        if (auto surface = DecodeIconBytes(raw)) {
          (void)SDL_SetWindowIcon(window, surface.get());
          return;
        }
      }
    }
#if defined(KOTONOHA_SCHOOL_DAYS_EMBEDDED_ASSETS)
    for (const char *logical : {"SchoolDays.png", "SchoolDays.ico"}) {
      const auto raw = ReadEmbeddedAsset(logical);
      if (auto surface = DecodeIconBytes(raw)) {
        (void)SDL_SetWindowIcon(window, surface.get());
        return;
      }
    }
#endif
  } catch (...) {
    // Window icon lookup must never block application startup.
  }
#else
  (void)window;
#endif
}

} // namespace SchoolDays
