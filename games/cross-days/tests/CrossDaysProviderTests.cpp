#include <CrossDays/CrossDaysAssetProvider.hpp>
#include <CrossDays/CrossDaysGpkCatalog.hpp>
#include <CrossDays/CrossDaysGpkStore.hpp>
#include <CrossDays/StkPidxArchive.hpp>
#include <CrossDays/StkPidxFormatConfig.hpp>
#include <CrossDays/StkPidxIndex.hpp>
#include <CrossDays/StkPidxRawAssetStream.hpp>

#include <Kotonoha/Filesystem/FileHandle.hpp>
#include <Kotonoha/Filesystem/IMount.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <zlib.h>

namespace {

using namespace CrossDays;

int gFailures = 0;

void Check(bool cond, const char *expr, int line) {
  if (!cond) {
    std::cerr << "[FAIL] line " << line << ": " << expr << '\n';
    ++gFailures;
  }
}

#define EXPECT(expr) Check((expr), #expr, __LINE__)

void AppendLe16(std::vector<std::uint8_t> &out, std::uint16_t v) {
  out.push_back(static_cast<std::uint8_t>(v & 0xffu));
  out.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xffu));
}

void AppendLe32(std::vector<std::uint8_t> &out, std::uint32_t v) {
  out.push_back(static_cast<std::uint8_t>(v & 0xffu));
  out.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xffu));
  out.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xffu));
  out.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xffu));
}

std::vector<std::uint8_t> ZlibCompress(const std::vector<std::uint8_t> &src) {
  uLongf bound = compressBound(static_cast<uLong>(src.size()));
  std::vector<std::uint8_t> dst(bound);
  int rc = compress2(dst.data(), &bound, src.data(),
                     static_cast<uLong>(src.size()), Z_DEFAULT_COMPRESSION);
  if (rc != Z_OK)
    throw std::runtime_error("compress2 failed in test fixture");
  dst.resize(bound);
  return dst;
}

struct SyntheticEntrySpec {
  std::string name;
  std::vector<std::uint8_t> payload;
  bool deflate = false;
  std::uint8_t inlineLen = 4u;
  std::uint16_t subVersion = 0u;
  std::uint16_t version = 0u;
  std::uint16_t reserved = 0u;
  bool overrideOffset = false;
  std::uint32_t customOffset = 0u;
  bool overrideStored = false;
  std::uint32_t customStored = 0u;
  bool overrideOriginal = false;
  std::uint32_t customOriginal = 0u;
  bool corruptDeflateBody = false;
};

struct SyntheticArchiveOptions {
  StkPidxFormatConfig config = MakeCrossDaysPidxConfig();
  bool includeTerminator = true;
  std::uint8_t nonZeroAfterTerminator = 0u;
  std::size_t leadingStubBytes = 0u;
  bool corruptTrailer = false;
  bool corruptZlibIndex = false;
  std::int32_t declaredDecodedDelta = 0;
  std::size_t truncateTailBytes = 0u;
};

std::vector<std::uint8_t>
BuildSyntheticGpk(const std::vector<SyntheticEntrySpec> &specs,
                  const SyntheticArchiveOptions &opt = {}) {
  std::vector<std::uint8_t> archive(opt.leadingStubBytes, 0x00u);
  std::vector<std::uint8_t> index;

  for (const auto &spec : specs) {
    std::vector<std::uint8_t> storedBytes =
        spec.deflate ? ZlibCompress(spec.payload) : spec.payload;
    if (spec.corruptDeflateBody && storedBytes.size() > 4u)
      storedBytes[storedBytes.size() / 2u] ^= 0xffu;

    const std::uint8_t actualInline =
        spec.overrideStored
            ? spec.inlineLen
            : static_cast<std::uint8_t>(
                  std::min<std::size_t>(spec.inlineLen, storedBytes.size()));

    const std::uint32_t offset =
        spec.overrideOffset ? spec.customOffset
                            : static_cast<std::uint32_t>(archive.size());
    const std::uint32_t storedLen =
        spec.overrideStored ? spec.customStored
                            : static_cast<std::uint32_t>(storedBytes.size());
    const std::uint32_t origLen =
        spec.overrideOriginal
            ? spec.customOriginal
            : (spec.deflate ? static_cast<std::uint32_t>(spec.payload.size())
                            : 0u);

    if (actualInline < storedBytes.size() && !spec.overrideOffset) {
      archive.insert(archive.end(), storedBytes.begin() + actualInline,
                     storedBytes.end());
    }

    // UTF-16LE name (ASCII test fixtures).
    AppendLe16(index, static_cast<std::uint16_t>(spec.name.size()));
    for (char ch : spec.name)
      AppendLe16(index, static_cast<std::uint8_t>(ch));

    AppendLe16(index, spec.subVersion);
    AppendLe16(index, spec.version);
    AppendLe16(index, spec.reserved);
    AppendLe32(index, offset);
    AppendLe32(index, storedLen);
    const char *mode = spec.deflate ? "DFLT" : "    ";
    index.insert(index.end(), mode, mode + 4u);
    AppendLe32(index, origLen);
    index.push_back(actualInline);
    for (std::size_t i = 0; i < actualInline; ++i) {
      index.push_back(i < storedBytes.size() ? storedBytes[i] : 0x5au);
    }
  }

  if (opt.includeTerminator) {
    AppendLe16(index, 0u);
    if (opt.nonZeroAfterTerminator != 0u)
      index.push_back(opt.nonZeroAfterTerminator);
  }

  const std::vector<std::uint8_t> compIndex = ZlibCompress(index);
  std::vector<std::uint8_t> plainBlock;
  const std::uint32_t declaredDecoded = static_cast<std::uint32_t>(
      static_cast<std::int64_t>(index.size()) + opt.declaredDecodedDelta);
  AppendLe32(plainBlock, declaredDecoded);
  plainBlock.insert(plainBlock.end(), compIndex.begin(), compIndex.end());
  if (opt.corruptZlibIndex && plainBlock.size() > 6u)
    plainBlock[6u] ^= 0xffu;

  std::vector<std::uint8_t> encodedBlock(plainBlock.size());
  for (std::size_t i = 0; i < plainBlock.size(); ++i)
    encodedBlock[i] = plainBlock[i] ^ opt.config.cipherCode[i & 15u];

  archive.insert(archive.end(), encodedBlock.begin(), encodedBlock.end());

  std::vector<std::uint8_t> footer;
  footer.insert(footer.end(), opt.config.trailerMarker.begin(),
                opt.config.trailerMarker.end());
  if (opt.corruptTrailer)
    footer[0] = 'X';
  AppendLe32(footer, static_cast<std::uint32_t>(encodedBlock.size()));
  footer.insert(footer.end(), opt.config.packMarker.begin(),
                opt.config.packMarker.end());
  archive.insert(archive.end(), footer.begin(), footer.end());

  if (opt.truncateTailBytes > 0u && opt.truncateTailBytes < archive.size())
    archive.resize(archive.size() - opt.truncateTailBytes);
  return archive;
}

// In-memory virtual IMount (also models Android SAF IMount behavior without
// physical paths and supports virtual sparse >4 GiB handles for 64-bit tests).
class MemoryFileHandle final : public Kotonoha::Filesystem::FileHandle {
public:
  explicit MemoryFileHandle(std::shared_ptr<const std::vector<std::uint8_t>> d)
      : data_(std::move(d)) {}

  std::int64_t read(void *destination, std::size_t count) override {
    if (count == 0u)
      return 0;
    if (!destination)
      return -1;
    if (pos_ >= data_->size())
      return 0;
    const std::size_t avail = data_->size() - pos_;
    const std::size_t n = std::min(count, avail);
    std::memcpy(destination, data_->data() + pos_, n);
    pos_ += n;
    return static_cast<std::int64_t>(n);
  }

  std::int64_t seek(std::int64_t offset,
                    Kotonoha::Filesystem::SeekOrigin origin) override {
    std::int64_t base = 0;
    if (origin == Kotonoha::Filesystem::SeekOrigin::Current)
      base = static_cast<std::int64_t>(pos_);
    else if (origin == Kotonoha::Filesystem::SeekOrigin::End)
      base = static_cast<std::int64_t>(data_->size());
    const std::int64_t next = base + offset;
    if (next < 0 || next > static_cast<std::int64_t>(data_->size()))
      return -1;
    pos_ = static_cast<std::size_t>(next);
    return next;
  }

  std::int64_t tell() const override { return static_cast<std::int64_t>(pos_); }
  std::int64_t size() const override {
    return static_cast<std::int64_t>(data_->size());
  }

private:
  std::shared_ptr<const std::vector<std::uint8_t>> data_;
  std::size_t pos_ = 0u;
};

// Virtual sparse >4 GiB FileHandle for testing 64-bit offsets without writing a
// multi-gigabyte file to disk.
class SparseLargeFileHandle final : public Kotonoha::Filesystem::FileHandle {
public:
  SparseLargeFileHandle(std::uint64_t virtualTotalSize,
                        std::uint64_t tailStartOffset,
                        std::shared_ptr<const std::vector<std::uint8_t>> tail)
      : totalSize_(virtualTotalSize), tailStart_(tailStartOffset),
        tail_(std::move(tail)) {}

  std::int64_t read(void *destination, std::size_t count) override {
    if (count == 0u)
      return 0;
    if (!destination)
      return -1;
    if (pos_ >= totalSize_)
      return 0;
    const std::uint64_t n =
        std::min<std::uint64_t>(count, totalSize_ - pos_);
    auto *dst = static_cast<std::uint8_t *>(destination);
    for (std::uint64_t i = 0; i < n; ++i) {
      const std::uint64_t at = pos_ + i;
      if (at >= tailStart_ && (at - tailStart_) < tail_->size()) {
        dst[i] = (*tail_)[static_cast<std::size_t>(at - tailStart_)];
      } else {
        dst[i] = static_cast<std::uint8_t>((at * 131u + 17u) & 0xffu);
      }
    }
    pos_ += n;
    return static_cast<std::int64_t>(n);
  }

  std::int64_t seek(std::int64_t offset,
                    Kotonoha::Filesystem::SeekOrigin origin) override {
    std::int64_t base = 0;
    if (origin == Kotonoha::Filesystem::SeekOrigin::Current)
      base = static_cast<std::int64_t>(pos_);
    else if (origin == Kotonoha::Filesystem::SeekOrigin::End)
      base = static_cast<std::int64_t>(totalSize_);
    const std::int64_t next = base + offset;
    if (next < 0 || next > static_cast<std::int64_t>(totalSize_))
      return -1;
    pos_ = static_cast<std::uint64_t>(next);
    return next;
  }

  std::int64_t tell() const override { return static_cast<std::int64_t>(pos_); }
  std::int64_t size() const override {
    return static_cast<std::int64_t>(totalSize_);
  }

private:
  std::uint64_t totalSize_ = 0;
  std::uint64_t tailStart_ = 0;
  std::shared_ptr<const std::vector<std::uint8_t>> tail_;
  std::uint64_t pos_ = 0;
};

class MemoryMount final : public Kotonoha::Filesystem::IMount {
public:
  void AddFile(std::string path, std::vector<std::uint8_t> bytes) {
    files_[std::move(path)] =
        std::make_shared<std::vector<std::uint8_t>>(std::move(bytes));
  }

  void AddSparseFile(std::string path, std::uint64_t virtualTotalSize,
                     std::uint64_t tailStart,
                     std::vector<std::uint8_t> tailBytes) {
    sparseFiles_[std::move(path)] = SparseSpec{
        virtualTotalSize, tailStart,
        std::make_shared<std::vector<std::uint8_t>>(std::move(tailBytes))};
  }

  bool exists(std::string_view path) const override {
    const std::string key(path);
    return files_.count(key) > 0u || sparseFiles_.count(key) > 0u;
  }

  Kotonoha::Filesystem::FileInfo stat(std::string_view path) const override {
    const std::string key(path);
    if (auto it = files_.find(key); it != files_.end()) {
      return {key, Kotonoha::Filesystem::FileType::Regular,
              static_cast<std::int64_t>(it->second->size())};
    }
    if (auto it = sparseFiles_.find(key); it != sparseFiles_.end()) {
      return {key, Kotonoha::Filesystem::FileType::Regular,
              static_cast<std::int64_t>(it->second.totalSize)};
    }
    throw Kotonoha::Filesystem::FilesystemError(
        Kotonoha::Filesystem::ErrorCode::NotFound, "Not found: " + key);
  }

  std::vector<Kotonoha::Filesystem::FileInfo>
  list(std::string_view directory) const override {
    std::string prefix(directory);
    while (!prefix.empty() && prefix.back() == '/')
      prefix.pop_back();
    std::vector<Kotonoha::Filesystem::FileInfo> out;
    auto collect = [&](const std::string &path, std::int64_t sz) {
      if (prefix.empty()) {
        if (path.find('/') == std::string::npos)
          out.push_back({path, Kotonoha::Filesystem::FileType::Regular, sz});
      } else if (path.size() > prefix.size() + 1u &&
                 path.compare(0u, prefix.size(), prefix) == 0 &&
                 path[prefix.size()] == '/' &&
                 path.find('/', prefix.size() + 1u) == std::string::npos) {
        out.push_back({path, Kotonoha::Filesystem::FileType::Regular, sz});
      }
    };
    for (const auto &[k, v] : files_)
      collect(k, static_cast<std::int64_t>(v->size()));
    for (const auto &[k, v] : sparseFiles_)
      collect(k, static_cast<std::int64_t>(v.totalSize));
    return out;
  }

  std::unique_ptr<Kotonoha::Filesystem::FileHandle>
  open(std::string_view path) const override {
    const std::string key(path);
    if (auto it = files_.find(key); it != files_.end())
      return std::make_unique<MemoryFileHandle>(it->second);
    if (auto it = sparseFiles_.find(key); it != sparseFiles_.end()) {
      return std::make_unique<SparseLargeFileHandle>(
          it->second.totalSize, it->second.tailStart, it->second.tail);
    }
    throw Kotonoha::Filesystem::FilesystemError(
        Kotonoha::Filesystem::ErrorCode::NotFound, "Not found: " + key);
  }

private:
  struct SparseSpec {
    std::uint64_t totalSize = 0;
    std::uint64_t tailStart = 0;
    std::shared_ptr<const std::vector<std::uint8_t>> tail;
  };
  std::map<std::string, std::shared_ptr<const std::vector<std::uint8_t>>>
      files_;
  std::map<std::string, SparseSpec> sparseFiles_;
};

std::shared_ptr<StkPidxArchive>
OpenMemoryArchive(std::vector<std::uint8_t> bytes,
                  const StkPidxFormatConfig &cfg, StkPidxError *err) {
  auto mount = std::make_shared<MemoryMount>();
  mount->AddFile("test.gpk", std::move(bytes));
  return StkPidxArchive::OpenFromMount(mount, "test.gpk", cfg, err);
}

std::vector<std::uint8_t> MakePattern(std::size_t size, std::uint8_t seed) {
  std::vector<std::uint8_t> out(size);
  for (std::size_t i = 0; i < size; ++i)
    out[i] = static_cast<std::uint8_t>((i * 37u + seed) & 0xffu);
  return out;
}

void Test01_InvalidTrailer() {
  SyntheticArchiveOptions opt;
  opt.corruptTrailer = true;
  auto bytes = BuildSyntheticGpk({{"A/B.BIN", MakePattern(32, 1), false, 4}},
                                 opt);
  StkPidxError err;
  auto arc = OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
  EXPECT(!arc);
  EXPECT(err.status == StkPidxStatus::InvalidTrailer);
}

void Test02_TruncatedArchive() {
  {
    StkPidxError err;
    auto arc = OpenMemoryArchive(std::vector<std::uint8_t>(16, 0xaa),
                                 MakeCrossDaysPidxConfig(), &err);
    EXPECT(!arc);
    EXPECT(err.status == StkPidxStatus::Truncated);
  }
  {
    SyntheticArchiveOptions opt;
    opt.truncateTailBytes = 5;
    auto bytes =
        BuildSyntheticGpk({{"A/B.BIN", MakePattern(48, 2), false, 4}}, opt);
    StkPidxError err;
    auto arc =
        OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
    EXPECT(!arc);
    EXPECT(err.status == StkPidxStatus::InvalidTrailer ||
           err.status == StkPidxStatus::Truncated);
  }
}

void Test03_WrongKey() {
  auto bytes =
      BuildSyntheticGpk({{"A/B.BIN", MakePattern(64, 3), false, 4}});
  StkPidxFormatConfig wrongCfg = MakeCrossDaysPidxConfig();
  wrongCfg.cipherCode[0] ^= 0x01u;
  StkPidxError err;
  auto arc = OpenMemoryArchive(std::move(bytes), wrongCfg, &err);
  EXPECT(!arc);
  EXPECT(err.status == StkPidxStatus::InvalidCipherOrCorruptIndex ||
         err.status == StkPidxStatus::IndexLimitExceeded ||
         err.status == StkPidxStatus::DecodedSizeMismatch);
}

void Test04_CorruptZlibIndex() {
  SyntheticArchiveOptions opt;
  opt.corruptZlibIndex = true;
  auto bytes =
      BuildSyntheticGpk({{"A/B.BIN", MakePattern(64, 4), false, 4}}, opt);
  StkPidxError err;
  auto arc = OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
  EXPECT(!arc);
  EXPECT(err.status == StkPidxStatus::InvalidCipherOrCorruptIndex);
}

void Test05_DecodedSizeMismatch() {
  for (std::int32_t delta : {-4, +4}) {
    SyntheticArchiveOptions opt;
    opt.declaredDecodedDelta = delta;
    auto bytes =
        BuildSyntheticGpk({{"A/B.BIN", MakePattern(64, 5), false, 4}}, opt);
    StkPidxError err;
    auto arc =
        OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
    EXPECT(!arc);
    EXPECT(err.status == StkPidxStatus::DecodedSizeMismatch);
  }
}

void Test06_MissingAndNonZeroTerminator() {
  {
    SyntheticArchiveOptions opt;
    opt.includeTerminator = false;
    auto bytes =
        BuildSyntheticGpk({{"A/B.BIN", MakePattern(32, 6), false, 4}}, opt);
    StkPidxError err;
    auto arc =
        OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
    EXPECT(!arc);
    EXPECT(err.status == StkPidxStatus::MissingTerminator);
  }
  {
    SyntheticArchiveOptions opt;
    opt.includeTerminator = true;
    opt.nonZeroAfterTerminator = 0x7fu;
    auto bytes =
        BuildSyntheticGpk({{"A/B.BIN", MakePattern(32, 7), false, 4}}, opt);
    StkPidxError err;
    auto arc =
        OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
    EXPECT(!arc);
    EXPECT(err.status == StkPidxStatus::NonZeroAfterTerminator);
  }
}

void Test07_InvalidReservedField() {
  SyntheticEntrySpec s{"A/B.BIN", MakePattern(32, 8), false, 4};
  s.reserved = 1u;
  auto bytes = BuildSyntheticGpk({s});
  StkPidxError err;
  auto arc = OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
  EXPECT(!arc);
  EXPECT(err.status == StkPidxStatus::InvalidReservedField);
}

void Test08_ArithmeticOverflow() {
  // 1) Physical end overflow past 32-bit wrap (must be caught via 64-bit math).
  {
    SyntheticEntrySpec s{"A/OVER.BIN", MakePattern(32, 9), false, 0};
    s.overrideOffset = true;
    s.customOffset = 0xfffffff0u;
    s.overrideStored = true;
    s.customStored = 0x100u;
    auto bytes = BuildSyntheticGpk({s});
    StkPidxError err;
    auto arc =
        OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
    EXPECT(!arc);
    EXPECT(err.status == StkPidxStatus::PhysicalOutOfBounds ||
           err.status == StkPidxStatus::ArithmeticOverflow);
  }
  // 2) Range read 64-bit offset+count overflow check.
  {
    auto bytes =
        BuildSyntheticGpk({{"A/OK.BIN", MakePattern(64, 10), false, 4}});
    StkPidxError err;
    auto arc =
        OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
    EXPECT(arc != nullptr);
    std::vector<std::uint8_t> slice;
    const bool ok = arc->ReadEntryRange(
        0u, std::numeric_limits<std::uint64_t>::max() - 4u, 16u, &slice, &err);
    EXPECT(!ok);
    EXPECT(err.status == StkPidxStatus::InvalidArgument);
  }
}

void Test09_PhysicalOverlap() {
  SyntheticEntrySpec s1{"A/ONE.BIN", MakePattern(64, 11), false, 4};
  SyntheticEntrySpec s2{"A/TWO.BIN", MakePattern(64, 12), false, 4};
  s2.overrideOffset = true;
  s2.customOffset = 10u; // overlaps s1 [0..60)
  auto bytes = BuildSyntheticGpk({s1, s2});
  StkPidxError err;
  auto arc = OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
  EXPECT(!arc);
  EXPECT(err.status == StkPidxStatus::PhysicalOverlap);
}

void Test10_InvalidInlinePrefix() {
  SyntheticEntrySpec s{"A/BADINLINE.BIN", MakePattern(16, 13), false, 20};
  s.overrideStored = true;
  s.customStored = 10u; // inlineLen=20 > stored=10
  auto bytes = BuildSyntheticGpk({s});
  StkPidxError err;
  auto arc = OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
  EXPECT(!arc);
  EXPECT(err.status == StkPidxStatus::InvalidInlinePrefix);
}

void Test11_AbsolutePathsAndTraversal() {
  const std::vector<std::string> badPaths = {
      "/abs/file.bin", "\\abs\\file.bin", "C:/drive/file.bin",
      "dir/../escape.bin", "../escape.bin", "./dot.bin", "a//b.bin",
      "trailing/", "bad\x01name.bin"};
  for (const auto &bad : badPaths) {
    StkPidxError err;
    EXPECT(!StkPidxIndex::ValidateAndNormalizePath(bad, nullptr, nullptr, &err));
    EXPECT(err.status == StkPidxStatus::UnsafePath);

    auto bytes = BuildSyntheticGpk({{bad, MakePattern(16, 14), false, 4}});
    auto arc =
        OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
    EXPECT(!arc);
    EXPECT(err.status == StkPidxStatus::UnsafePath);
  }
}

void Test12_CaseInsensitiveCollisions() {
  // Intra-pack collision.
  {
    auto bytes = BuildSyntheticGpk({
        {"Dir/File.PNG", MakePattern(32, 15), false, 4},
        {"dir/file.png", MakePattern(32, 16), false, 4},
    });
    StkPidxError err;
    auto arc =
        OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
    EXPECT(!arc);
    EXPECT(err.status == StkPidxStatus::DuplicateEntry);
  }
  // Cross-pack collision in CrossDaysGpkStore.
  {
    auto mount = std::make_shared<MemoryMount>();
    mount->AddFile("PackA.GPK",
                   BuildSyntheticGpk({{"Sub/Item.PNG", MakePattern(24, 17),
                                       false, 4}}));
    mount->AddFile("PackB.GPK",
                   BuildSyntheticGpk({{"sub/item.png", MakePattern(24, 18),
                                       false, 4}}));
    CrossDaysGpkStore store;
    StkPidxError err;
    const std::vector<CrossDaysGpkDescriptor> catalog = {
        {"PackA.GPK", "Shared", true},
        {"PackB.GPK", "shared", true},
    };
    EXPECT(!store.OpenCatalogFromMount(mount, "", catalog,
                                       MakeCrossDaysPidxConfig(), &err));
    EXPECT(err.status == StkPidxStatus::Collision);
  }
}

void Test13_RawAndDeflateRead() {
  const auto rawData = MakePattern(1024, 19);
  const auto dfltData = MakePattern(4096, 20);
  SyntheticArchiveOptions opt;
  opt.leadingStubBytes = 5120u; // Retail PE32/.NET stub parity
  auto bytes = BuildSyntheticGpk(
      {{"MEDIA/SAMPLE.BIN", rawData, false, 8},
       {"SCRIPT/SCENE01.ORS", dfltData, true, 6}},
      opt);
  StkPidxError err;
  auto arc = OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
  EXPECT(arc != nullptr);
  EXPECT(arc->Index().Size() == 2u);
  EXPECT(arc->Index().RawCount() == 1u);
  EXPECT(arc->Index().DeflateCount() == 1u);
  EXPECT(arc->Index().TerminatorPresent());

  std::vector<std::uint8_t> outRaw, outDflt;
  EXPECT(arc->ReadEntry(0u, &outRaw, &err));
  EXPECT(outRaw == rawData);
  EXPECT(arc->ReadEntry(1u, &outDflt, &err));
  EXPECT(outDflt == dfltData);

  // Corrupt DFLT payload must fail explicitly.
  SyntheticEntrySpec badDflt{"SCRIPT/BAD.ORS", dfltData, true, 4};
  badDflt.corruptDeflateBody = true;
  auto badArc = OpenMemoryArchive(BuildSyntheticGpk({badDflt}),
                                  MakeCrossDaysPidxConfig(), &err);
  EXPECT(badArc != nullptr);
  std::vector<std::uint8_t> junk;
  EXPECT(!badArc->ReadEntry(0u, &junk, &err));
  EXPECT(err.status == StkPidxStatus::DecompressionFailed);
}

void Test14_InlinePrefixPhysicalBoundary() {
  const auto payload = MakePattern(128, 21);
  auto bytes = BuildSyntheticGpk({{"BOUNDARY/DATA.BIN", payload, false, 8}});
  StkPidxError err;
  auto arc = OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
  EXPECT(arc != nullptr);

  // Entirely in prefix [1..6)
  std::vector<std::uint8_t> s1;
  EXPECT(arc->ReadEntryRange(0u, 1u, 5u, &s1, &err));
  EXPECT(s1 == std::vector<std::uint8_t>(payload.begin() + 1,
                                         payload.begin() + 6));

  // Crossing inlinePrefix(8) -> physicalBody [4..20)
  std::vector<std::uint8_t> s2;
  EXPECT(arc->ReadEntryRange(0u, 4u, 16u, &s2, &err));
  EXPECT(s2 == std::vector<std::uint8_t>(payload.begin() + 4,
                                         payload.begin() + 20));

  // Entirely in physicalBody [8..40)
  std::vector<std::uint8_t> s3;
  EXPECT(arc->ReadEntryRange(0u, 8u, 32u, &s3, &err));
  EXPECT(s3 == std::vector<std::uint8_t>(payload.begin() + 8,
                                         payload.begin() + 40));

  // Also test DFLT range read crossing middle of decompressed stream.
  const auto dfltPayload = MakePattern(2000, 22);
  auto dfltArc = OpenMemoryArchive(
      BuildSyntheticGpk({{"BOUNDARY/DFLT.BIN", dfltPayload, true, 5}}),
      MakeCrossDaysPidxConfig(), &err);
  EXPECT(dfltArc != nullptr);
  std::vector<std::uint8_t> ds;
  EXPECT(dfltArc->ReadEntryRange(0u, 333u, 555u, &ds, &err));
  EXPECT(ds == std::vector<std::uint8_t>(dfltPayload.begin() + 333,
                                         dfltPayload.begin() + 333 + 555));
}

void Test15_StreamingAndSeek() {
  const auto payload = MakePattern(4096, 23);
  auto bytes = BuildSyntheticGpk({{"STREAM/VIDEO.WMV", payload, false, 7}});
  StkPidxError err;
  auto arc = OpenMemoryArchive(std::move(bytes), MakeCrossDaysPidxConfig(), &err);
  EXPECT(arc != nullptr);

  auto stream = arc->OpenRawStream(0u, &err);
  EXPECT(stream != nullptr);
  EXPECT(stream->size() == payload.size());
  EXPECT(stream->tell() == 0u);

  // Read across prefix(7)/body boundary.
  std::vector<Uint8> buf(16);
  EXPECT(stream->read(buf.data(), 16u) == 16u);
  EXPECT(stream->tell() == 16u);
  EXPECT(std::memcmp(buf.data(), payload.data(), 16u) == 0);

  // Backward seek into prefix.
  EXPECT(stream->seek(3u));
  EXPECT(stream->tell() == 3u);
  EXPECT(stream->read(buf.data(), 10u) == 10u);
  EXPECT(std::memcmp(buf.data(), payload.data() + 3u, 10u) == 0);

  // Seek near EOF and read short tail.
  EXPECT(stream->seek(payload.size() - 5u));
  EXPECT(stream->read(buf.data(), 16u) == 5u);
  EXPECT(std::memcmp(buf.data(), payload.data() + payload.size() - 5u, 5u) == 0);
  EXPECT(stream->read(buf.data(), 16u) == 0u);

  // Seek past EOF must fail without moving cursor.
  EXPECT(!stream->seek(payload.size() + 1u));
  EXPECT(stream->tell() == payload.size());
}

void Test16_ConcurrentAccess() {
  const auto rawA = MakePattern(16384, 31);
  const auto rawB = MakePattern(32768, 32);
  const auto dfltC = MakePattern(8192, 33);

  auto mount = std::make_shared<MemoryMount>();
  mount->AddFile("System.GPK",
                 BuildSyntheticGpk({{"UI/A.PNG", rawA, false, 8},
                                    {"UI/B.PNG", rawB, false, 6}}));
  mount->AddFile("Script.GPK",
                 BuildSyntheticGpk({{"01/TEST.ORS", dfltC, true, 5}}));

  auto store = std::make_shared<CrossDaysGpkStore>();
  StkPidxError err;
  const std::vector<CrossDaysGpkDescriptor> catalog = {
      {"System.GPK", "System", true},
      {"Script.GPK", "Script", true},
  };
  EXPECT(store->OpenCatalogFromMount(mount, "", catalog,
                                     MakeCrossDaysPidxConfig(), &err));
  CrossDaysAssetProvider provider(store);
  EXPECT(provider.name() == "CrossDaysGPK");
  EXPECT(provider.contains("system/ui/a.png"));
  EXPECT(provider.list("System").size() == 2u);

  std::atomic<int> threadErrors{0};
  std::vector<std::thread> workers;
  for (int t = 0; t < 8; ++t) {
    workers.emplace_back([&, t]() {
      for (int iter = 0; iter < 25; ++iter) {
        try {
          auto a = provider.read("System/UI/A.PNG");
          if (a != rawA)
            ++threadErrors;
          auto c = provider.read("script/01/test.ors");
          if (c != dfltC)
            ++threadErrors;
          std::vector<std::uint8_t> slice;
          StkPidxError localErr;
          if (!provider.readRange("System/UI/B.PNG", 3u + t * 17u, 512u, &slice,
                                  &localErr) ||
              slice != std::vector<std::uint8_t>(
                           rawB.begin() + 3 + t * 17,
                           rawB.begin() + 3 + t * 17 + 512)) {
            ++threadErrors;
          }
          auto st = provider.openStream("System/UI/B.PNG");
          if (!st || !st->seek(4u)) {
            ++threadErrors;
          } else {
            std::vector<Uint8> chunk(256);
            if (st->read(chunk.data(), chunk.size()) != chunk.size() ||
                std::memcmp(chunk.data(), rawB.data() + 4u, chunk.size()) != 0)
              ++threadErrors;
          }
        } catch (...) {
          ++threadErrors;
        }
      }
    });
  }
  for (auto &w : workers)
    w.join();
  EXPECT(threadErrors.load() == 0);
}

void Test17_LargeEntriesAnd64BitArchive() {
  // Part A: Large entry exceeding maxEntryReadBytes fails full ReadEntry() but
  // succeeds via ReadEntryRange() and OpenRawStream() without materializing.
  {
    const auto bigPayload = MakePattern(512u * 1024u, 41);
    auto bytes =
        BuildSyntheticGpk({{"MOVIE/BIG.WMV", bigPayload, false, 8}});
    StkPidxFormatConfig tightCfg = MakeCrossDaysPidxConfig();
    tightCfg.maxEntryReadBytes = 64u * 1024u;
    StkPidxError err;
    auto arc = OpenMemoryArchive(std::move(bytes), tightCfg, &err);
    EXPECT(arc != nullptr);

    std::vector<std::uint8_t> full;
    EXPECT(!arc->ReadEntry(0u, &full, &err));
    EXPECT(err.status == StkPidxStatus::EntryTooLarge);

    std::vector<std::uint8_t> tail;
    EXPECT(arc->ReadEntryRange(0u, bigPayload.size() - 1024u, 1024u, &tail,
                               &err));
    EXPECT(tail == std::vector<std::uint8_t>(bigPayload.end() - 1024,
                                             bigPayload.end()));

    auto st = arc->OpenRawStream(0u, &err);
    EXPECT(st != nullptr);
    EXPECT(st->seek(bigPayload.size() - 1024u));
    std::vector<Uint8> streamed(1024u);
    EXPECT(st->read(streamed.data(), streamed.size()) == streamed.size());
    EXPECT(streamed == tail);
  }

  // Part B: Virtual >4 GiB archive (64-bit pidxOffset beyond 32-bit range)
  // validates 64-bit trailer parsing, seek, and read on a sparse virtual mount.
  {
    const std::uint64_t virtualBodySize = 0x100010000ull; // > 4 GiB
    std::vector<std::uint8_t> idx;
    const std::string name = "BIG/CHUNK.BIN";
    AppendLe16(idx, static_cast<std::uint16_t>(name.size()));
    for (char ch : name)
      AppendLe16(idx, static_cast<std::uint8_t>(ch));
    AppendLe16(idx, 0u);
    AppendLe16(idx, 0u);
    AppendLe16(idx, 0u);
    AppendLe32(idx, 0u);
    AppendLe32(idx, 4096u);
    const char *mode = "    ";
    idx.insert(idx.end(), mode, mode + 4u);
    AppendLe32(idx, 0u);
    idx.push_back(4u);
    idx.push_back(0xdeu);
    idx.push_back(0xadu);
    idx.push_back(0xbeu);
    idx.push_back(0xefu);
    AppendLe16(idx, 0u);

    auto compIdx = ZlibCompress(idx);
    std::vector<std::uint8_t> plainBlock;
    AppendLe32(plainBlock, static_cast<std::uint32_t>(idx.size()));
    plainBlock.insert(plainBlock.end(), compIdx.begin(), compIdx.end());

    StkPidxFormatConfig cfg = MakeCrossDaysPidxConfig();
    cfg.requirePackedToIndexBoundary = false; // sparse virtual gap before PIDX
    std::vector<std::uint8_t> tail;
    tail.reserve(plainBlock.size() + 32u);
    for (std::size_t i = 0; i < plainBlock.size(); ++i)
      tail.push_back(plainBlock[i] ^ cfg.cipherCode[i & 15u]);
    tail.insert(tail.end(), cfg.trailerMarker.begin(), cfg.trailerMarker.end());
    AppendLe32(tail, static_cast<std::uint32_t>(plainBlock.size()));
    tail.insert(tail.end(), cfg.packMarker.begin(), cfg.packMarker.end());

    auto mount = std::make_shared<MemoryMount>();
    mount->AddSparseFile("huge.gpk", virtualBodySize + tail.size(),
                         virtualBodySize, tail);
    StkPidxError err;
    auto arc = StkPidxArchive::OpenFromMount(mount, "huge.gpk", cfg, &err);
    EXPECT(arc != nullptr);
    EXPECT(arc->PidxOffset() == virtualBodySize);
    EXPECT(arc->ArchiveSize() == virtualBodySize + tail.size());

    std::vector<std::uint8_t> head;
    EXPECT(arc->ReadEntryRange(0u, 0u, 8u, &head, &err));
    EXPECT(head.size() == 8u);
    EXPECT(head[0] == 0xdeu && head[1] == 0xadu && head[2] == 0xbeu &&
           head[3] == 0xefu);
  }
}

void Test18_MissingRequiredPacksAndNoPatchDependency() {
  auto mount = std::make_shared<MemoryMount>();
  // Supply 20 of the 21 packs (omit Voice04.GPK).
  const auto &retail = CrossDaysGpkCatalog::RetailPacks();
  EXPECT(retail.size() == 21u);
  for (std::size_t i = 0; i + 1u < retail.size(); ++i) {
    mount->AddFile(
        "Packs/" + retail[i].filename,
        BuildSyntheticGpk(
            {{"TEST/ENTRY.BIN", MakePattern(32, static_cast<std::uint8_t>(i)),
              false, 4}}));
  }
  CrossDaysGpkStore store;
  StkPidxError err;
  EXPECT(!store.OpenRetailMount(mount, "Packs", &err));
  EXPECT(err.status == StkPidxStatus::MissingRequiredPack);

  // Add the 21st pack — must succeed WITHOUT Ex01.gpk, modified Ini.gpk,
  // SysENGMenu.dll, or CrossDaysENG.exe!
  mount->AddFile(
      "Packs/" + retail.back().filename,
      BuildSyntheticGpk({{"TEST/ENTRY.BIN", MakePattern(32, 99), false, 4}}));
  EXPECT(store.OpenRetailMount(mount, "Packs", &err));
  EXPECT(store.PackCount() == 21u);
  EXPECT(store.TotalEntryCount() == 21u);
}

void Test19_LocalPathDirectoryMountParity() {
  namespace fs = std::filesystem;
  const fs::path tempDir =
      fs::temp_directory_path() / "cross_days_a4m1_dirmount_test";
  std::error_code ec;
  fs::remove_all(tempDir, ec);
  fs::create_directories(tempDir / "Packs", ec);

  const auto &retail = CrossDaysGpkCatalog::RetailPacks();
  for (std::size_t i = 0; i < retail.size(); ++i) {
    const auto bytes = BuildSyntheticGpk(
        {{"ITEM.DAT", MakePattern(40, static_cast<std::uint8_t>(i)),
          retail[i].filename == "Ini.GPK" ||
              retail[i].filename == "Script.GPK",
          4}});
    std::ofstream out(tempDir / "Packs" / retail[i].filename,
                      std::ios::binary);
    out.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
  }

  StkPidxError err;
  auto provider =
      CrossDaysAssetProvider::CreateFromRetailDirectory(tempDir, &err);
  EXPECT(provider != nullptr);
  if (provider) {
    EXPECT(provider->store().PackCount() == 21u);
    EXPECT(provider->store().TotalEntryCount() == 21u);
    EXPECT(provider->contains("Ini/ITEM.DAT"));
    EXPECT(provider->contains("script/item.dat"));
    EXPECT(provider->read("Ini/ITEM.DAT") == MakePattern(40, 5));
    auto st = provider->openStream("BGM/ITEM.DAT");
    EXPECT(st != nullptr && st->size() == 40u);
  }
  fs::remove_all(tempDir, ec);
}

} // namespace

int main() {
  Test01_InvalidTrailer();
  Test02_TruncatedArchive();
  Test03_WrongKey();
  Test04_CorruptZlibIndex();
  Test05_DecodedSizeMismatch();
  Test06_MissingAndNonZeroTerminator();
  Test07_InvalidReservedField();
  Test08_ArithmeticOverflow();
  Test09_PhysicalOverlap();
  Test10_InvalidInlinePrefix();
  Test11_AbsolutePathsAndTraversal();
  Test12_CaseInsensitiveCollisions();
  Test13_RawAndDeflateRead();
  Test14_InlinePrefixPhysicalBoundary();
  Test15_StreamingAndSeek();
  Test16_ConcurrentAccess();
  Test17_LargeEntriesAnd64BitArchive();
  Test18_MissingRequiredPacksAndNoPatchDependency();
  Test19_LocalPathDirectoryMountParity();

  if (gFailures == 0) {
    std::cout << "[CrossDaysProviderTests] ALL 19 TEST SUITES PASSED\n";
    return 0;
  }
  std::cerr << "[CrossDaysProviderTests] FAILED: " << gFailures
            << " assertion(s)\n";
  return 1;
}
