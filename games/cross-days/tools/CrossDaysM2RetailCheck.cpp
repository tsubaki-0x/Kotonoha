#include <CrossDays/CrossDaysAssetProvider.hpp>
#include <CrossDays/CrossDaysCmap.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysSpeakerRegistry.hpp>

#include <Kotonoha/parsers/AssStyle.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace CrossDays;
namespace fs = std::filesystem;

bool EndsWithCaseInsensitive(std::string_view text, std::string_view suffix) {
  if (text.size() < suffix.size())
    return false;
  const std::size_t off = text.size() - suffix.size();
  for (std::size_t i = 0u; i < suffix.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(text[off + i])) !=
        std::tolower(static_cast<unsigned char>(suffix[i])))
      return false;
  }
  return true;
}

std::string JsonEscape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 4u);
  for (char ch : s) {
    if (ch == '\\' || ch == '"')
      out.push_back('\\');
    out.push_back(ch);
  }
  return out;
}

} // namespace

// Read-only metadata-only retail validator for Cross Days A4-M2:
//  - Parses all 2,031 .ORS scripts from Script.GPK via CrossDaysAssetProvider
//    and reports structural counts ONLY (zero dialogue text exported).
//  - Verifies 100% speaker/voice-code resolution via CrossDaysSpeakerRegistry
//    and style presence in games/cross-days/game-assets/styles.ass.
//  - Parses all 51 .CMAP files from System.GPK via CrossDaysCmap.
//  - Optionally inspects patch CMAPs from an isolated Ex01.gpk path for
//    read-only structural comparison (never a runtime dependency).
int main(int argc, char **argv) {
  if (argc < 3) {
    std::cerr << "Usage: CrossDaysM2RetailCheck <retail-dir-or-packs> "
                 "<styles.ass> [--patch-gpk <Ex01.gpk>]\n";
    return 2;
  }

  const fs::path retailDir(argv[1]);
  const fs::path stylesPath(argv[2]);
  fs::path optionalPatchGpk;
  for (int i = 3; i + 1 < argc; ++i) {
    if (std::string_view(argv[i]) == "--patch-gpk")
      optionalPatchGpk = fs::path(argv[i + 1]);
  }

  // Load Cross Days styles.ass to assert every resolved speaker style exists.
  const auto styles = Kotonoha::AssStyle::load(stylesPath.string());
  const std::set<std::string> styleNames(styles.names.begin(),
                                         styles.names.end());

  StkPidxError gpkErr;
  auto provider =
      CrossDaysAssetProvider::CreateFromRetailDirectory(retailDir, &gpkErr);
  if (!provider) {
    std::cerr << "Failed to mount Cross Days retail packs: " << gpkErr.message
              << "\n";
    return 1;
  }

  const CrossDaysSpeakerRegistry speakers;

  // === 1. Validate all .ORS scripts in Script.GPK ===
  const auto scriptEntries = provider->list("Script");
  std::size_t orsFiles = 0u;
  std::size_t orsFailures = 0u;
  std::size_t totalCommands = 0u;
  std::size_t totalTerminators = 0u;
  std::size_t totalComments = 0u;
  std::size_t totalUnknownCommands = 0u;
  std::size_t printTextMatchedSpeakers = 0u;
  std::size_t printTextFallbackSpeakers = 0u;
  std::size_t missingAssStyles = 0u;
  std::size_t playVoiceNonEmptyCodes = 0u;
  std::size_t playVoiceMatchedCodes = 0u;
  std::size_t playVoiceUnmatchedCodes = 0u;
  std::size_t controlQueueTimestampInversions = 0u;
  std::size_t mediaQueueTimestampInversions = 0u;
  std::size_t scriptsWithControlQueueInversions = 0u;
  std::size_t scriptsWithMediaQueueInversions = 0u;
  std::vector<std::string> queueInversionExamples;
  std::map<std::string, std::size_t> cmdCounts;
  std::set<std::string> distinctSpeakerLabels;
  std::set<std::string> distinctVoiceCodes;
  std::set<std::string> distinctResolvedAssStyles;

  for (const auto &logicalId : scriptEntries) {
    if (!EndsWithCaseInsensitive(logicalId, ".ors"))
      continue;
    ++orsFiles;
    const auto raw = provider->read(logicalId);
    OrsScript parsed;
    OrsParseError orsErr;
    if (!CrossDaysOrsParser::ParseCp932Bytes(raw.data(), raw.size(), &parsed,
                                             &orsErr)) {
      ++orsFailures;
      std::cerr << "ORS failure in " << logicalId << " line "
                << orsErr.lineNumber << ": " << orsErr.message << "\n";
      continue;
    }
    totalCommands += parsed.events.size();
    totalTerminators += parsed.terminatorLineCount;
    totalComments += parsed.commentLineCount;
    totalUnknownCommands += parsed.unknownCommandCount;

    // Retail owns independent +0x324 control and +0x328 media cursors over
    // the source-ordered event records. Record timestamp inversions within
    // each queue without exporting any dialogue or ORS payload text.
    struct QueueTail {
      bool hasValue = false;
      std::uint32_t tick = 0u;
      std::size_t line = 0u;
      std::string kind;
    } controlTail, mediaTail;
    bool controlInversionInScript = false;
    bool mediaInversionInScript = false;
    for (const auto &ev : parsed.events) {
      // SkipFRAME populates the FilmEngine marker (+0x22c); it is not in
      // either retail event-dispatch queue and must not be counted as media.
      if (!ev.hasStartTick || ev.kind == OrsCommandKind::SkipFRAME)
        continue;
      const bool control = ev.kind == OrsCommandKind::SetSELECT ||
                           ev.kind == OrsCommandKind::Next ||
                           ev.kind == OrsCommandKind::Exit;
      auto &tail = control ? controlTail : mediaTail;
      if (tail.hasValue && ev.startTick < tail.tick) {
        if (control) {
          ++controlQueueTimestampInversions;
          controlInversionInScript = true;
        } else {
          ++mediaQueueTimestampInversions;
          mediaInversionInScript = true;
        }
        if (queueInversionExamples.size() < 12u) {
          queueInversionExamples.push_back(
              logicalId + ": " + tail.kind + " line " +
              std::to_string(tail.line) + " tick " +
              std::to_string(tail.tick) + " -> " +
              CrossDaysOrsParser::CommandKindName(ev.kind) + " line " +
              std::to_string(ev.lineNumber) + " tick " +
              std::to_string(ev.startTick));
        }
      }
      tail.hasValue = true;
      tail.tick = ev.startTick;
      tail.line = ev.lineNumber;
      tail.kind = CrossDaysOrsParser::CommandKindName(ev.kind);
    }
    scriptsWithControlQueueInversions += controlInversionInScript ? 1u : 0u;
    scriptsWithMediaQueueInversions += mediaInversionInScript ? 1u : 0u;

    for (const auto &ev : parsed.events) {
      ++cmdCounts[CrossDaysOrsParser::CommandKindName(ev.kind)];
      if (ev.kind == OrsCommandKind::PrintText) {
        distinctSpeakerLabels.insert(ev.speaker);
        const auto res = speakers.Resolve(ev.speaker);
        if (res.usedFallback)
          ++printTextFallbackSpeakers;
        else
          ++printTextMatchedSpeakers;
        distinctResolvedAssStyles.insert(res.profile.assStyleName);
        if (styleNames.count(res.profile.assStyleName) == 0u)
          ++missingAssStyles;
      } else if (ev.kind == OrsCommandKind::PlayVoice) {
        distinctVoiceCodes.insert(ev.voiceShortCode);
        if (!ev.voiceShortCode.empty()) {
          ++playVoiceNonEmptyCodes;
          if (speakers.FindByVoiceCode(ev.voiceShortCode).has_value())
            ++playVoiceMatchedCodes;
          else
            ++playVoiceUnmatchedCodes;
        }
      }
    }
  }

  // === 2. Validate all .CMAP files in System.GPK ===
  const auto systemEntries = provider->list("System");
  std::size_t retailCmapFiles = 0u;
  std::size_t retailCmapFailures = 0u;
  std::map<std::string, std::size_t> retailCmapDims;
  std::map<std::string, std::pair<std::int32_t, std::int32_t>> retailCmapByPath;
  std::size_t retailTotalUniqueHitboxes = 0u;

  for (const auto &logicalId : systemEntries) {
    if (!EndsWithCaseInsensitive(logicalId, ".cmap"))
      continue;
    ++retailCmapFiles;
    const auto raw = provider->read(logicalId);
    CrossDaysCmap cmap;
    CmapParseError cmapErr;
    if (!cmap.Parse(raw.data(), raw.size(), &cmapErr)) {
      ++retailCmapFailures;
      std::cerr << "CMAP failure in " << logicalId << ": " << cmapErr.message
                << "\n";
      continue;
    }
    const std::string dim =
        std::to_string(cmap.Width()) + "x" + std::to_string(cmap.Height());
    ++retailCmapDims[dim];
    std::string folded = logicalId;
    for (char &ch : folded)
      ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    retailCmapByPath[folded] = {cmap.Width(), cmap.Height()};
    retailTotalUniqueHitboxes += cmap.UniqueHitboxIds().size();
  }

  // === 3. Optional local-only read-only comparison with Ex01.gpk CMAPs ===
  std::size_t patchCmapFiles = 0u;
  std::size_t patchCmapFailures = 0u;
  std::size_t patchSameDimsAsRetail = 0u;
  std::size_t patchDiffDimsFromRetail = 0u;
  if (!optionalPatchGpk.empty() && fs::exists(optionalPatchGpk)) {
    StkPidxError patchErr;
    auto patchArc = StkPidxArchive::OpenFromPath(
        optionalPatchGpk, MakeCrossDaysPidxConfig(), &patchErr);
    if (patchArc) {
      const auto &entries = patchArc->Index().Entries();
      for (std::size_t i = 0u; i < entries.size(); ++i) {
        if (!EndsWithCaseInsensitive(entries[i].logicalPath, ".cmap"))
          continue;
        ++patchCmapFiles;
        std::vector<std::uint8_t> raw;
        if (!patchArc->ReadEntry(i, &raw, &patchErr)) {
          ++patchCmapFailures;
          continue;
        }
        CrossDaysCmap cmap;
        CmapParseError cmapErr;
        if (!cmap.Parse(raw.data(), raw.size(), &cmapErr)) {
          ++patchCmapFailures;
          continue;
        }
        std::string rel = entries[i].logicalPath;
        for (char &ch : rel)
          ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (rel.rfind("eng/", 0u) == 0u)
          rel.erase(0u, 4u);
        const std::string retailKey = "system/" + rel;
        const auto it = retailCmapByPath.find(retailKey);
        if (it != retailCmapByPath.end() &&
            it->second.first == cmap.Width() &&
            it->second.second == cmap.Height()) {
          ++patchSameDimsAsRetail;
        } else {
          ++patchDiffDimsFromRetail;
        }
      }
    }
  }

  // Emit structured metadata-only JSON report (ZERO dialogue exported).
  std::cout << "{\n";
  std::cout << "  \"ors_retail_validation\": {\n";
  std::cout << "    \"files_parsed\": " << orsFiles << ",\n";
  std::cout << "    \"parse_failures\": " << orsFailures << ",\n";
  std::cout << "    \"total_commands\": " << totalCommands << ",\n";
  std::cout << "    \"retail_queue_order_audit\": {\n";
  std::cout << "      \"control_queue_timestamp_inversions\": "
            << controlQueueTimestampInversions << ",\n";
  std::cout << "      \"control_scripts_with_inversions\": "
            << scriptsWithControlQueueInversions << ",\n";
  std::cout << "      \"media_queue_timestamp_inversions\": "
            << mediaQueueTimestampInversions << ",\n";
  std::cout << "      \"media_scripts_with_inversions\": "
            << scriptsWithMediaQueueInversions << ",\n";
  std::cout << "      \"examples\": [";
  for (std::size_t i = 0u; i < queueInversionExamples.size(); ++i) {
    if (i != 0u)
      std::cout << ", ";
    std::cout << "\"" << JsonEscape(queueInversionExamples[i]) << "\"";
  }
  std::cout << "]\n";
  std::cout << "    },\n";
  std::cout << "    \"terminator_lines\": " << totalTerminators << ",\n";
  std::cout << "    \"comment_lines\": " << totalComments << ",\n";
  std::cout << "    \"unknown_commands\": " << totalUnknownCommands << ",\n";
  std::cout << "    \"distinct_command_kinds\": " << cmdCounts.size() << ",\n";
  std::cout << "    \"command_counts\": {";
  bool first = true;
  for (const auto &[k, v] : cmdCounts) {
    if (!first)
      std::cout << ", ";
    first = false;
    std::cout << "\"" << JsonEscape(k) << "\": " << v;
  }
  std::cout << "},\n";
  std::cout << "    \"distinct_printtext_speakers\": "
            << distinctSpeakerLabels.size() << ",\n";
  std::cout << "    \"printtext_matched_speakers\": "
            << printTextMatchedSpeakers << ",\n";
  std::cout << "    \"printtext_fallback_speakers\": "
            << printTextFallbackSpeakers << ",\n";
  std::cout << "    \"distinct_resolved_ass_styles\": "
            << distinctResolvedAssStyles.size() << ",\n";
  std::cout << "    \"missing_ass_styles_in_styles_ass\": " << missingAssStyles
            << ",\n";
  std::cout << "    \"distinct_playvoice_codes\": " << distinctVoiceCodes.size()
            << ",\n";
  std::cout << "    \"playvoice_nonempty_matched\": " << playVoiceMatchedCodes
            << ",\n";
  std::cout << "    \"playvoice_nonempty_unmatched\": "
            << playVoiceUnmatchedCodes << "\n";
  std::cout << "  },\n";
  std::cout << "  \"cmap_retail_validation\": {\n";
  std::cout << "    \"files_parsed\": " << retailCmapFiles << ",\n";
  std::cout << "    \"parse_failures\": " << retailCmapFailures << ",\n";
  std::cout << "    \"total_unique_hitboxes_sum\": "
            << retailTotalUniqueHitboxes << ",\n";
  std::cout << "    \"dimensions\": {";
  first = true;
  for (const auto &[k, v] : retailCmapDims) {
    if (!first)
      std::cout << ", ";
    first = false;
    std::cout << "\"" << JsonEscape(k) << "\": " << v;
  }
  std::cout << "}\n";
  std::cout << "  }";
  if (patchCmapFiles > 0u) {
    std::cout << ",\n  \"cmap_optional_patch_comparison\": {\n";
    std::cout << "    \"files_parsed\": " << patchCmapFiles << ",\n";
    std::cout << "    \"parse_failures\": " << patchCmapFailures << ",\n";
    std::cout << "    \"same_dimensions_as_retail\": " << patchSameDimsAsRetail
              << ",\n";
    std::cout << "    \"different_dimensions_or_new\": "
              << patchDiffDimsFromRetail << "\n";
    std::cout << "  }\n";
  } else {
    std::cout << "\n";
  }
  std::cout << "}\n";

  const bool ok = (orsFiles == 2031u) && (orsFailures == 0u) &&
                  (totalCommands == 111170u) && (totalUnknownCommands == 0u) &&
                  (printTextFallbackSpeakers == 0u) &&
                  (missingAssStyles == 0u) && (playVoiceUnmatchedCodes == 0u) &&
                  (retailCmapFiles == 51u) && (retailCmapFailures == 0u) &&
                  (patchCmapFailures == 0u);
  return ok ? 0 : 1;
}
