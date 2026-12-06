#pragma once

#include <CrossDays/CrossDaysOrsParser.hpp>
#include <Kotonoha/localization/Translation.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace CrossDays {

enum class LocalizationSlot : std::uint8_t {
  Text = 0,
  Speaker,
  Choice0,
  Choice1,
  Event
};

enum class LocalizationIssueKind : std::uint8_t {
  Missing = 0,
  BlankContextualOverride,
  MalformedEntry,
  IdenticalToJapaneseSource
};

struct LocalizationIssue {
  LocalizationIssueKind kind = LocalizationIssueKind::Missing;
  int nodeId = -1;
  std::size_t eventOrdinal = 0;
  LocalizationSlot slot = LocalizationSlot::Text;
  std::string key;
  std::string message;
};

struct LocalizationCoverageReport {
  std::size_t totalChecked = 0;
  std::size_t translated = 0;
  std::size_t contextualHits = 0;
  std::size_t literalHits = 0;
  std::size_t globalNodoHits = 0;
  std::size_t missing = 0;
  std::size_t blankOverrides = 0;
  std::size_t malformed = 0;
  std::size_t identicalToSource = 0;
  std::vector<LocalizationIssue> issues;

  bool Complete() const noexcept {
    return missing == 0u && blankOverrides == 0u && malformed == 0u;
  }
};

struct LocalizationLookupResult {
  std::string text;
  bool translated = false;
  bool usedContextualKey = false;
  bool usedGlobalFallback = false;
  bool hasDiagnosticError = false;
  LocalizationIssueKind diagnosticKind = LocalizationIssueKind::Missing;
  std::string diagnosticMessage;
};

// Future-compatible translation pack descriptor (JSON or future translation GPK
// backend). Keeps UI locale (REQ-001) strictly independent from narrative
// translation locale (REQ-004).
enum class TranslationPackFormat : std::uint8_t {
  NoneNativeJapanese = 0,
  KotonohaJson,
  FutureCompatibleGpk
};

struct CrossDaysTranslationPackDescriptor {
  TranslationPackFormat format = TranslationPackFormat::NoneNativeJapanese;
  std::string localeCode; // e.g. "", "ja", "en", "pt-BR", "es", "ru", "zh-Hans"
  std::string sourcePath;
  std::string schemaVersion = "cross-days-loc-v1";
};

struct LocalizationSourceItem {
  int nodeId = -1;
  std::size_t eventOrdinal = 0;
  LocalizationSlot slot = LocalizationSlot::Text;
  std::string canonicalJapanese;
};

// Universal localization coordinator for Cross Days (REQ-004).
// Wraps Kotonoha::Translation with:
//  - Canonical Japanese as immutable reference when narrative translation is
//    unselected or disabled.
//  - KTRF-compatible non-negative integer node IDs + "nodo" global fallback.
//  - Distinct contextual keys (@ors:<ordinal>:text|speaker|choice0|choice1|event)
//    so repeated identical Japanese phrases never collide.
//  - Independent UI locale (REQ-001) vs narrative locale (REQ-004).
//  - Explicit missing / blank / malformed diagnostics (zero silent corruption).
class CrossDaysLocalization final {
public:
  CrossDaysLocalization();

  // Independent UI locale (REQ-001, defaults to "en" for integrated English UI)
  // vs narrative locale (REQ-004, defaults to "" / "ja" preserving canonical JP).
  void SetUiLocale(std::string localeCode) { uiLocale_ = std::move(localeCode); }
  const std::string &UiLocale() const noexcept { return uiLocale_; }

  const std::string &NarrativeLocale() const noexcept {
    return descriptor_.localeCode;
  }
  bool HasNarrativeTranslation() const noexcept {
    return narrativeActive_ ||
           (debugDictionary_ && !debugDictionary_->getSections().empty());
  }
  const CrossDaysTranslationPackDescriptor &Descriptor() const noexcept {
    return descriptor_;
  }

  // Resets narrative localization to native canonical Japanese.
  void ClearNarrativeTranslation();

  // Loads a Kotonoha::Translation JSON dictionary via Kotonoha::Translation::load
  // and validates UTF-8 / non-NUL / structural integrity.
  bool LoadJsonFile(const std::string &path, std::string localeCode,
                    std::string *errorOut = nullptr);

  // Attaches an already-populated Kotonoha::Translation dictionary (e.g.
  // synthetic tests or future translation-GPK adapter).
  bool AttachDictionary(Kotonoha::Translation dictionary,
                        CrossDaysTranslationPackDescriptor descriptor,
                        std::string *errorOut = nullptr);

  const Kotonoha::Translation &Dictionary() const noexcept {
    return debugDictionary_ ? *debugDictionary_ : dictionary_;
  }
  Kotonoha::Translation &MutableDictionary() noexcept {
    return debugDictionary_ ? *debugDictionary_ : dictionary_;
  }
  // The DEV editor and native ORS playback must use the same dictionary.
  void BindDebugDictionary(Kotonoha::Translation &dictionary);

  // Formats canonical contextual key: "@ors:<ordinal>:<slot>".
  static std::string ContextKey(std::size_t eventOrdinal,
                                LocalizationSlot slot);
  static const char *SlotName(LocalizationSlot slot) noexcept;

  // Deterministic KTRF-compatible non-negative node ID derived from a script
  // path (order-independent placeholder until R5 produces cross-days.ktnroute).
  static int DeriveDeterministicNodeId(std::string_view scriptLogicalPath);
  static std::string NormalizeScriptKey(std::string_view scriptLogicalPath);

  // Registers a script path in the provisional ID table with explicit collision
  // detection (returns false if two distinct canonical script keys ever hash to
  // the same provisional ID).
  bool RegisterProvisionalScriptId(std::string_view scriptLogicalPath,
                                   int *outProvisionalId = nullptr,
                                   std::string *errorOut = nullptr);

  // Future KTRF migration binding (REQ-003): binds a definitive cross-days.ktnroute
  // node ID to an existing script key so lookups check definitive KTRF nodeId
  // first and fall back transparently to its provisional ID without invalidating
  // previously authored translations.
  bool BindKtrfMigrationId(std::string_view scriptLogicalPath, int ktrfNodeId,
                           std::string *errorOut = nullptr);

#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
  // A replacement graph may reuse physical node indices for different ORS.
  // Keep the original translation section identity per script, adding only
  // validated provisional identities for newly introduced scripts.
  bool AdoptDebugScriptIdentities(const CrossDaysLocalization &replacement,
                                  std::string *errorOut = nullptr);
#endif

  // Resolves effective node ID (definitive KTRF ID if bound, else deterministic
  // provisional ID).
  int ResolveEffectiveNodeId(std::string_view scriptLogicalPath) const;

  // Resolves localized text for a given KTRF node ID, ORS event ordinal, slot,
  // and canonical Japanese reference.
  // Precedence when narrative translation is active:
  //   1. section[nodeId]["@ors:<ordinal>:<slot>"] (contextual; blank = error)
  //   2. section[nodeId][canonicalJapanese]       (node literal)
  //   3. section["nodo"][canonicalJapanese]       (global fallback)
  //   4. fallback to canonicalJapanese with explicit diagnostic flag
  // When no narrative translation is active, returns canonicalJapanese verbatim.
  LocalizationLookupResult Resolve(int nodeId, std::size_t eventOrdinal,
                                   LocalizationSlot slot,
                                   std::string_view canonicalJapanese) const;

  // Extracts all localizable dialogue & choice items from a parsed ORS script.
  static std::vector<LocalizationSourceItem> ExtractSources(
      const OrsScript &script, int nodeId, bool includeSpeakers = false);

  // Validates dictionary coverage and structural compatibility against a set of
  // canonical Japanese source items.
  LocalizationCoverageReport ValidateCoverage(
      const std::vector<LocalizationSourceItem> &sources) const;

private:
  std::string uiLocale_ = "en";
  bool narrativeActive_ = false;
  CrossDaysTranslationPackDescriptor descriptor_;
  Kotonoha::Translation dictionary_;
  Kotonoha::Translation *debugDictionary_ = nullptr;
  // Order-independent provisional ID table with collision detection & KTRF
  // migration bindings (provisionalId -> canonicalScriptKey, ktrfId -> provisionalId).
  std::unordered_map<int, std::string> provisionalIdToScript_;
  std::unordered_map<std::string, int> scriptToKtrfId_;
  std::unordered_map<int, int> ktrfIdToProvisionalId_;
};

} // namespace CrossDays
