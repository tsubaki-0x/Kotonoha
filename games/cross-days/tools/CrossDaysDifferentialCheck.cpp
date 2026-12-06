#include <CrossDays/CrossDaysAssetProvider.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace CrossDays;

// Minimal self-contained SHA-256 (FIPS 180-4) used exclusively to compute
// canonical per-archive entry digests for 1-to-1 differential verification
// against the Python oracle without exporting any commercial payloads.
class Sha256 final {
public:
  void Update(const std::uint8_t *data, std::size_t len) {
    for (std::size_t i = 0; i < len; ++i) {
      buf_[bufLen_++] = data[i];
      totalBits_ += 8u;
      if (bufLen_ == 64u) {
        Transform(buf_.data());
        bufLen_ = 0u;
      }
    }
  }

  void Update(const std::string &s) {
    Update(reinterpret_cast<const std::uint8_t *>(s.data()), s.size());
  }

  std::string FinalHex() {
    const std::uint64_t bitLen = totalBits_;
    buf_[bufLen_++] = 0x80u;
    if (bufLen_ > 56u) {
      while (bufLen_ < 64u)
        buf_[bufLen_++] = 0u;
      Transform(buf_.data());
      bufLen_ = 0u;
    }
    while (bufLen_ < 56u)
      buf_[bufLen_++] = 0u;
    for (int i = 7; i >= 0; --i)
      buf_[bufLen_++] = static_cast<std::uint8_t>((bitLen >> (i * 8)) & 0xffu);
    Transform(buf_.data());

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64u);
    for (std::uint32_t word : state_) {
      for (int shift = 28; shift >= 0; shift -= 4)
        out.push_back(kHex[(word >> shift) & 0xfu]);
    }
    return out;
  }

private:
  static std::uint32_t Rotr(std::uint32_t x, std::uint32_t n) noexcept {
    return (x >> n) | (x << (32u - n));
  }

  void Transform(const std::uint8_t block[64]) {
    static constexpr std::uint32_t k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
        0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
        0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
        0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
        0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
        0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
        0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
        0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
        0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
        0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
        0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

    std::uint32_t w[64]{};
    for (int i = 0; i < 16; ++i) {
      w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24u) |
             (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16u) |
             (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8u) |
             static_cast<std::uint32_t>(block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      const std::uint32_t s0 =
          Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const std::uint32_t s1 =
          Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    std::uint32_t a = state_[0];
    std::uint32_t b = state_[1];
    std::uint32_t c = state_[2];
    std::uint32_t d = state_[3];
    std::uint32_t e = state_[4];
    std::uint32_t f = state_[5];
    std::uint32_t g = state_[6];
    std::uint32_t h = state_[7];

    for (int i = 0; i < 64; ++i) {
      const std::uint32_t s1 = Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25);
      const std::uint32_t ch = (e & f) ^ ((~e) & g);
      const std::uint32_t t1 = h + s1 + ch + k[i] + w[i];
      const std::uint32_t s0 = Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22);
      const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const std::uint32_t t2 = s0 + maj;
      h = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }

    state_[0] += a;
    state_[1] += b;
    state_[2] += c;
    state_[3] += d;
    state_[4] += e;
    state_[5] += f;
    state_[6] += g;
    state_[7] += h;
  }

  std::array<std::uint32_t, 8> state_ = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u,
                                         0xa54ff53au, 0x510e527fu, 0x9b05688cu,
                                         0x1f83d9abu, 0x5be0cd19u};
  std::array<std::uint8_t, 64> buf_{};
  std::size_t bufLen_ = 0u;
  std::uint64_t totalBits_ = 0u;
};

std::string BytesToHex(const std::vector<std::uint8_t> &bytes) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(bytes.size() * 2u);
  for (std::uint8_t b : bytes) {
    out.push_back(kHex[(b >> 4u) & 0xfu]);
    out.push_back(kHex[b & 0xfu]);
  }
  return out;
}

std::string JsonEscape(const std::string &s) {
  std::string out;
  out.reserve(s.size() + 4u);
  for (char ch : s) {
    if (ch == '\\' || ch == '"')
      out.push_back('\\');
    out.push_back(ch);
  }
  return out;
}

std::string SignatureTag(const std::vector<std::uint8_t> &head) {
  if (head.size() >= 8u && head[0] == 0x89u && head[1] == 'P' &&
      head[2] == 'N' && head[3] == 'G')
    return "PNG";
  if (head.size() >= 4u && head[0] == 'O' && head[1] == 'g' && head[2] == 'g' &&
      head[3] == 'S')
    return "OGG";
  if (head.size() >= 4u && head[0] == 0x30u && head[1] == 0x26u &&
      head[2] == 0xb2u && head[3] == 0x75u)
    return "ASF_WMV";
  if (head.size() >= 3u && head[0] == 0xefu && head[1] == 0xbbu &&
      head[2] == 0xbfu)
    return "UTF8_BOM";
  if (head.size() >= 2u && head[0] == '[' && head[1] >= 0x20u &&
      head[1] <= 0x7eu)
    return "TEXT_BRACKET";
  return "BINARY";
}

} // namespace

// Read-only metadata-only differential validator for Cross Days' 21 retail GPKs.
// Computes canonical per-archive SHA-256 digests over all 74,742 individual
// index entries (exact order, normalizedPath, offset, stored, original, mode,
// inlinePrefix) to prove 1-to-1 correspondence with the Python oracle, and
// performs bounded stratified body/stream checks without exporting data.
int main(int argc, char **argv) {
  if (argc < 2) {
    std::cerr << "Usage: CrossDaysDifferentialCheck <retail-dir-or-packs>\n";
    return 2;
  }

  const std::filesystem::path retailDir(argv[1]);
  StkPidxError error;
  auto provider =
      CrossDaysAssetProvider::CreateFromRetailDirectory(retailDir, &error);
  if (!provider) {
    std::cerr << "Failed to mount Cross Days retail packs: " << error.message
              << " (status=" << static_cast<int>(error.status) << ")\n";
    return 1;
  }

  const auto &store = provider->store();
  std::uint64_t totalBytes = 0u;
  std::size_t fullBodyReads = 0u;
  std::size_t partialBodyReads = 0u;
  std::size_t streamChecks = 0u;
  std::size_t bodyFailures = 0u;
  std::map<std::string, std::size_t> sigCounts;
  Sha256 globalDigest;

  std::cout << "{\n";
  std::cout << "  \"gpk_count\": " << store.PackCount() << ",\n";
  std::cout << "  \"total_indexed_entries\": " << store.TotalEntryCount()
            << ",\n";
  std::cout << "  \"archives\": [\n";

  const auto &packs = store.Packs();
  for (std::size_t p = 0; p < packs.size(); ++p) {
    const auto &pack = packs[p];
    const auto &arc = *pack.archive;
    const auto &idx = arc.Index();
    totalBytes += arc.ArchiveSize();

    // Canonical per-entry digest: exact order + every structural field.
    Sha256 archiveDigest;
    for (std::size_t i = 0; i < idx.Size(); ++i) {
      const auto &e = idx.Entries()[i];
      const std::string line =
          std::to_string(i) + "|" + e.logicalPath + "|" +
          std::to_string(e.physicalOffset) + "|" +
          std::to_string(e.storedLength) + "|" +
          std::to_string(e.originalLength) + "|" +
          (e.IsDeflate() ? "DFLT" : "RAW") + "|" +
          std::to_string(e.inlinePrefix.size()) + "|" +
          BytesToHex(e.inlinePrefix) + "\n";
      archiveDigest.Update(line);
    }
    const std::string entryDigestHex = archiveDigest.FinalHex();
    globalDigest.Update(pack.descriptor.filename + ":" + entryDigestHex + "\n");

    // Stratified body coverage per pack: first, middle, and last entry, plus
    // every entry for small packs (<= 16 entries, i.e., Ini.GPK and Se.GPK).
    std::vector<std::size_t> sampleIndices;
    if (idx.Size() <= 16u) {
      for (std::size_t i = 0; i < idx.Size(); ++i)
        sampleIndices.push_back(i);
    } else {
      sampleIndices.push_back(0u);
      sampleIndices.push_back(idx.Size() / 2u);
      sampleIndices.push_back(idx.Size() - 1u);
    }
    std::map<std::size_t, bool> coveredInline;
    for (std::size_t i : sampleIndices)
      coveredInline[idx.Entries()[i].inlinePrefix.size()] = true;
    for (std::size_t i = 0; i < idx.Size(); ++i) {
      const std::size_t inl = idx.Entries()[i].inlinePrefix.size();
      if (!coveredInline[inl]) {
        sampleIndices.push_back(i);
        coveredInline[inl] = true;
      }
    }

    for (std::size_t ei : sampleIndices) {
      const auto &entry = idx.Entries()[ei];
      const std::string logical =
          pack.descriptor.logicalRoot + "/" + entry.logicalPath;
      StkPidxError ioErr;
      constexpr std::uint64_t kFullThreshold = 1024u * 1024u;
      if (entry.LogicalLength() <= kFullThreshold) {
        std::vector<std::uint8_t> full;
        if (!arc.ReadEntry(ei, &full, &ioErr) ||
            full.size() != entry.LogicalLength()) {
          ++bodyFailures;
          continue;
        }
        ++fullBodyReads;
        ++sigCounts[SignatureTag(full)];

        if (full.size() >= 16u) {
          std::vector<std::uint8_t> slice;
          if (!provider->readRange(logical, 2u, 12u, &slice, &ioErr) ||
              slice != std::vector<std::uint8_t>(full.begin() + 2,
                                                 full.begin() + 14)) {
            ++bodyFailures;
          }
        }
        if (entry.IsRaw() && full.size() >= 32u) {
          auto st = provider->openStream(logical);
          if (!st || st->size() != full.size() || !st->seek(3u)) {
            ++bodyFailures;
          } else {
            std::vector<Uint8> sbuf(24u);
            if (st->read(sbuf.data(), sbuf.size()) != sbuf.size() ||
                std::memcmp(sbuf.data(), full.data() + 3u, sbuf.size()) != 0) {
              ++bodyFailures;
            } else {
              ++streamChecks;
            }
          }
        }
      } else {
        std::vector<std::uint8_t> head, tail;
        const bool okHead = arc.ReadEntryRange(ei, 0u, 4096u, &head, &ioErr);
        const bool okTail = arc.ReadEntryRange(ei, entry.LogicalLength() - 64u,
                                               64u, &tail, &ioErr);
        if (!okHead || !okTail || head.size() != 4096u || tail.size() != 64u) {
          ++bodyFailures;
          continue;
        }
        ++partialBodyReads;
        ++sigCounts[SignatureTag(head)];

        auto st = provider->openStream(logical);
        if (!st || st->size() != entry.LogicalLength() ||
            !st->seek(entry.LogicalLength() - 64u)) {
          ++bodyFailures;
        } else {
          std::vector<Uint8> sTail(64u);
          if (st->read(sTail.data(), sTail.size()) != 64u || sTail != tail)
            ++bodyFailures;
          else
            ++streamChecks;
        }
      }
    }

    std::cout << "    {\"filename\": \"" << JsonEscape(pack.descriptor.filename)
              << "\", \"archive_bytes\": " << arc.ArchiveSize()
              << ", \"encoded_index_bytes\": " << arc.EncodedIndexBytes()
              << ", \"decoded_index_bytes\": " << arc.DecodedIndexBytes()
              << ", \"entry_count\": " << idx.Size()
              << ", \"raw_count\": " << idx.RawCount()
              << ", \"dflt_count\": " << idx.DeflateCount()
              << ", \"terminator_present\": "
              << (idx.TerminatorPresent() ? "true" : "false")
              << ", \"entries_sha256\": \"" << entryDigestHex << "\"}"
              << (p + 1u < packs.size() ? "," : "") << "\n";
  }

  const std::size_t testedBodies = fullBodyReads + partialBodyReads;
  const std::size_t untestedBodies =
      store.TotalEntryCount() >= testedBodies
          ? store.TotalEntryCount() - testedBodies
          : 0u;

  std::cout << "  ],\n";
  std::cout << "  \"all_entries_sha256\": \"" << globalDigest.FinalHex()
            << "\",\n";
  std::cout << "  \"total_bytes\": " << totalBytes << ",\n";
  std::cout << "  \"body_coverage\": {\n";
  std::cout << "    \"full_reads\": " << fullBodyReads << ",\n";
  std::cout << "    \"partial_reads\": " << partialBodyReads << ",\n";
  std::cout << "    \"stream_seek_checks\": " << streamChecks << ",\n";
  std::cout << "    \"untested_bodies\": " << untestedBodies << ",\n";
  std::cout << "    \"failures\": " << bodyFailures << "\n";
  std::cout << "  },\n";
  std::cout << "  \"observed_signatures\": {";
  bool firstSig = true;
  for (const auto &[k, v] : sigCounts) {
    if (!firstSig)
      std::cout << ", ";
    firstSig = false;
    std::cout << "\"" << k << "\": " << v;
  }
  std::cout << "}\n";
  std::cout << "}\n";

  return bodyFailures == 0u ? 0 : 1;
}
