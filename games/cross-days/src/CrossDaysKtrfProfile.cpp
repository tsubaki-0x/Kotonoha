#include <CrossDays/CrossDaysKtrfProfile.hpp>

extern "C" {
#include <Kotonoha/parsers/KtrfTyped.h>
}

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace CrossDays {
namespace {

constexpr const char *kProfileId = "overflow.cross-days";
constexpr const char *kProfileVersion = "1.0.0";
constexpr const char *kSceneScheme = "overflow.cross-days:scene-key";
constexpr const char *kSceneMediaType = "application/x-overflow-ors";
constexpr const char *kHookContract = "overflow.cross-days.callback/1.0.0";
constexpr const char *kHookSymbolPrefix = "overflow.cross-days:";
constexpr const char *kNewGameEntry = "cd:entry:new-game";
constexpr const char *kAssetExtension = ".ORS";
constexpr const char *kSessionPrefix = "cd:var:session:";
constexpr const char *kGlobalPrefix = "cd:var:global:";
constexpr const char *kInternalPrefix = "cd:var:internal:";
constexpr const char *kRouteSymbol = "ROOT";
constexpr const char *kSceneSymbol = "SCENE";
constexpr const char *kChoiceResultSymbol = "choice_result";

constexpr std::uint32_t kRetailNodes = 1694u;
constexpr std::uint32_t kRetailResources = 1694u;
constexpr std::uint32_t kRetailChoices = 128u;
constexpr std::uint32_t kRetailHooks = 2u;
constexpr std::uint32_t kRetailEndings = 23u;
constexpr std::uint32_t kCountedScriptMax = 1679u;
constexpr std::int64_t kPendingChoice = -2;
constexpr std::uint32_t kMaxDispatchHops = 64u;

int Fail(Kotonoha_KtrfError *error, Kotonoha_KtrfErrorCode code,
         const char *format, ...) {
  if (error != nullptr) {
    va_list args;
    error->code = code;
    va_start(args, format);
#if defined(_MSC_VER)
    _vsnprintf_s(error->message, sizeof(error->message), _TRUNCATE, format,
                 args);
#else
    std::vsnprintf(error->message, sizeof(error->message), format, args);
#endif
    va_end(args);
    error->message[sizeof(error->message) - 1u] = '\0';
  }
  return 0;
}

std::uint32_t SectionCount(const Kotonoha_KtrfDocument *document,
                           const char type[4]) {
  const Kotonoha_KtrfSection *section =
      Kotonoha_KtrfFindSection(document, type);
  return section != nullptr ? section->item_count : 0u;
}

int StringEquals(const Kotonoha_KtrfDocument *document,
                 std::uint32_t stringIndex, const char *expected,
                 Kotonoha_KtrfError *error) {
  const char *data = nullptr;
  size_t size = 0u;
  const size_t expectedSize = std::strlen(expected);
  if (!Kotonoha_KtrfGetString(document, stringIndex, &data, &size, error))
    return -1;
  return size == expectedSize &&
                 (size == 0u || std::memcmp(data, expected, size) == 0)
             ? 1
             : 0;
}

int StringStartsWith(const Kotonoha_KtrfDocument *document,
                     std::uint32_t stringIndex, const char *prefix,
                     Kotonoha_KtrfError *error) {
  const char *data = nullptr;
  size_t size = 0u;
  const size_t prefixSize = std::strlen(prefix);
  if (!Kotonoha_KtrfGetString(document, stringIndex, &data, &size, error))
    return -1;
  return size >= prefixSize && (prefixSize == 0u ||
                                std::memcmp(data, prefix, prefixSize) == 0)
             ? 1
             : 0;
}

int FindEntry(const Kotonoha_KtrfDocument *document, const char *id,
              std::uint32_t *entryIndex, Kotonoha_KtrfError *error) {
  const std::uint32_t count = SectionCount(document, "ENTR");
  for (std::uint32_t i = 0u; i < count; ++i) {
    Kotonoha_KtrfEntryPoint entry{};
    if (!Kotonoha_KtrfGetEntryPoint(document, i, &entry, error))
      return 0;
    const int equal = StringEquals(document, entry.id_str, id, error);
    if (equal < 0)
      return 0;
    if (equal != 0) {
      *entryIndex = i;
      return 1;
    }
  }
  return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
              "Cross Days KTRF entry point '%s' is missing", id);
}

int ValidateSceneKey(const char *sceneKey, size_t length,
                     Kotonoha_KtrfError *error) {
  if (sceneKey == nullptr || length < 7u) {
    return Fail(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                "Cross Days KTRF scene-key is empty or too short");
  }
  const auto isDigit = [](char c) { return c >= '0' && c <= '9'; };
  const auto isValidChar = [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') || c == '-' || c == '_';
  };
  if (!isDigit(sceneKey[0]) || !isDigit(sceneKey[1]) || sceneKey[2] != '/') {
    return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                "Cross Days scene-key must start with DD/");
  }
  for (size_t i = 3u; i < length; ++i) {
    if (!isValidChar(sceneKey[i])) {
      return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                  "Cross Days scene-key contains invalid character");
    }
  }
  return 1;
}

int ValidateDocumentImpl(const Kotonoha_KtrfDocument *document,
                         std::uint32_t *newGameEntry,
                         Kotonoha_KtrfError *error, bool strictRetail) {
  if (document == nullptr || newGameEntry == nullptr) {
    return Fail(error, KOTONOHA_KTRF_ERROR_ARGUMENT,
                "Cross Days KTRF profile validation argument is null");
  }
  if (!Kotonoha_KtrfValidateTypedCore(document, error))
    return 0;

  Kotonoha_KtrfMeta meta{};
  if (!Kotonoha_KtrfGetMeta(document, &meta, error))
    return 0;

  int equal = StringEquals(document, meta.profile_id_str, kProfileId, error);
  if (equal <= 0) {
    return equal < 0 ? 0
                     : Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                            "KTRF profile is not %s", kProfileId);
  }
  equal =
      StringEquals(document, meta.profile_version_str, kProfileVersion, error);
  if (equal <= 0) {
    return equal < 0 ? 0
                     : Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                            "unsupported Cross Days KTRF profile version");
  }

  const std::uint32_t nodeCount = SectionCount(document, "NODE");
  const std::uint32_t rsrcCount = SectionCount(document, "RSRC");
  const std::uint32_t choiceCount = SectionCount(document, "CHOI");
  const std::uint32_t hookCount = SectionCount(document, "HOOK");
  const std::uint32_t endingCount = SectionCount(document, "ENDG");

  if (nodeCount == 0u || rsrcCount == 0u) {
    return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                "Cross Days KTRF document must contain at least one scene");
  }

  if (strictRetail) {
    if (nodeCount != kRetailNodes || rsrcCount != kRetailResources ||
        choiceCount != kRetailChoices || hookCount != kRetailHooks ||
        endingCount != kRetailEndings) {
      return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                  "Cross Days strict retail KTRF inventory mismatch");
    }
  }

  if (!FindEntry(document, kNewGameEntry, newGameEntry, error))
    return 0;

  std::uint32_t sceneNodes = 0u;
  for (std::uint32_t i = 0u; i < nodeCount; ++i) {
    Kotonoha_KtrfNode node{};
    if (!Kotonoha_KtrfGetNode(document, i, &node, error))
      return 0;
    const int isScene =
        StringEquals(document, node.kind_str, "ktrf:scene", error);
    if (isScene < 0)
      return 0;
    const int isDispatcher =
        StringEquals(document, node.kind_str, "ktrf:dispatcher", error);
    if (isDispatcher < 0)
      return 0;

    if (isScene != 0) {
      if (node.resource_count != 1u) {
        return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                    "Cross Days KTRF scene node %u has %u resources", i,
                    node.resource_count);
      }
      std::uint32_t resourceIndex = KOTONOHA_KTRF_NULL_INDEX;
      Kotonoha_KtrfResource resource{};
      if (!Kotonoha_KtrfGetNodeResource(document, i, 0u, &resourceIndex,
                                        error) ||
          !Kotonoha_KtrfGetResource(document, resourceIndex, &resource, error)) {
        return 0;
      }
      const int schemeOk =
          StringEquals(document, resource.scheme_str, kSceneScheme, error);
      if (schemeOk < 0)
        return 0;
      const int mediaOk = StringEquals(document, resource.media_type_str,
                                       kSceneMediaType, error);
      if (mediaOk < 0)
        return 0;
      if (schemeOk == 0 || mediaOk == 0 ||
          (resource.flags &
           (KOTONOHA_KTRF_RSRC_REQUIRED | KOTONOHA_KTRF_RSRC_HAS_REQUIRED)) !=
              (KOTONOHA_KTRF_RSRC_REQUIRED | KOTONOHA_KTRF_RSRC_HAS_REQUIRED)) {
        return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                    "Cross Days KTRF scene resource %u is malformed",
                    resourceIndex);
      }
      const char *keyData = nullptr;
      size_t keyLen = 0u;
      if (!Kotonoha_KtrfGetString(document, resource.value_str, &keyData,
                                  &keyLen, error) ||
          !ValidateSceneKey(keyData, keyLen, error)) {
        return 0;
      }
      ++sceneNodes;
    } else if (isDispatcher != 0) {
      if (node.resource_count != 0u) {
        return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                    "Cross Days KTRF dispatcher node %u owns resources", i);
      }
    } else {
      return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                  "Cross Days KTRF node %u has unsupported kind", i);
    }
  }
  if (sceneNodes == 0u) {
    return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                "Cross Days KTRF document has zero scene nodes");
  }

  for (std::uint32_t i = 0u; i < hookCount; ++i) {
    Kotonoha_KtrfHook hook{};
    if (!Kotonoha_KtrfGetHook(document, i, &hook, error))
      return 0;
    const int symbolOk =
        StringStartsWith(document, hook.symbol_str, kHookSymbolPrefix, error);
    if (symbolOk < 0)
      return 0;
    const int contractOk =
        StringEquals(document, hook.contract_str, kHookContract, error);
    if (contractOk < 0)
      return 0;
    if (symbolOk == 0 || contractOk == 0) {
      return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                  "Cross Days KTRF hook %u is malformed", i);
    }
  }

  std::uint32_t endingMask = 0u;
  for (std::uint32_t i = 0u; i < endingCount; ++i) {
    Kotonoha_KtrfEnding ending{};
    if (!Kotonoha_KtrfGetEnding(document, i, &ending, error))
      return 0;
    if (!ending.has_code || ending.code.kind != KOTONOHA_KTRF_SCALAR_INT64) {
      return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                  "Cross Days KTRF ending %u lacks int64 code", i);
    }
    const std::int64_t code = ending.code.as.int64_value;
    if (code < 0 || code >= static_cast<std::int64_t>(kRetailEndings)) {
      return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                  "Cross Days KTRF ending code out of range: %lld",
                  static_cast<long long>(code));
    }
    const std::uint32_t bit = UINT32_C(1) << static_cast<std::uint32_t>(code);
    if ((endingMask & bit) != 0u) {
      return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                  "duplicate Cross Days KTRF ending code: %lld",
                  static_cast<long long>(code));
    }
    endingMask |= bit;
  }
  if (strictRetail &&
      endingMask != ((UINT32_C(1) << kRetailEndings) - 1u)) {
    return Fail(error, KOTONOHA_KTRF_ERROR_FORMAT,
                "Cross Days KTRF ending catalog (0..22) is incomplete");
  }

  return 1;
}

int ValidateGenericDocument(const Kotonoha_KtrfDocument *document,
                            std::uint32_t *newGameEntry,
                            Kotonoha_KtrfError *error) {
  return ValidateDocumentImpl(document, newGameEntry, error, false);
}

int ValidateStrictRetailDocument(const Kotonoha_KtrfDocument *document,
                                 std::uint32_t *newGameEntry,
                                 Kotonoha_KtrfError *error) {
  return ValidateDocumentImpl(document, newGameEntry, error, true);
}

} // namespace

const Kotonoha_KtrfProfileConfig &CrossDaysKtrfProfile() {
  static const Kotonoha_KtrfProfileConfig profile = {
      &ValidateGenericDocument,
      kMaxDispatchHops,
  };
  return profile;
}

const Kotonoha_KtrfProfileConfig &CrossDaysKtrfStrictRetailProfile() {
  static const Kotonoha_KtrfProfileConfig profile = {
      &ValidateStrictRetailDocument,
      kMaxDispatchHops,
  };
  return profile;
}

const CrossDaysKtrfRuntimeConfig &CrossDaysKtrfRuntimeProfile() {
  static const CrossDaysKtrfRuntimeConfig config = {
      &ValidateSceneKey,
      kProfileId,
      kProfileVersion,
      kSceneScheme,
      kSceneMediaType,
      kHookSymbolPrefix,
      kHookContract,
      kNewGameEntry,
      kAssetExtension,
      kSessionPrefix,
      kGlobalPrefix,
      kInternalPrefix,
      kRouteSymbol,
      kSceneSymbol,
      kChoiceResultSymbol,
      kPendingChoice,
      kRetailEndings,
      kRetailHooks,
      kCountedScriptMax,
  };
  return config;
}

int CrossDaysComputeEpisode(int route, int scene) noexcept {
  // Exact match to REF-DLL-ROUTE-385K _GetStory@4 (0x10002e40).
  switch (route) {
  case 0:
    return 1;
  case 1:
  case 2:
    return 2;
  case 3:
    return (scene == 3) ? 3 : 2;
  case 4:
  case 5:
  case 6:
  case 7:
  case 8:
  case 9:
  case 10:
  case 11:
  case 12:
  case 13:
  case 14:
  case 15:
  case 16:
  case 17:
  case 18:
  case 19:
  case 22:
  case 24:
  case 25:
  case 26:
  case 27:
    return 3;
  case 20:
  case 21:
  case 23:
  case 28:
  case 29:
  case 30:
    return 4;
  default:
    return 0;
  }
}

} // namespace CrossDays
