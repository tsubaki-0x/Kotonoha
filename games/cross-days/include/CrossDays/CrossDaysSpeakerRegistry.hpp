#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace CrossDays {

enum class SpeakerCategory : std::uint8_t {
  Main = 0,
  Supporting,
  Secondary,
  Chorus,
  Narrator,
  Unknown
};

struct SpeakerProfile {
  // Language-independent canonical identifier (stable across all locales).
  std::string canonicalId;
  // Exact ASS style name inside games/cross-days/game-assets/styles.ass.
  // Never driven by translated display names.
  std::string assStyleName;
  // Canonical Japanese label as observed in retail Script.GPK PrintText.
  std::string japaneseLabel;
  // Primary 3-char PlayVoice short code observed in Script.GPK (empty if none).
  std::string voiceShortCode;
  SpeakerCategory category = SpeakerCategory::Unknown;
  // True when visual palette assignment is provisional awaiting visual QA.
  bool provisionalStyle = true;
};

struct SpeakerResolution {
  SpeakerProfile profile;
  bool matchedByJapaneseLabel = false;
  bool matchedByVoiceCode = false;
  bool usedFallback = false;
};

// Canonical Cross Days speaker registry (REQ-004).
// Covers all 88 PrintText speaker labels and 93 PlayVoice short codes observed
// in the 2,031 retail Script.GPK scripts, plus explicit narrator/unknown
// fallbacks. Guarantees that ASS subtitle style/color selection ALWAYS keys on
// canonical language-independent speaker identity, never on translated names.
class CrossDaysSpeakerRegistry final {
public:
  CrossDaysSpeakerRegistry();

  // Resolves a PrintText Japanese speaker label (and optional co-occurring
  // PlayVoice short code) to a canonical profile + ASS style. Never fails:
  // unknown labels explicitly resolve to category=Unknown with assStyleName=
  // "Default" and usedFallback=true.
  SpeakerResolution Resolve(std::string_view japaneseLabel,
                            std::string_view voiceShortCode = {}) const;

  std::optional<SpeakerProfile> FindByCanonicalId(
      std::string_view canonicalId) const;
  std::optional<SpeakerProfile> FindByJapaneseLabel(
      std::string_view japaneseLabel) const;
  std::optional<SpeakerProfile> FindByVoiceCode(
      std::string_view voiceShortCode) const;

  // Optional future localized display-name aliases (strictly decoupled from
  // assStyleName / color resolution).
  void SetLocalizedAlias(std::string_view locale,
                         std::string_view canonicalId,
                         std::string displayName);
  std::string ResolveDisplayName(std::string_view canonicalId,
                                 std::string_view locale,
                                 std::string_view fallbackLabel) const;

  const std::vector<SpeakerProfile> &Profiles() const noexcept {
    return profiles_;
  }
  std::size_t KnownJapaneseLabelCount() const noexcept {
    return byJapaneseLabel_.size();
  }
  std::size_t KnownVoiceCodeCount() const noexcept {
    return byVoiceCode_.size();
  }

  static const char *CategoryName(SpeakerCategory category) noexcept;

private:
  void Register(SpeakerProfile profile,
                std::vector<std::string> extraVoiceCodes = {});

  std::vector<SpeakerProfile> profiles_;
  std::unordered_map<std::string, std::size_t> byCanonicalId_;
  std::unordered_map<std::string, std::size_t> byJapaneseLabel_;
  std::unordered_map<std::string, std::size_t> byVoiceCode_;
  // locale -> (canonicalId -> localized display name)
  std::unordered_map<std::string, std::unordered_map<std::string, std::string>>
      localizedAliases_;
};

} // namespace CrossDays
