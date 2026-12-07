#include "SchoolDaysEmbeddedAssets.hpp"

#include <SDL3/SDL.h>
#include <zlib.h>

#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <mutex>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#if defined(KOTONOHA_SCHOOL_DAYS_EMBEDDED_ASSETS)
#include "SchoolDaysEmbeddedAssets.generated.hpp"
#endif

#if defined(__linux__) && !defined(__ANDROID__)
#include <unistd.h>
#define KOTONOHA_BINARY_ASSET_PACK_SUPPORTED 1
#elif defined(__APPLE__)
#include <TargetConditionals.h>
#if !TARGET_OS_IPHONE
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#define KOTONOHA_BINARY_ASSET_PACK_SUPPORTED 1
#endif
#endif

namespace SchoolDays {
namespace {
namespace fs = std::filesystem;

std::mutex &overlayRootMutex() {
  static std::mutex mutex;
  return mutex;
}

fs::path &activeOverlayRootStorage() {
  static fs::path root;
  return root;
}

#if defined(KOTONOHA_SCHOOL_DAYS_EMBEDDED_ASSETS) ||                           \
    defined(KOTONOHA_BINARY_ASSET_PACK_SUPPORTED)
void setActiveOverlayRoot(const fs::path &root) {
  std::lock_guard<std::mutex> lock(overlayRootMutex());
  activeOverlayRootStorage() = root;
}

fs::path privateSession() {
  // SDL chooses the platform's application-private writable location. Use a
  // separate identity, never the game save/Documents directory or install.
  char *raw = SDL_GetPrefPath("Kotonoha", "school-days-embedded-assets");
  if (!raw)
    throw std::runtime_error("Cannot locate private embedded asset storage");
#if defined(_WIN32)
  const fs::path parent = fs::u8path(raw);
#else
  const fs::path parent(raw);
#endif
  SDL_free(raw);
  const auto canonicalParent = fs::canonical(parent);
  std::random_device entropy;
  for (int attempt = 0; attempt < 32; ++attempt) {
    const auto token = std::to_string(SDL_GetPerformanceCounter()) + "-" +
                       std::to_string(entropy()) + "-" +
                       std::to_string(entropy());
    const auto session = canonicalParent / ("session-" + token);
    std::error_code error;
    if (fs::create_directory(session, error)) {
#ifndef _WIN32
      fs::permissions(session, fs::perms::owner_all, fs::perm_options::replace,
                      error);
      if (error) {
        std::error_code ignored;
        fs::remove(session, ignored);
        throw fs::filesystem_error("Cannot protect private asset session",
                                   session, error);
      }
#endif
      return session;
    }
    if (error)
      throw fs::filesystem_error("Cannot create private asset session", session,
                                 error);
  }
  throw std::runtime_error("Cannot allocate private embedded asset session");
}

fs::path validatedRelative(const std::string &name) {
  if (name.empty() || name.find_first_of("\\:") != std::string::npos)
    throw std::runtime_error("Invalid embedded asset path");
  const fs::path relative(name);
  if (relative.is_absolute() || relative.has_root_path())
    throw std::runtime_error("Absolute embedded asset path");
  for (const auto &part : relative)
    if (part.empty() || part == "." || part == "..")
      throw std::runtime_error("Unsafe embedded asset path");
  return relative;
}

std::vector<unsigned char> decompressBytes(const unsigned char *data,
                                           std::size_t compressedSize,
                                           std::size_t rawSize,
                                           const std::string &logical) {
  if (rawSize == 0 || rawSize > (256u << 20) ||
      compressedSize > (std::numeric_limits<uLong>::max)())
    throw std::runtime_error("Invalid embedded asset record");
  std::vector<unsigned char> bytes(rawSize);
  uLongf size = static_cast<uLongf>(bytes.size());
  if (uncompress(bytes.data(), &size, data,
                 static_cast<uLong>(compressedSize)) != Z_OK ||
      size != bytes.size())
    throw std::runtime_error("Cannot decompress embedded asset: " + logical);
  return bytes;
}

#if !defined(KOTONOHA_SCHOOL_DAYS_EMBEDDED_ASSETS) &&                          \
    defined(KOTONOHA_BINARY_ASSET_PACK_SUPPORTED)

constexpr char kPackMagic[16] = {'K', 'T', 'N', 'H', '_', 'A', 'S', 'S',
                                 'E', 'T', 'S', '_', 'V', '1', '\0', '\0'};
constexpr std::size_t kTrailerSize = 36; // 4+4+8+4+16

struct BinaryPackEntry {
  std::string logical;
  std::uint64_t rawSize = 0;
  std::vector<unsigned char> compressed;
};

std::uint32_t readU32LE(const unsigned char *p) {
  return static_cast<std::uint32_t>(p[0]) |
         (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) |
         (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint64_t readU64LE(const unsigned char *p) {
  return static_cast<std::uint64_t>(readU32LE(p)) |
         (static_cast<std::uint64_t>(readU32LE(p + 4)) << 32);
}

fs::path currentExecutablePath() {
#if defined(__linux__) && !defined(__ANDROID__)
  std::error_code ec;
  const auto exe = fs::read_symlink("/proc/self/exe", ec);
  return ec ? fs::path{} : exe;
#elif defined(__APPLE__) && (!defined(TARGET_OS_IPHONE) || !TARGET_OS_IPHONE)
  uint32_t size = 0;
  (void)_NSGetExecutablePath(nullptr, &size);
  if (size == 0)
    return {};
  std::vector<char> buf(size);
  if (_NSGetExecutablePath(buf.data(), &size) != 0)
    return {};
  std::error_code ec;
  const auto resolved = fs::canonical(fs::path(buf.data()), ec);
  return ec ? fs::path(buf.data()) : resolved;
#else
  return {};
#endif
}

std::vector<std::uint64_t> candidatePackEndOffsets(std::ifstream &stream,
                                                   std::uint64_t fileSize) {
  std::vector<std::uint64_t> candidates;
  if (fileSize >= kTrailerSize)
    candidates.push_back(fileSize);
#if defined(__APPLE__) && (!defined(TARGET_OS_IPHONE) || !TARGET_OS_IPHONE)
  // On signed macOS Mach-O 64-bit binaries, the embedded pack sits inside
  // __LINKEDIT immediately before LC_CODE_SIGNATURE so Apple codesign seals it.
  if (fileSize >= sizeof(mach_header_64)) {
    stream.seekg(0, std::ios::beg);
    mach_header_64 hdr{};
    if (stream.read(reinterpret_cast<char *>(&hdr), sizeof(hdr)) &&
        hdr.magic == MH_MAGIC_64 && hdr.ncmds <= 4096) {
      std::uint64_t offset = sizeof(mach_header_64);
      for (uint32_t i = 0; i < hdr.ncmds; ++i) {
        if (offset + sizeof(load_command) > fileSize)
          break;
        stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
        load_command lc{};
        if (!stream.read(reinterpret_cast<char *>(&lc), sizeof(lc)) ||
            lc.cmdsize < sizeof(load_command) || offset + lc.cmdsize > fileSize)
          break;
        if (lc.cmd == LC_CODE_SIGNATURE &&
            lc.cmdsize >= sizeof(linkedit_data_command)) {
          stream.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
          linkedit_data_command sig{};
          if (stream.read(reinterpret_cast<char *>(&sig), sizeof(sig)) &&
              sig.dataoff >= kTrailerSize && sig.dataoff <= fileSize) {
            candidates.insert(candidates.begin(),
                              static_cast<std::uint64_t>(sig.dataoff));
          }
          break;
        }
        offset += lc.cmdsize;
      }
    }
    stream.clear();
  }
#else
  (void)stream;
#endif
  return candidates;
}

bool loadBinaryAssetPack(std::vector<BinaryPackEntry> &entries) {
  entries.clear();
  const auto exe = currentExecutablePath();
  if (exe.empty())
    return false;
  std::ifstream stream(exe, std::ios::binary | std::ios::ate);
  if (!stream)
    return false;
  const std::streamoff rawEnd = stream.tellg();
  if (rawEnd < static_cast<std::streamoff>(kTrailerSize))
    return false;
  const auto fileSize = static_cast<std::uint64_t>(rawEnd);

  for (const std::uint64_t endOffset : candidatePackEndOffsets(stream, fileSize)) {
    if (endOffset < kTrailerSize)
      continue;
    unsigned char trailer[kTrailerSize]{};
    stream.seekg(static_cast<std::streamoff>(endOffset - kTrailerSize),
                 std::ios::beg);
    if (!stream.read(reinterpret_cast<char *>(trailer), kTrailerSize))
      continue;
    if (std::memcmp(trailer + 20, kPackMagic, sizeof(kPackMagic)) != 0)
      continue;

    const std::uint32_t entryCount = readU32LE(trailer + 0);
    const std::uint32_t expectedPayloadCrc = readU32LE(trailer + 4);
    const std::uint64_t payloadBytes = readU64LE(trailer + 8);
    const std::uint32_t expectedHeaderCrc = readU32LE(trailer + 16);
    const std::uint32_t actualHeaderCrc =
        static_cast<std::uint32_t>(crc32(0L, trailer, 16));
    if (actualHeaderCrc != expectedHeaderCrc)
      throw std::runtime_error("Corrupt embedded asset pack trailer checksum");
    if (entryCount == 0 || entryCount > 4096 || payloadBytes == 0 ||
        payloadBytes > (512ull << 20) ||
        payloadBytes > endOffset - kTrailerSize)
      throw std::runtime_error("Corrupt embedded asset pack bounds");

    std::vector<unsigned char> payload(static_cast<std::size_t>(payloadBytes));
    stream.seekg(
        static_cast<std::streamoff>(endOffset - kTrailerSize - payloadBytes),
        std::ios::beg);
    if (!stream.read(reinterpret_cast<char *>(payload.data()),
                     static_cast<std::streamsize>(payload.size())))
      throw std::runtime_error("Cannot read embedded asset pack payload");

    const std::uint32_t actualPayloadCrc = static_cast<std::uint32_t>(
        crc32(0L, payload.data(), static_cast<uInt>(payload.size())));
    if (actualPayloadCrc != expectedPayloadCrc)
      throw std::runtime_error("Corrupt embedded asset pack payload checksum");

    std::size_t cursor = 0;
    entries.reserve(entryCount);
    for (std::uint32_t i = 0; i < entryCount; ++i) {
      if (cursor + 20 > payload.size())
        throw std::runtime_error("Truncated embedded asset pack entry header");
      const std::uint32_t pathLen = readU32LE(payload.data() + cursor);
      const std::uint64_t rawSize = readU64LE(payload.data() + cursor + 4);
      const std::uint64_t compSize = readU64LE(payload.data() + cursor + 12);
      cursor += 20;
      if (pathLen == 0 || pathLen > 512 || compSize > payload.size() - cursor ||
          pathLen > payload.size() - cursor - compSize)
        throw std::runtime_error("Corrupt embedded asset pack entry bounds");
      BinaryPackEntry entry;
      entry.logical.assign(
          reinterpret_cast<const char *>(payload.data() + cursor), pathLen);
      cursor += pathLen;
      entry.rawSize = rawSize;
      entry.compressed.assign(payload.data() + cursor,
                              payload.data() + cursor + compSize);
      cursor += static_cast<std::size_t>(compSize);
      entries.push_back(std::move(entry));
    }
    if (cursor != payload.size())
      throw std::runtime_error("Trailing bytes in embedded asset pack payload");
    return true;
  }
  return false;
}
#endif
#endif // KOTONOHA_SCHOOL_DAYS_EMBEDDED_ASSETS || KOTONOHA_BINARY_ASSET_PACK_SUPPORTED

} // namespace

std::filesystem::path EmbeddedOverlayRoot() {
  std::lock_guard<std::mutex> lock(overlayRootMutex());
  return activeOverlayRootStorage();
}

std::vector<unsigned char> ReadEmbeddedAsset(std::string_view logical) {
#if defined(KOTONOHA_SCHOOL_DAYS_EMBEDDED_ASSETS)
  for (const auto &resource : Kotonoha::EmbeddedAssetsData::resources)
    if (logical == resource.logical)
      return decompressBytes(resource.data, resource.compressedSize,
                             resource.size, resource.logical);
  return {};
#elif defined(KOTONOHA_BINARY_ASSET_PACK_SUPPORTED)
  std::vector<BinaryPackEntry> entries;
  if (!loadBinaryAssetPack(entries))
    return {};
  for (const auto &entry : entries) {
    if (logical == entry.logical) {
      return decompressBytes(entry.compressed.data(), entry.compressed.size(),
                             static_cast<std::size_t>(entry.rawSize),
                             entry.logical);
    }
  }
  return {};
#else
  (void)logical;
  return {};
#endif
}

EmbeddedAssets::EmbeddedAssets() {
#if defined(KOTONOHA_SCHOOL_DAYS_EMBEDDED_ASSETS)
  session_ = privateSession();
  try {
    const auto root = session_ / "assets";
    std::filesystem::create_directory(root);
    std::set<std::filesystem::path> written;
    for (const auto &resource : Kotonoha::EmbeddedAssetsData::resources) {
      const auto relative = validatedRelative(resource.logical);
      if (!written.insert(relative).second)
        throw std::runtime_error("Invalid embedded asset record");
      const auto bytes = decompressBytes(resource.data, resource.compressedSize,
                                         resource.size, resource.logical);
      const auto destination = root / relative;
      std::filesystem::create_directories(destination.parent_path());
      // The directory was exclusively created by this process. No preexisting
      // files are replaced. All callers see only a fully populated root.
      std::ofstream output(destination, std::ios::binary);
      output.write(reinterpret_cast<const char *>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
      output.close();
      if (!output)
        throw std::runtime_error("Cannot materialize embedded asset: " +
                                 relative.generic_string());
    }
    registration_ = std::make_unique<Kotonoha::ScopedEngineAssetRoot>(root);
  } catch (...) {
    std::error_code ignored;
    std::filesystem::remove_all(session_, ignored);
    throw;
  }
#elif defined(KOTONOHA_BINARY_ASSET_PACK_SUPPORTED)
  std::vector<BinaryPackEntry> entries;
  if (!loadBinaryAssetPack(entries))
    return;
  session_ = privateSession();
  try {
    const auto assetsRoot = session_ / "assets";
    const auto overlayRoot = session_ / "overlay";
    std::filesystem::create_directory(assetsRoot);
    std::set<std::string> written;
    bool hasOverlay = false;
    for (const auto &entry : entries) {
      if (!written.insert(entry.logical).second)
        throw std::runtime_error("Duplicate embedded asset record");
      const auto bytes = decompressBytes(
          entry.compressed.data(), entry.compressed.size(),
          static_cast<std::size_t>(entry.rawSize), entry.logical);
      fs::path destination;
      constexpr std::string_view kOverlayPrefix = "overlay/";
      if (entry.logical.size() > kOverlayPrefix.size() &&
          entry.logical.compare(0, kOverlayPrefix.size(), kOverlayPrefix) == 0) {
        const auto relative =
            validatedRelative(entry.logical.substr(kOverlayPrefix.size()));
        destination = overlayRoot / relative;
        hasOverlay = true;
      } else {
        const auto relative = validatedRelative(entry.logical);
        destination = assetsRoot / relative;
      }
      std::filesystem::create_directories(destination.parent_path());
      std::ofstream output(destination, std::ios::binary);
      output.write(reinterpret_cast<const char *>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
      output.close();
      if (!output)
        throw std::runtime_error("Cannot materialize embedded asset: " +
                                 entry.logical);
    }
    registration_ =
        std::make_unique<Kotonoha::ScopedEngineAssetRoot>(assetsRoot);
    if (hasOverlay) {
      setActiveOverlayRoot(overlayRoot);
      ownsOverlayRoot_ = true;
    }
  } catch (...) {
    if (ownsOverlayRoot_) {
      setActiveOverlayRoot({});
      ownsOverlayRoot_ = false;
    }
    std::error_code ignored;
    std::filesystem::remove_all(session_, ignored);
    throw;
  }
#endif
}

EmbeddedAssets::~EmbeddedAssets() {
#if defined(KOTONOHA_SCHOOL_DAYS_EMBEDDED_ASSETS) ||                           \
    defined(KOTONOHA_BINARY_ASSET_PACK_SUPPORTED)
  if (ownsOverlayRoot_) {
    setActiveOverlayRoot({});
    ownsOverlayRoot_ = false;
  }
#endif
  registration_.reset();
  if (!session_.empty()) {
    std::error_code ignored;
    std::filesystem::remove_all(session_, ignored);
  }
}

} // namespace SchoolDays
