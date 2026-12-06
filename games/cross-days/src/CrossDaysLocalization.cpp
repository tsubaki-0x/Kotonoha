#include <CrossDays/CrossDaysLocalization.hpp>

#include <exception>

namespace CrossDays {
namespace {

bool ContainsInvalidUtf8OrNul(std::string_view s) noexcept {
  const auto *p = reinterpret_cast<const std::uint8_t *>(s.data());
  const std::size_t n = s.size();
  for (std::size_t i = 0u; i < n;) {
    const std::uint8_t c = p[i];
    if (c == 0x00u)
      return true;
    if (c < 0x80u) {
      ++i;
      continue;
    }
    if ((c & 0xe0u) == 0xc0u) {
      if (i + 1u >= n || (p[i + 1u] & 0xc0u) != 0x80u)
        return true;
      const std::uint32_t cp =
          ((c & 0x1fu) << 6u) | (p[i + 1u] & 0x3fu);
      if (cp < 0x80u)
        return true;
      i += 2u;
      continue;
    }
    if ((c & 0xf0u) == 0xe0u) {
      if (i + 2u >= n || (p[i + 1u] & 0xc0u) != 0x80u ||
          (p[i + 2u] & 0xc0u) != 0x80u)
        return true;
      const std::uint32_t cp = ((c & 0x0fu) << 12u) |
                               ((p[i + 1u] & 0x3fu) << 6u) |
                               (p[i + 2u] & 0x3fu);
      if (cp < 0x800u || (cp >= 0xd800u && cp <= 0xdfffu))
        return true;
      i += 3u;
      continue;
    }
    if ((c & 0xf8u) == 0xf0u) {
      if (i + 3u >= n || (p[i + 1u] & 0xc0u) != 0x80u ||
          (p[i + 2u] & 0xc0u) != 0x80u || (p[i + 3u] & 0xc0u) != 0x80u)
        return true;
      const std::uint32_t cp = ((c & 0x07u) << 18u) |
                               ((p[i + 1u] & 0x3fu) << 12u) |
                               ((p[i + 2u] & 0x3fu) << 6u) |
                               (p[i + 3u] & 0x3fu);
      if (cp < 0x10000u || cp > 0x10ffffu)
        return true;
      i += 4u;
      continue;
    }
    return true;
  }
  return false;
}

bool ValidateDictionaryIntegrity(const Kotonoha::Translation &dict,
                                 std::string *errorOut) {
  for (const auto &[section, entries] : dict.getSections()) {
    if (section.empty() || ContainsInvalidUtf8OrNul(section)) {
      if (errorOut != nullptr)
        *errorOut = "Invalid or malformed section name in translation dictionary";
      return false;
    }
    for (const auto &[key, value] : entries) {
      if (key.empty() || ContainsInvalidUtf8OrNul(key)) {
        if (errorOut != nullptr)
          *errorOut = "Empty or invalid UTF-8 key in section '" + section + "'";
        return false;
      }
      if (ContainsInvalidUtf8OrNul(value)) {
        if (errorOut != nullptr)
          *errorOut = "Invalid UTF-8 or embedded NUL in value for key '" + key +
                      "' in section '" + section + "'";
        return false;
      }
    }
  }
  return true;
}

} // namespace

CrossDaysLocalization::CrossDaysLocalization() = default;

void CrossDaysLocalization::BindDebugDictionary(
    Kotonoha::Translation &dictionary) {
  if (narrativeActive_) {
    for (const auto &[section, entries] : dictionary_.getSections())
      for (const auto &[key, value] : entries)
        dictionary.mutableSections()[section][key] = value;
  }
  debugDictionary_ = &dictionary;
}

void CrossDaysLocalization::ClearNarrativeTranslation() {
  narrativeActive_ = false;
  descriptor_ = {};
  MutableDictionary() = Kotonoha::Translation{};
}

bool CrossDaysLocalization::LoadJsonFile(const std::string &path,
                                         std::string localeCode,
                                         std::string *errorOut) {
  if (errorOut != nullptr)
    errorOut->clear();
  if (localeCode.empty() || localeCode == "ja" || localeCode == "jp") {
    ClearNarrativeTranslation();
    return true;
  }

  Kotonoha::Translation loaded;
  try {
    loaded.load(path);
  } catch (const std::exception &ex) {
    if (errorOut != nullptr)
      *errorOut = ex.what();
    return false;
  }

  CrossDaysTranslationPackDescriptor desc;
  desc.format = TranslationPackFormat::KotonohaJson;
  desc.localeCode = std::move(localeCode);
  desc.sourcePath = path;
  return AttachDictionary(std::move(loaded), std::move(desc), errorOut);
}

bool CrossDaysLocalization::AttachDictionary(
    Kotonoha::Translation dictionary,
    CrossDaysTranslationPackDescriptor descriptor, std::string *errorOut) {
  if (errorOut != nullptr)
    errorOut->clear();
  if (!ValidateDictionaryIntegrity(dictionary, errorOut))
    return false;

  if (descriptor.format == TranslationPackFormat::NoneNativeJapanese ||
      descriptor.localeCode.empty() || descriptor.localeCode == "ja" ||
      descriptor.localeCode == "jp") {
    ClearNarrativeTranslation();
    return true;
  }

  MutableDictionary() = std::move(dictionary);
  descriptor_ = std::move(descriptor);
  narrativeActive_ = true;
  return true;
}

const char *CrossDaysLocalization::SlotName(LocalizationSlot slot) noexcept {
  switch (slot) {
  case LocalizationSlot::Text:
    return "text";
  case LocalizationSlot::Speaker:
    return "speaker";
  case LocalizationSlot::Choice0:
    return "choice0";
  case LocalizationSlot::Choice1:
    return "choice1";
  case LocalizationSlot::Event:
    return "event";
  }
  return "text";
}

std::string CrossDaysLocalization::ContextKey(std::size_t eventOrdinal,
                                              LocalizationSlot slot) {
  return "@ors:" + std::to_string(eventOrdinal) + ":" + SlotName(slot);
}

std::string CrossDaysLocalization::NormalizeScriptKey(
    std::string_view scriptLogicalPath) {
  std::string out;
  out.reserve(scriptLogicalPath.size());
  for (char ch : scriptLogicalPath) {
    char c = ch == '\\' ? '/' : ch;
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
    out.push_back(c);
  }
  while (!out.empty() && out.front() == '/')
    out.erase(out.begin());
  return out;
}

int CrossDaysLocalization::DeriveDeterministicNodeId(
    std::string_view scriptLogicalPath) {
  // FNV-1a 32-bit over normalized path folded into positive 31-bit non-negative
  // KTRF-compatible int (order-independent across runs and platforms).
  const std::string norm = NormalizeScriptKey(scriptLogicalPath);
  std::uint32_t h = 2166136261u;
  for (char c : norm) {
    h ^= static_cast<std::uint8_t>(c);
    h *= 16777619u;
  }
  return static_cast<int>(h & 0x7fffffffu);
}

bool CrossDaysLocalization::RegisterProvisionalScriptId(
    std::string_view scriptLogicalPath, int *outProvisionalId,
    std::string *errorOut) {
  if (errorOut != nullptr)
    errorOut->clear();
  const std::string norm = NormalizeScriptKey(scriptLogicalPath);
  if (norm.empty()) {
    if (errorOut != nullptr)
      *errorOut = "Empty script path cannot be registered";
    return false;
  }
  const int id = DeriveDeterministicNodeId(norm);
  const auto it = provisionalIdToScript_.find(id);
  if (it != provisionalIdToScript_.end() && it->second != norm) {
    if (errorOut != nullptr)
      *errorOut = "Provisional node ID collision (" + std::to_string(id) +
                  ") between '" + it->second + "' and '" + norm + "'";
    return false;
  }
  provisionalIdToScript_.emplace(id, norm);
  if (outProvisionalId != nullptr)
    *outProvisionalId = id;
  return true;
}

bool CrossDaysLocalization::BindKtrfMigrationId(
    std::string_view scriptLogicalPath, int ktrfNodeId,
    std::string *errorOut) {
  if (errorOut != nullptr)
    errorOut->clear();
  if (ktrfNodeId < 0) {
    if (errorOut != nullptr)
      *errorOut = "KTRF node ID must be non-negative";
    return false;
  }
  int provId = -1;
  if (!RegisterProvisionalScriptId(scriptLogicalPath, &provId, errorOut))
    return false;
  const std::string norm = NormalizeScriptKey(scriptLogicalPath);
  scriptToKtrfId_[norm] = ktrfNodeId;
  ktrfIdToProvisionalId_[ktrfNodeId] = provId;
  return true;
}

#if !defined(KOTONOHA_DISTRIBUTION_BUILD)
bool CrossDaysLocalization::AdoptDebugScriptIdentities(
    const CrossDaysLocalization &replacement, std::string *errorOut) {
  if (errorOut)
    errorOut->clear();
  auto registered = provisionalIdToScript_;
  for (const auto &[id, script] : replacement.provisionalIdToScript_) {
    const auto existing = registered.find(id);
    if (existing != registered.end() && existing->second != script) {
      if (errorOut)
        *errorOut = "Replacement ORS provisional ID collision: " + script;
      return false;
    }
    const auto definitive = ktrfIdToProvisionalId_.find(id);
    if (definitive != ktrfIdToProvisionalId_.end() &&
        definitive->second != id) {
      if (errorOut)
        *errorOut = "Replacement ORS collides with an original KTRF translation section: " + script;
      return false;
    }
    registered.emplace(id, script);
  }
  provisionalIdToScript_.swap(registered);
  // Deliberately do not copy replacement.scriptToKtrfId_ or its reverse map.
  // The shared editor dictionary remains keyed by the original graph or by
  // the script hash; no entries are moved, lost, or reassigned to new scripts.
  return true;
}
#endif

int CrossDaysLocalization::ResolveEffectiveNodeId(
    std::string_view scriptLogicalPath) const {
  const std::string norm = NormalizeScriptKey(scriptLogicalPath);
  const auto it = scriptToKtrfId_.find(norm);
  if (it != scriptToKtrfId_.end())
    return it->second;
  return DeriveDeterministicNodeId(norm);
}

LocalizationLookupResult CrossDaysLocalization::Resolve(
    int nodeId, std::size_t eventOrdinal, LocalizationSlot slot,
    std::string_view canonicalJapanese) const {
  LocalizationLookupResult out;
  out.text = std::string(canonicalJapanese);

  if (!HasNarrativeTranslation())
    return out;

  const auto &sections = Dictionary().getSections();
  const std::string ctxKey = ContextKey(eventOrdinal, slot);

  // Build candidate section IDs: definitive KTRF nodeId first, then mapped
  // provisional ID (seamless KTRF migration without invalidating translations).
  std::vector<int> candidateIds;
  if (nodeId >= 0) {
    candidateIds.push_back(nodeId);
    const auto mit = ktrfIdToProvisionalId_.find(nodeId);
    if (mit != ktrfIdToProvisionalId_.end() && mit->second != nodeId)
      candidateIds.push_back(mit->second);
  }

  for (int candId : candidateIds) {
    const auto secIt = sections.find(std::to_string(candId));
    if (secIt != sections.end()) {
      const auto ctxIt = secIt->second.find(ctxKey);
      if (ctxIt != secIt->second.end()) {
        if (ctxIt->second.empty()) {
          // Blank contextual override must NOT silently fall back to literal.
          out.hasDiagnosticError = true;
          out.diagnosticKind = LocalizationIssueKind::BlankContextualOverride;
          out.diagnosticMessage =
              "Blank contextual translation for node " +
              std::to_string(candId) + " key " + ctxKey;
          return out;
        }
        out.text = ctxIt->second;
        out.translated = true;
        out.usedContextualKey = true;
        return out;
      }

      const auto litIt = secIt->second.find(std::string(canonicalJapanese));
      if (litIt != secIt->second.end()) {
        if (litIt->second.empty()) {
          out.hasDiagnosticError = true;
          out.diagnosticKind = LocalizationIssueKind::MalformedEntry;
          out.diagnosticMessage = "Blank literal translation in node " +
                                  std::to_string(candId);
          return out;
        }
        out.text = litIt->second;
        out.translated = true;
        return out;
      }
    }
  }

  const auto nodoIt = sections.find("nodo");
  if (nodoIt != sections.end()) {
    const auto globalIt = nodoIt->second.find(std::string(canonicalJapanese));
    if (globalIt != nodoIt->second.end()) {
      if (globalIt->second.empty()) {
        out.hasDiagnosticError = true;
        out.diagnosticKind = LocalizationIssueKind::MalformedEntry;
        out.diagnosticMessage = "Blank global 'nodo' translation entry";
        return out;
      }
      out.text = globalIt->second;
      out.translated = true;
      out.usedGlobalFallback = true;
      return out;
    }
  }

  out.hasDiagnosticError = true;
  out.diagnosticKind = LocalizationIssueKind::Missing;
  out.diagnosticMessage = "Missing translation for node " +
                          std::to_string(nodeId) + " key " + ctxKey;
  return out;
}

std::vector<LocalizationSourceItem> CrossDaysLocalization::ExtractSources(
    const OrsScript &script, int nodeId, bool includeSpeakers) {
  std::vector<LocalizationSourceItem> items;
  for (const auto &ev : script.events) {
    if (ev.kind == OrsCommandKind::PrintText) {
      if (!ev.text.empty()) {
        items.push_back(
            {nodeId, ev.ordinal, LocalizationSlot::Text,
             CrossDaysOrsParser::DecodeOrsLineBreaks(ev.text)});
      }
      if (includeSpeakers && !ev.speaker.empty()) {
        items.push_back(
            {nodeId, ev.ordinal, LocalizationSlot::Speaker, ev.speaker});
      }
    } else if (ev.kind == OrsCommandKind::SetSELECT) {
      if (ev.choices.size() >= 1u && !ev.choices[0u].empty()) {
        items.push_back({nodeId, ev.ordinal, LocalizationSlot::Choice0,
                         CrossDaysOrsParser::DecodeOrsLineBreaks(
                             ev.choices[0u])});
      }
      if (ev.choices.size() >= 2u && !ev.choices[1u].empty()) {
        items.push_back({nodeId, ev.ordinal, LocalizationSlot::Choice1,
                         CrossDaysOrsParser::DecodeOrsLineBreaks(
                             ev.choices[1u])});
      }
    }
  }
  return items;
}

LocalizationCoverageReport CrossDaysLocalization::ValidateCoverage(
    const std::vector<LocalizationSourceItem> &sources) const {
  LocalizationCoverageReport report;
  for (const auto &item : sources) {
    ++report.totalChecked;
    const auto resolved = Resolve(item.nodeId, item.eventOrdinal, item.slot,
                                  item.canonicalJapanese);
    if (!HasNarrativeTranslation()) {
      ++report.translated;
      continue;
    }
    if (resolved.hasDiagnosticError) {
      if (resolved.diagnosticKind ==
          LocalizationIssueKind::BlankContextualOverride) {
        ++report.blankOverrides;
      } else if (resolved.diagnosticKind ==
                 LocalizationIssueKind::MalformedEntry) {
        ++report.malformed;
      } else {
        ++report.missing;
      }
      report.issues.push_back(
          {resolved.diagnosticKind, item.nodeId, item.eventOrdinal, item.slot,
           ContextKey(item.eventOrdinal, item.slot),
           resolved.diagnosticMessage});
      continue;
    }
    ++report.translated;
    if (resolved.usedContextualKey)
      ++report.contextualHits;
    else if (resolved.usedGlobalFallback)
      ++report.globalNodoHits;
    else
      ++report.literalHits;

    if (resolved.text == item.canonicalJapanese) {
      ++report.identicalToSource;
      report.issues.push_back(
          {LocalizationIssueKind::IdenticalToJapaneseSource, item.nodeId,
           item.eventOrdinal, item.slot,
           ContextKey(item.eventOrdinal, item.slot),
           "Translated text is identical to canonical Japanese source"});
    }
  }
  return report;
}

} // namespace CrossDays
