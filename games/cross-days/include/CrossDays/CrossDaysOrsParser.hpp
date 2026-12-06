#pragma once

#include <Kotonoha/SceneTime.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace CrossDays {

enum class OrsParseStatus : std::uint8_t {
  Ok = 0,
  InvalidArgument,
  EmbeddedNul,
  InvalidCp932,
  UnmappedCp932Character,
  EncodingCorruptionDetected,
  MalformedCommandLine,
  UnterminatedQuote,
  InvalidFieldCount,
  InvalidTimestamp,
  InvalidNumericField,
  TimeRangeInverted
};

struct OrsParseError {
  OrsParseStatus status = OrsParseStatus::Ok;
  std::size_t lineNumber = 0;
  std::string message;

  bool Ok() const noexcept { return status == OrsParseStatus::Ok; }
  void Clear() {
    status = OrsParseStatus::Ok;
    lineNumber = 0;
    message.clear();
  }
  void Set(OrsParseStatus code, std::size_t line, std::string text) {
    status = code;
    lineNumber = line;
    message = std::move(text);
  }
};

enum class OrsCommandKind : std::uint8_t {
  Unknown = 0,
  CreateBG,
  PlaySe,
  PlayMovie,
  MoveSom,
  PlayBgm,
  PlayVoice,
  PrintText,
  BlackFade,
  WhiteFade,
  SkipFRAME,
  Next,
  Exit,
  SetSELECT,
  EndRoll
};

struct OrsEvent {
  // Zero-based ordinal across ALL parsed ORS commands in the script (including
  // Unknown), suitable for stable @ors:<ordinal>:<slot> contextual keys.
  std::size_t ordinal = 0;
  std::size_t lineNumber = 0;
  OrsCommandKind kind = OrsCommandKind::Unknown;
  std::string rawCommand; // Without enclosing brackets (e.g. "PrintText").
  std::vector<std::string> rawFields;

  Kotonoha_SceneTick startTick = 0;
  Kotonoha_SceneTick endTick = 0;
  bool hasStartTick = false;
  bool hasEndTick = false;

  // Typed fields populated per command kind (verified across all 2,031 retail
  // Script.GPK files, 111,170 commands):
  // - PrintText: speaker = rawFields[1], text = rawFields[2] (raw ORS "\n"
  //   breaks preserved; call DecodeOrsLineBreaks() for display).
  // - PlayVoice: resourcePath = rawFields[1], optional numericParam =
  //   rawFields[2] (empty in 19 retail lines), voiceShortCode = rawFields[3].
  // - SetSELECT: choices = {rawFields[1], rawFields[2]}.
  // - CreateBG: modeTag = rawFields[1] ("BGS"), resourcePath = rawFields[2].
  // - PlaySe: numericParam = rawFields[1] (channel), resourcePath = rawFields[2].
  // - PlayMovie: resourcePath = rawFields[1], numericParam = rawFields[2].
  // - PlayBgm: resourcePath = rawFields[1].
  // - MoveSom: numericParam = rawFields[1].
  // - BlackFade / WhiteFade: modeTag = rawFields[1] ("IN" or "OUT").
  // - EndRoll: 2 timestamp fields (startTick, endTick), no path field.
  std::string speaker;
  std::string text;
  std::string resourcePath;
  std::string modeTag;
  std::string voiceShortCode;
  std::int64_t numericParam = 0;
  bool hasNumericParam = false;
  std::vector<std::string> choices;
};

struct OrsScript {
  std::vector<OrsEvent> events;
  std::size_t terminatorLineCount = 0;
  std::size_t commentLineCount = 0;
  std::size_t unknownCommandCount = 0;
  std::size_t totalDecodedBytes = 0;

  void Clear() {
    events.clear();
    terminatorLineCount = 0;
    commentLineCount = 0;
    unknownCommandCount = 0;
    totalDecodedBytes = 0;
  }
};

// Cross Days retail ORS script parser (quoted-comma CP932 dialect).
// Aligned with static RE of REF-EXE-JP-585K (FUN_004229f0, FUN_0043a7d0,
// FUN_004205f0) and structural census of all 2,031 retail .ORS scripts.
// Guarantees:
//  - Strict CP932 validation before Kotonoha::ShiftJisToUtf8 (zero silent '?').
//  - 24 fps Kotonoha_SceneTick domain (MM:SS:FF, 0<=SS<60, 0<=FF<24).
//  - All 13 observed retail commands + binary-confirmed [Exit].
//  - Explicit preservation of Unknown commands (zero silent event drops).
class CrossDaysOrsParser final {
public:
  static constexpr std::uint32_t kFramesPerSecond = 24u;

  // Strictly validates CP932 byte stream (rejecting invalid lead/trail bytes
  // and embedded NUL) and converts to UTF-8 via Kotonoha::ShiftJisToUtf8,
  // verifying that no silent '?' replacement occurred.
  static bool DecodeCp932Strict(const std::uint8_t *bytes, std::size_t size,
                                std::string *utf8Out, OrsParseError *error);

  // Parses MM:SS:FF timestamp at 24 fps into Kotonoha_SceneTick.
  static bool ParseTimestamp24Fps(std::string_view token,
                                  Kotonoha_SceneTick *outTick,
                                  OrsParseError *error,
                                  std::size_t lineNumber = 0);

  // Converts Kotonoha_SceneTick (24 Hz) to seconds.
  static double TickToSeconds(Kotonoha_SceneTick tick) noexcept;

  // Parses raw CP932 bytes (as read directly from Script.GPK via
  // CrossDaysAssetProvider).
  static bool ParseCp932Bytes(const std::uint8_t *bytes, std::size_t size,
                              OrsScript *outScript, OrsParseError *error);

  // Parses already-decoded UTF-8 ORS text (useful for synthetic tests and
  // UTF-8 fixtures; still rejects embedded NUL).
  static bool ParseUtf8(std::string_view utf8Text, OrsScript *outScript,
                        OrsParseError *error);

  // Decodes literal ORS backslash-n ("\n") escapes into real newline ('\n')
  // characters for display/localization while leaving other characters intact.
  static std::string DecodeOrsLineBreaks(std::string_view rawOrsText);

  // Escapes ASS override characters ('{', '}', '\') and converts '\n' to "\N"
  // so arbitrary Unicode dialogue can never inject ASS control tags.
  static std::string EscapeForAss(std::string_view displayUtf8Text);

  static const char *CommandKindName(OrsCommandKind kind) noexcept;
};

} // namespace CrossDays
