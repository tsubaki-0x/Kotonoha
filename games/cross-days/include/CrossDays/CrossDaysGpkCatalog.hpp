#pragma once

#include <CrossDays/StkPidxIndex.hpp>
#include <Kotonoha/Filesystem/IMount.hpp>

#include <array>
#include <cstddef>
#include <string>
#include <vector>

namespace CrossDays {

struct CrossDaysGpkDescriptor {
  std::string filename;
  std::string logicalRoot;
  bool required = true;
};

class CrossDaysGpkCatalog final {
public:
  static constexpr std::size_t kRetailPackCount = 21u;

  // Canonical 21 original Japanese retail Cross Days packs.
  // Explicitly excludes Ex01.gpk, modified Ini.gpk, SysENGMenu.dll, and
  // CrossDaysENG.exe (REQ-001 / L-0064).
  static const std::array<CrossDaysGpkDescriptor, kRetailPackCount> &
  RetailPacks();

  static std::vector<CrossDaysGpkDescriptor> RetailPackList();

  // Resolves the exact pack entry name inside an IMount directory (with
  // case-insensitive matching while rejecting ambiguous duplicate casings).
  static bool ResolvePackInMount(const Kotonoha::Filesystem::IMount &mount,
                                 std::string_view baseDirectory,
                                 std::string_view expectedFilename,
                                 std::string *resolvedPath,
                                 StkPidxError *error);
};

} // namespace CrossDays
