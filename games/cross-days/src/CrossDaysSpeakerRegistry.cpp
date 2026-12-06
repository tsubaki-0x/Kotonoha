#include <CrossDays/CrossDaysSpeakerRegistry.hpp>

#include <algorithm>
#include <cctype>

namespace CrossDays {
namespace {

std::string TrimAscii(std::string_view s) {
  while (!s.empty() &&
         (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' ||
          s.front() == '\n'))
    s.remove_prefix(1u);
  while (!s.empty() &&
         (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' ||
          s.back() == '\n'))
    s.remove_suffix(1u);
  return std::string(s);
}

std::string FoldAsciiLower(std::string_view s) {
  std::string out = TrimAscii(s);
  for (char &ch : out) {
    if (ch >= 'A' && ch <= 'Z')
      ch = static_cast<char>(ch - 'A' + 'a');
  }
  return out;
}

} // namespace

CrossDaysSpeakerRegistry::CrossDaysSpeakerRegistry() {
  // === Main & Major Cast (protagonists, heroines, core returning cast) ===
  Register({"yuu", "Yuu", "勇気", "yuu", SpeakerCategory::Main, true});
  Register({"roka", "Roka", "路夏", "rok", SpeakerCategory::Main, false});
  Register({"makoto", "Makoto", "誠", "mak", SpeakerCategory::Main, false});
  Register({"kotonoha", "Kotonoha", "言葉", "kot", SpeakerCategory::Main, false});
  Register({"taisuke", "Taisuke", "泰介", "tai", SpeakerCategory::Main, false});
  Register({"hikari", "Hikari", "光", "hik", SpeakerCategory::Main, false});
  Register({"chie", "Chie", "知恵", "tie", SpeakerCategory::Main, true});
  Register({"kasannoin", "Kasannoin", "花山院", "kas", SpeakerCategory::Main, false});
  Register({"nanami", "Nanami", "七海", "nan", SpeakerCategory::Main, false});
  Register({"ai", "Ai", "愛", "yam", SpeakerCategory::Main, true});
  Register({"otome", "Otome", "乙女", "oto", SpeakerCategory::Main, false});
  Register({"setsuna", "Setsuna", "刹那", "set", SpeakerCategory::Main, false});
  Register({"sekai", "Sekai", "世界", "sek", SpeakerCategory::Main, false});

  // === Supporting Named Cast ===
  Register({"tsutsumi", "Tsutsumi", "津々美", "but", SpeakerCategory::Supporting, true});
  Register({"ruka", "Ruka", "留夏", "buc", SpeakerCategory::Supporting, false});
  Register({"yoka", "Yoka", "洋佳", "you", SpeakerCategory::Supporting, true});
  Register({"ion", "Ion", "伊穏", "ion", SpeakerCategory::Supporting, true});
  Register({"mugi", "Mugi", "麦", "bud", SpeakerCategory::Supporting, false});
  Register({"natsuki", "Natsuki", "那津希", "bue", SpeakerCategory::Supporting, false});
  Register({"kyomi", "Kyomi", "恭美", "kyo", SpeakerCategory::Supporting, true});
  Register({"minami", "Minami", "みなみ", "min", SpeakerCategory::Supporting, false});
  Register({"niki", "Niki", "二喜", "nik", SpeakerCategory::Supporting, true});
  Register({"hanon", "Hanon", "葉音", "han", SpeakerCategory::Supporting, true});
  Register({"kotonoha_father", "KotonohaFather", "言葉の父", "tit", SpeakerCategory::Supporting, false});
  Register({"matsudaira", "Matsudaira", "松平", "mat", SpeakerCategory::Supporting, true});
  Register({"toyama", "Toyama", "遠山", "tou", SpeakerCategory::Supporting, true});
  Register({"natsumi", "Natsumi", "夏美", "nat", SpeakerCategory::Supporting, false});
  Register({"kokoro", "Kokoro", "心", "kok", SpeakerCategory::Supporting, false});
  Register({"ishimaru", "Ishimaru", "石丸", "ism", SpeakerCategory::Supporting, true});
  Register({"kumi", "Kumi", "来実", "kum", SpeakerCategory::Supporting, false});
  Register({"yae", "Yae", "八江", "yae", SpeakerCategory::Supporting, true});
  Register({"itaru", "Itaru", "いたる", "ita", SpeakerCategory::Supporting, false});
  Register({"manami", "Manami", "真奈美", "man", SpeakerCategory::Supporting, true});
  Register({"misako", "Misako", "美沙子", "mis", SpeakerCategory::Supporting, true});
  Register({"karen", "Karen", "可憐", "kar", SpeakerCategory::Supporting, true});
  Register({"yoko", "Yoko", "踊子", "yko", SpeakerCategory::Supporting, false});
  Register({"rei", "Rei", "黎", "cga", SpeakerCategory::Supporting, true});
  Register({"tanemi", "Tanemi", "胤美", "cgb", SpeakerCategory::Supporting, true});
  Register({"roka_mother", "RokaMother", "路夏の母", "rkm", SpeakerCategory::Supporting, true});
  Register({"tanaka", "Secondary", "田中", "tan", SpeakerCategory::Supporting, true});
  Register({"prince", "Secondary", "王子", "pri", SpeakerCategory::Supporting, true});
  Register({"fiona", "Secondary", "フィオナ", "fio", SpeakerCategory::Supporting, true});

  // === Secondary / Generic Roles ===
  Register({"class1_girl", "StudentFemale", "１組女子", "1jo", SpeakerCategory::Secondary, true});
  Register({"club_member_g", "StudentFemale", "部員Ｇ", "bug", SpeakerCategory::Secondary, true});
  Register({"year2_boy", "StudentMale", "２年男子", "2da", SpeakerCategory::Secondary, true});
  Register({"english_teacher", "Teacher", "英語教師", "egt", SpeakerCategory::Secondary, false});
  Register({"class_rep", "Secondary", "委員長", "iin", SpeakerCategory::Secondary, true});
  Register({"class2_girl", "StudentFemale", "２組女子", "2jo", SpeakerCategory::Secondary, true});
  Register({"judo_captain", "StudentMale", "柔道部主将", "jcp", SpeakerCategory::Secondary, true});
  Register({"man_a", "StudentMale", "男Ａ", "ota", SpeakerCategory::Secondary, true});
  Register({"child_c", "StudentFemale", "ちっちゃい子Ｃ", "cgc", SpeakerCategory::Secondary, true});
  Register({"drunk_guest", "Secondary", "酔客", "ypa", SpeakerCategory::Secondary, true});
  Register({"year2_girl", "StudentFemale", "２年女子", "2nj", SpeakerCategory::Secondary, true});
  Register({"customer_b", "Secondary", "客Ｂ", "kyb", SpeakerCategory::Secondary, true});
  Register({"man_b", "StudentMale", "男Ｂ", "otb", SpeakerCategory::Secondary, true});
  Register({"history_teacher", "Teacher", "歴史教師", "ret", SpeakerCategory::Secondary, false});
  Register({"it_teacher", "Teacher", "情報処理教師", "jot", SpeakerCategory::Secondary, false});
  Register({"boy_a", "StudentMale", "男子Ａ", "daa", SpeakerCategory::Secondary, true});
  Register({"boy_b", "StudentMale", "男子Ｂ", "dab", SpeakerCategory::Secondary, true});
  Register({"customer_a", "Secondary", "客Ａ", "kya", SpeakerCategory::Secondary, true});
  Register({"classics_teacher", "Teacher", "古文教師", "kob", SpeakerCategory::Secondary, false});
  Register({"customer_c", "Secondary", "客Ｃ", "kyc", SpeakerCategory::Secondary, true});
  Register({"club_member_f", "StudentFemale", "部員Ｆ", "buf", SpeakerCategory::Secondary, true});
  Register({"chemistry_teacher", "Teacher", "化学教師", "kgt", SpeakerCategory::Secondary, false});
  Register({"boy_c", "StudentMale", "男子Ｃ", "dac", SpeakerCategory::Secondary, true});
  Register({"customer_d", "Secondary", "客Ｄ", "kyd", SpeakerCategory::Secondary, true});
  Register({"girl_a", "StudentFemale", "女子Ａ", "joa", SpeakerCategory::Secondary, true});
  Register({"girl_b", "StudentFemale", "女子Ｂ", "job", SpeakerCategory::Secondary, true});
  Register({"girl_c", "StudentFemale", "女子Ｃ", "joc", SpeakerCategory::Secondary, true});
  Register({"passerby", "Secondary", "通行人", "tua", SpeakerCategory::Secondary, true});
  Register({"cellphone", "Narrator", "携帯", "cph", SpeakerCategory::Secondary, true});
  Register({"plump_mother", "Secondary", "太った母", "fth", SpeakerCategory::Secondary, true});
  Register({"plump_daughter", "Secondary", "太った娘", "ftm", SpeakerCategory::Secondary, true});
  Register({"basketball_girl", "StudentFemale", "バスケ少女", "bga", SpeakerCategory::Secondary, true});
  Register({"kemono_girl", "StudentFemale", "ケモノ少女", "kma", SpeakerCategory::Secondary, true});
  Register({"child_d", "StudentFemale", "ちっちゃい子Ｄ", "cgd", SpeakerCategory::Secondary, true});

  // === Multi-Speaker Chorus / Ensemble Lines (x01..x12) ===
  Register({"chorus_ion_yoka", "Chorus", "伊穏・洋佳", "x01", SpeakerCategory::Chorus, true});
  Register({"chorus_yuu_hikari", "Chorus", "勇気・光", "x02", SpeakerCategory::Chorus, true});
  Register({"chorus_club_all", "Chorus", "部員一同", "x03", SpeakerCategory::Chorus, true});
  Register({"chorus_rei_tanemi", "Chorus", "黎・胤美", "x04", SpeakerCategory::Chorus, true});
  Register({"chorus_everyone", "Chorus", "一同", "x05", SpeakerCategory::Chorus, true});
  Register({"chorus_setsuna_taisuke", "Chorus", "刹那・泰介", "x06", SpeakerCategory::Chorus, true});
  Register({"chorus_chie_ion_yoka", "Chorus", "知恵・伊穏・洋佳", "x07", SpeakerCategory::Chorus, true});
  Register({"chorus_ruka_natsuki", "Chorus", "留夏・那津希", "x08", SpeakerCategory::Chorus, true});
  Register({"chorus_kotonoha_roka", "Chorus", "言葉・路夏", "x09", SpeakerCategory::Chorus, true});
  Register({"chorus_sekai_kotonoha_roka_ai", "Chorus", "世界・言葉・路夏・愛", "x10", SpeakerCategory::Chorus, true});
  Register({"chorus_sekai_setsuna_nanami", "Chorus", "世界・刹那・七海", "x11", SpeakerCategory::Chorus, true});
  Register({"chorus_hanon_niki", "Chorus", "葉音・二喜", "x12", SpeakerCategory::Chorus, true});

  // === Voice-Only Auxiliary Codes Observed in Script.GPK PlayVoice ===
  // ('suu' x3, 'ana' x2, 'gnk' x1 never co-occurred at exact PrintText ts;
  // 'xxx' marks unvoiced thoughts/narration.)
  Register({"voice_suu", "Secondary", "", "suu", SpeakerCategory::Secondary, true});
  Register({"voice_announcer", "Narrator", "", "ana", SpeakerCategory::Narrator, true});
  Register({"voice_gnk", "Secondary", "", "gnk", SpeakerCategory::Secondary, true});
  Register({"narrator", "Narrator", "", "xxx", SpeakerCategory::Narrator, true});
}

void CrossDaysSpeakerRegistry::Register(SpeakerProfile profile,
                                        std::vector<std::string> extraVoiceCodes) {
  const std::size_t index = profiles_.size();
  byCanonicalId_[profile.canonicalId] = index;
  if (!profile.japaneseLabel.empty())
    byJapaneseLabel_[profile.japaneseLabel] = index;
  if (!profile.voiceShortCode.empty())
    byVoiceCode_[FoldAsciiLower(profile.voiceShortCode)] = index;
  for (const auto &code : extraVoiceCodes) {
    const std::string folded = FoldAsciiLower(code);
    if (!folded.empty())
      byVoiceCode_[folded] = index;
  }
  profiles_.push_back(std::move(profile));
}

SpeakerResolution CrossDaysSpeakerRegistry::Resolve(
    std::string_view japaneseLabel, std::string_view voiceShortCode) const {
  const std::string label = TrimAscii(japaneseLabel);
  const std::string voice = FoldAsciiLower(voiceShortCode);

  if (!label.empty()) {
    const auto it = byJapaneseLabel_.find(label);
    if (it != byJapaneseLabel_.end()) {
      SpeakerResolution res;
      res.profile = profiles_[it->second];
      res.matchedByJapaneseLabel = true;
      res.matchedByVoiceCode =
          !voice.empty() && FoldAsciiLower(res.profile.voiceShortCode) == voice;
      return res;
    }
  }

  // When label is empty (e.g., narration / unattributed line), check voice code
  // first, then fall back to explicit Narrator profile.
  if (!voice.empty() && voice != "xxx") {
    const auto vit = byVoiceCode_.find(voice);
    if (vit != byVoiceCode_.end()) {
      SpeakerResolution res;
      res.profile = profiles_[vit->second];
      res.matchedByVoiceCode = true;
      return res;
    }
  }

  if (label.empty()) {
    SpeakerResolution res;
    res.profile = {"narrator", "Narrator", "", voice, SpeakerCategory::Narrator,
                   true};
    res.usedFallback = true;
    return res;
  }

  // Unknown non-empty speaker label: explicit deterministic fallback to Default.
  SpeakerResolution res;
  res.profile = {"unknown", "Default", label, voice, SpeakerCategory::Unknown,
                 true};
  res.usedFallback = true;
  return res;
}

std::optional<SpeakerProfile> CrossDaysSpeakerRegistry::FindByCanonicalId(
    std::string_view canonicalId) const {
  const auto it = byCanonicalId_.find(std::string(canonicalId));
  if (it == byCanonicalId_.end())
    return std::nullopt;
  return profiles_[it->second];
}

std::optional<SpeakerProfile> CrossDaysSpeakerRegistry::FindByJapaneseLabel(
    std::string_view japaneseLabel) const {
  const auto it = byJapaneseLabel_.find(TrimAscii(japaneseLabel));
  if (it == byJapaneseLabel_.end())
    return std::nullopt;
  return profiles_[it->second];
}

std::optional<SpeakerProfile> CrossDaysSpeakerRegistry::FindByVoiceCode(
    std::string_view voiceShortCode) const {
  const auto it = byVoiceCode_.find(FoldAsciiLower(voiceShortCode));
  if (it == byVoiceCode_.end())
    return std::nullopt;
  return profiles_[it->second];
}

void CrossDaysSpeakerRegistry::SetLocalizedAlias(std::string_view locale,
                                                 std::string_view canonicalId,
                                                 std::string displayName) {
  localizedAliases_[std::string(locale)][std::string(canonicalId)] =
      std::move(displayName);
}

std::string CrossDaysSpeakerRegistry::ResolveDisplayName(
    std::string_view canonicalId, std::string_view locale,
    std::string_view fallbackLabel) const {
  const auto lit = localizedAliases_.find(std::string(locale));
  if (lit != localizedAliases_.end()) {
    const auto sit = lit->second.find(std::string(canonicalId));
    if (sit != lit->second.end() && !sit->second.empty())
      return sit->second;
  }
  if (!fallbackLabel.empty())
    return std::string(fallbackLabel);
  if (auto prof = FindByCanonicalId(canonicalId); prof && !prof->japaneseLabel.empty())
    return prof->japaneseLabel;
  return std::string(canonicalId);
}

const char *CrossDaysSpeakerRegistry::CategoryName(
    SpeakerCategory category) noexcept {
  switch (category) {
  case SpeakerCategory::Main:
    return "Main";
  case SpeakerCategory::Supporting:
    return "Supporting";
  case SpeakerCategory::Secondary:
    return "Secondary";
  case SpeakerCategory::Chorus:
    return "Chorus";
  case SpeakerCategory::Narrator:
    return "Narrator";
  case SpeakerCategory::Unknown:
    return "Unknown";
  }
  return "Unknown";
}

} // namespace CrossDays
