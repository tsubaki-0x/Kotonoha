#pragma once

#include <cstddef>
#include <cstdint>

extern "C" {
#include <Kotonoha/routing/KtrfAdapter.h>
}

namespace CrossDays {

struct CrossDaysKtrfRuntimeConfig {
  int (*validateSceneKey)(const char *sceneKey, size_t length,
                          Kotonoha_KtrfError *error) = nullptr;
  const char *profileId = nullptr;
  const char *profileVersion = nullptr;
  const char *sceneScheme = nullptr;
  const char *sceneMediaType = nullptr;
  const char *hookSymbolPrefix = nullptr;
  const char *hookContract = nullptr;
  const char *newGameEntryId = nullptr;
  const char *assetExtension = nullptr;
  const char *sessionVariablePrefix = nullptr;
  const char *globalVariablePrefix = nullptr;
  const char *internalVariablePrefix = nullptr;
  const char *routeSymbol = nullptr;
  const char *sceneSymbol = nullptr;
  const char *choiceResultSymbol = nullptr;
  std::int64_t pendingChoiceValue = -2;
  std::uint32_t expectedEndings = 23u;
  std::uint32_t expectedHooks = 2u;
  std::uint32_t countedScriptMax = 1679u;
};

// Generic overflow.cross-days profile validator: accepts both the complete
// 31-route retail KTRF (1,694 nodes / 23 endings) and valid synthetic test
// KTRF documents conforming to the overflow.cross-days schema.
const Kotonoha_KtrfProfileConfig &CrossDaysKtrfProfile();

// Strict retail inventory validator: additionally enforces the exact full
// 31-route Cross Days retail inventory extracted from REF-DLL-ROUTE-385K
// (1,694 scene nodes, 128 choices, 23 endings 0..22, 2 hooks).
const Kotonoha_KtrfProfileConfig &CrossDaysKtrfStrictRetailProfile();

const CrossDaysKtrfRuntimeConfig &CrossDaysKtrfRuntimeProfile();

// Exact _GetStory@4 episode mapping from REF-DLL-ROUTE-385K (0x10002e40).
int CrossDaysComputeEpisode(int route, int scene) noexcept;

} // namespace CrossDays
