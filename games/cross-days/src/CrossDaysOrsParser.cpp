#include <CrossDays/CrossDaysOrsParser.hpp>

#include <Kotonoha/localization/Encoding.hpp>

#include <charconv>
#include <limits>
#include <string>

namespace CrossDays {
namespace {

bool IsCp932LeadByte(std::uint8_t b) noexcept {
  return (b >= 0x81u && b <= 0x9fu) || (b >= 0xe0u && b <= 0xfcu);
}

bool IsCp932TrailByte(std::uint8_t b) noexcept {
  return (b >= 0x40u && b <= 0x7eu) || (b >= 0x80u && b <= 0xfcu);
}

bool IsCp932HalfwidthKana(std::uint8_t b) noexcept {
  return b >= 0xa1u && b <= 0xdfu;
}

// Validates a single 2-byte CP932 sequence directly through Kotonoha's
// ShiftJisToUtf8 without ever relying on '?' count heuristics:
//  - No valid 2-byte CP932 character maps to ASCII '?' (0x3F) or U+FFFD.
//  - Distinguishes valid CP932 extensions (NEC 0x87xx/0xEDxx/0xEExx, IBM
//    0xFAxx..0xFCxx) from structurally valid but unmapped codepoints.
bool DecodeCp932PairChecked(std::uint8_t lead, std::uint8_t trail,
                            std::string *outUtf8) {
  const char pair[2] = {static_cast<char>(lead), static_cast<char>(trail)};
  std::string decoded = Kotonoha::ShiftJisToUtf8(std::string_view(pair, 2u));
  if (decoded.empty() || decoded == "?" ||
      decoded.find("\xEF\xBF\xBD") != std::string::npos) {
    return false;
  }
  *outUtf8 = std::move(decoded);
  return true;
}

std::string_view TrimAsciiWhitespace(std::string_view s) noexcept {
  while (!s.empty() &&
         (s.front() == ' ' || s.front() == '\t' || s.front() == '\r'))
    s.remove_prefix(1u);
  while (!s.empty() &&
         (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
    s.remove_suffix(1u);
  return s;
}

bool ParseSignedInt64(std::string_view token, std::int64_t *outValue) noexcept {
  token = TrimAsciiWhitespace(token);
  if (token.empty())
    return false;
  std::int64_t value = 0;
  const auto result =
      std::from_chars(token.data(), token.data() + token.size(), value);
  if (result.ec != std::errc{} || result.ptr != token.data() + token.size())
    return false;
  *outValue = value;
  return true;
}

OrsCommandKind ClassifyCommand(std::string_view name) noexcept {
  if (name == "CreateBG")
    return OrsCommandKind::CreateBG;
  if (name == "PlaySe")
    return OrsCommandKind::PlaySe;
  if (name == "PlayMovie")
    return OrsCommandKind::PlayMovie;
  if (name == "MoveSom")
    return OrsCommandKind::MoveSom;
  if (name == "PlayBgm")
    return OrsCommandKind::PlayBgm;
  if (name == "PlayVoice")
    return OrsCommandKind::PlayVoice;
  if (name == "PrintText")
    return OrsCommandKind::PrintText;
  if (name == "BlackFade")
    return OrsCommandKind::BlackFade;
  if (name == "WhiteFade")
    return OrsCommandKind::WhiteFade;
  if (name == "SkipFRAME")
    return OrsCommandKind::SkipFRAME;
  if (name == "Next")
    return OrsCommandKind::Next;
  if (name == "Exit")
    return OrsCommandKind::Exit;
  if (name == "SetSELECT")
    return OrsCommandKind::SetSELECT;
  if (name == "EndRoll")
    return OrsCommandKind::EndRoll;
  return OrsCommandKind::Unknown;
}

// Parses the quoted payload of `[Cmd]="field0, field1, ...";` following the
// binary semantics observed in REF-EXE-JP-585K FUN_0043a7d0:
// - Reads until closing '"'.
// - Splits on ',' and consumes one optional ASCII space ' ' immediately after
//   ',' (matching FUN_0043a7d0's `iVar3 += 2` across all 359,015 commas in
//   retail Script.GPK, while safely avoiding skipping a closing '"' or OOB).
// - Preserves empty fields and trailing whitespace inside fields without
//   silently mutating dialogue text.
bool SplitQuotedPayload(std::string_view payload,
                        std::vector<std::string> *fieldsOut,
                        std::size_t *consumedEndQuoteOffset) {
  fieldsOut->clear();
  std::string current;
  std::size_t i = 0u;
  while (i < payload.size()) {
    const char ch = payload[i];
    if (ch == '"') {
      fieldsOut->push_back(std::move(current));
      *consumedEndQuoteOffset = i;
      return true;
    }
    if (ch == ',') {
      fieldsOut->push_back(std::move(current));
      current.clear();
      ++i;
      // Match FUN_0043a7d0's ", " field separator without skipping a closing
      // quote or running out of bounds.
      if (i < payload.size() && payload[i] == ' ')
        ++i;
      continue;
    }
    current.push_back(ch);
    ++i;
  }
  return false; // Unterminated quote.
}

bool ValidateAndPopulateEvent(OrsEvent *ev, OrsParseError *error) {
  const auto failCount = [&](const char *expected) {
    if (error != nullptr) {
      error->Set(OrsParseStatus::InvalidFieldCount, ev->lineNumber,
                 "Command [" + ev->rawCommand + "] expects " + expected +
                     ", got " + std::to_string(ev->rawFields.size()));
    }
    return false;
  };
  const auto parseStart = [&](std::size_t idx) {
    if (!CrossDaysOrsParser::ParseTimestamp24Fps(ev->rawFields[idx],
                                                 &ev->startTick, error,
                                                 ev->lineNumber))
      return false;
    ev->hasStartTick = true;
    return true;
  };
  const auto parseEnd = [&](std::size_t idx) {
    if (!CrossDaysOrsParser::ParseTimestamp24Fps(ev->rawFields[idx],
                                                 &ev->endTick, error,
                                                 ev->lineNumber))
      return false;
    ev->hasEndTick = true;
    if (ev->hasStartTick && ev->endTick < ev->startTick) {
      if (error != nullptr) {
        error->Set(OrsParseStatus::TimeRangeInverted, ev->lineNumber,
                   "Command [" + ev->rawCommand + "] end timestamp precedes "
                   "start timestamp");
      }
      return false;
    }
    return true;
  };
  const auto parseNum = [&](std::size_t idx) {
    if (!ParseSignedInt64(ev->rawFields[idx], &ev->numericParam)) {
      if (error != nullptr) {
        error->Set(OrsParseStatus::InvalidNumericField, ev->lineNumber,
                   "Command [" + ev->rawCommand + "] has invalid integer field");
      }
      return false;
    }
    ev->hasNumericParam = true;
    return true;
  };

  switch (ev->kind) {
  case OrsCommandKind::CreateBG:
    // Retail shape: [CreateBG]="start, BGS, resource, end";
    if (ev->rawFields.size() != 4u)
      return failCount("4 fields (start, layerTag, resource, end)");
    if (!parseStart(0u) || !parseEnd(3u))
      return false;
    ev->modeTag = std::string(TrimAsciiWhitespace(ev->rawFields[1u]));
    ev->resourcePath = std::string(TrimAsciiWhitespace(ev->rawFields[2u]));
    return true;

  case OrsCommandKind::PlaySe:
    // Retail shape: [PlaySe]="start, channelInt, resource, end";
    if (ev->rawFields.size() != 4u)
      return failCount("4 fields (start, channel, resource, end)");
    if (!parseStart(0u) || !parseNum(1u) || !parseEnd(3u))
      return false;
    ev->resourcePath = std::string(TrimAsciiWhitespace(ev->rawFields[2u]));
    return true;

  case OrsCommandKind::PlayMovie:
    // Retail shape: [PlayMovie]="start, resource, flagInt, end";
    if (ev->rawFields.size() != 4u)
      return failCount("4 fields (start, resource, param, end)");
    if (!parseStart(0u) || !parseNum(2u) || !parseEnd(3u))
      return false;
    ev->resourcePath = std::string(TrimAsciiWhitespace(ev->rawFields[1u]));
    return true;

  case OrsCommandKind::MoveSom:
    // Retail shape: [MoveSom]="start, paramInt, end";
    if (ev->rawFields.size() != 3u)
      return failCount("3 fields (start, param, end)");
    if (!parseStart(0u) || !parseNum(1u) || !parseEnd(2u))
      return false;
    return true;

  case OrsCommandKind::BlackFade:
  case OrsCommandKind::WhiteFade: {
    // Retail shape: [BlackFade]="start, IN|OUT, end"; (406 BlackFade, 355 WhiteFade)
    if (ev->rawFields.size() != 3u)
      return failCount("3 fields (start, IN|OUT, end)");
    if (!parseStart(0u) || !parseEnd(2u))
      return false;
    ev->modeTag = std::string(TrimAsciiWhitespace(ev->rawFields[1u]));
    if (ev->modeTag != "IN" && ev->modeTag != "OUT") {
      if (error != nullptr)
        error->Set(OrsParseStatus::MalformedCommandLine, ev->lineNumber,
                   "Command [" + ev->rawCommand +
                       "] expects fade direction 'IN' or 'OUT', got '" +
                       ev->modeTag + "'");
      return false;
    }
    return true;
  }

  case OrsCommandKind::PlayBgm:
    if (ev->rawFields.size() != 3u)
      return failCount("3 fields (start, resource, end)");
    if (!parseStart(0u) || !parseEnd(2u))
      return false;
    ev->resourcePath = std::string(TrimAsciiWhitespace(ev->rawFields[1u]));
    return true;

  case OrsCommandKind::PlayVoice:
    // Retail shape: [PlayVoice]="start, resource, optionalInt, optionalCode, end";
    // (19 of 39,844 retail PlayVoice commands have empty param and voiceCode).
    if (ev->rawFields.size() != 5u)
      return failCount("5 fields (start, resource, param, voiceCode, end)");
    if (!parseStart(0u) || !parseEnd(4u))
      return false;
    if (!TrimAsciiWhitespace(ev->rawFields[2u]).empty()) {
      if (!parseNum(2u))
        return false;
    }
    ev->resourcePath = std::string(TrimAsciiWhitespace(ev->rawFields[1u]));
    ev->voiceShortCode = std::string(TrimAsciiWhitespace(ev->rawFields[3u]));
    return true;

  case OrsCommandKind::PrintText:
    if (ev->rawFields.size() != 4u)
      return failCount("4 fields (start, speaker, text, end)");
    if (!parseStart(0u) || !parseEnd(3u))
      return false;
    ev->speaker = ev->rawFields[1u];
    ev->text = ev->rawFields[2u];
    return true;

  case OrsCommandKind::SetSELECT:
    if (ev->rawFields.size() != 4u)
      return failCount("4 fields (start, option0, option1, end)");
    if (!parseStart(0u) || !parseEnd(3u))
      return false;
    ev->choices.clear();
    ev->choices.push_back(ev->rawFields[1u]);
    ev->choices.push_back(ev->rawFields[2u]);
    return true;

  case OrsCommandKind::EndRoll:
    // Empirical census of all 34 retail EndRoll commands: always 2 timestamps
    // (start, end), no path field.
    if (ev->rawFields.size() != 2u)
      return failCount("2 fields (start, end)");
    if (!parseStart(0u) || !parseEnd(1u))
      return false;
    return true;

  case OrsCommandKind::SkipFRAME:
  case OrsCommandKind::Next:
  case OrsCommandKind::Exit:
    if (ev->rawFields.size() != 1u)
      return failCount("1 field (start)");
    if (!parseStart(0u))
      return false;
    ev->endTick = ev->startTick;
    return true;

  case OrsCommandKind::Unknown:
    // Preserve Unknown commands verbatim with zero silent drops; parse start
    // tick best-effort only if first field looks like MM:SS:FF.
    if (!ev->rawFields.empty()) {
      Kotonoha_SceneTick tick = 0;
      if (CrossDaysOrsParser::ParseTimestamp24Fps(ev->rawFields[0u], &tick,
                                                   nullptr, ev->lineNumber)) {
        ev->startTick = tick;
        ev->hasStartTick = true;
      }
    }
    return true;
  }
  return false;
}

} // namespace

bool CrossDaysOrsParser::DecodeCp932Strict(const std::uint8_t *bytes,
                                           std::size_t size,
                                           std::string *utf8Out,
                                           OrsParseError *error) {
  if (error != nullptr)
    error->Clear();
  if (utf8Out == nullptr || (bytes == nullptr && size > 0u)) {
    if (error != nullptr)
      error->Set(OrsParseStatus::InvalidArgument, 0u,
                 "DecodeCp932Strict received null buffer");
    return false;
  }
  utf8Out->clear();
  if (size == 0u)
    return true;

  // Per-character strict CP932 decoding through Kotonoha::ShiftJisToUtf8:
  //  - Distinguishes structurally invalid bytes (0x80, 0xA0, 0xFD..0xFF, bad
  //    trail byte, truncated lead byte) -> InvalidCp932
  //  - Distinguishes structurally valid but unmapped CP932 pairs (e.g. 0x8540,
  //    0x81AD) -> UnmappedCp932Character
  //  - Accepts valid CP932 extensions (NEC 0x87xx/0xEDxx/0xEExx, IBM
  //    0xFAxx..0xFCxx) and halfwidth katakana (0xA1..0xDF)
  //  - NEVER relies on ASCII '?' counts (every 2-byte pair is validated
  //    individually so a corrupted multibyte pair can never hide behind real '?').
  std::string decoded;
  decoded.reserve(size + size / 2u);
  std::size_t line = 1u;

  for (std::size_t i = 0u; i < size; ++i) {
    const std::uint8_t b = bytes[i];
    if (b == 0x00u) {
      if (error != nullptr)
        error->Set(OrsParseStatus::EmbeddedNul, line,
                   "Embedded NUL byte in CP932 ORS stream at offset " +
                       std::to_string(i));
      return false;
    }
    if (b == '\n') {
      ++line;
      decoded.push_back('\n');
      continue;
    }
    if (b < 0x80u) {
      decoded.push_back(static_cast<char>(b));
      continue;
    }
    if (IsCp932HalfwidthKana(b)) {
      const char ch = static_cast<char>(b);
      std::string kana = Kotonoha::ShiftJisToUtf8(std::string_view(&ch, 1u));
      if (kana.empty() || kana == "?" ||
          kana.find("\xEF\xBF\xBD") != std::string::npos) {
        if (error != nullptr)
          error->Set(OrsParseStatus::UnmappedCp932Character, line,
                     "Unmapped CP932 halfwidth katakana byte at offset " +
                         std::to_string(i));
        return false;
      }
      decoded += kana;
      continue;
    }
    if (IsCp932LeadByte(b)) {
      if (i + 1u >= size) {
        if (error != nullptr)
          error->Set(OrsParseStatus::InvalidCp932, line,
                     "Truncated CP932 double-byte sequence at offset " +
                         std::to_string(i));
        return false;
      }
      const std::uint8_t trail = bytes[i + 1u];
      if (!IsCp932TrailByte(trail)) {
        if (error != nullptr)
          error->Set(OrsParseStatus::InvalidCp932, line,
                     "Invalid CP932 trail byte at offset " +
                         std::to_string(i + 1u));
        return false;
      }
      std::string chUtf8;
      if (!DecodeCp932PairChecked(b, trail, &chUtf8)) {
        if (error != nullptr)
          error->Set(OrsParseStatus::UnmappedCp932Character, line,
                     "Unmapped CP932 2-byte sequence at offset " +
                         std::to_string(i));
        return false;
      }
      decoded += chUtf8;
      ++i;
      continue;
    }
    // 0x80, 0xa0, 0xfd..0xff are structurally invalid in CP932.
    if (error != nullptr)
      error->Set(OrsParseStatus::InvalidCp932, line,
                 "Structurally invalid CP932 byte at offset " +
                     std::to_string(i));
    return false;
  }

  *utf8Out = std::move(decoded);
  return true;
}

bool CrossDaysOrsParser::ParseTimestamp24Fps(std::string_view token,
                                             Kotonoha_SceneTick *outTick,
                                             OrsParseError *error,
                                             std::size_t lineNumber) {
  token = TrimAsciiWhitespace(token);
  const auto fail = [&](const char *reason) {
    if (error != nullptr)
      error->Set(OrsParseStatus::InvalidTimestamp, lineNumber,
                 std::string("Invalid 24fps ORS timestamp: ") + reason);
    return false;
  };
  if (outTick == nullptr || token.empty())
    return fail("empty timestamp");

  const std::size_t c1 = token.find(':');
  if (c1 == std::string_view::npos)
    return fail("missing first ':'");
  const std::size_t c2 = token.find(':', c1 + 1u);
  if (c2 == std::string_view::npos || token.find(':', c2 + 1u) != std::string_view::npos)
    return fail("expected MM:SS:FF");

  const auto parsePart = [](std::string_view part, std::uint64_t *val) -> bool {
    if (part.empty())
      return false;
    for (char ch : part) {
      if (ch < '0' || ch > '9')
        return false;
    }
    std::uint64_t parsed = 0u;
    const auto res =
        std::from_chars(part.data(), part.data() + part.size(), parsed);
    if (res.ec != std::errc{} || res.ptr != part.data() + part.size())
      return false;
    *val = parsed;
    return true;
  };

  std::uint64_t minutes = 0u;
  std::uint64_t seconds = 0u;
  std::uint64_t frames = 0u;
  if (!parsePart(token.substr(0u, c1), &minutes) ||
      !parsePart(token.substr(c1 + 1u, c2 - c1 - 1u), &seconds) ||
      !parsePart(token.substr(c2 + 1u), &frames)) {
    return fail("non-numeric component");
  }
  if (seconds >= 60u)
    return fail("seconds out of range (expected 0..59)");
  if (frames >= kFramesPerSecond)
    return fail("frames out of range (expected 0..23)");

  constexpr std::uint64_t kMaxMinutes =
      (std::numeric_limits<Kotonoha_SceneTick>::max() - 60u * kFramesPerSecond) /
      (60u * kFramesPerSecond);
  if (minutes > kMaxMinutes)
    return fail("minutes overflow Kotonoha_SceneTick");

  *outTick = (minutes * 60u + seconds) * kFramesPerSecond + frames;
  return true;
}

double CrossDaysOrsParser::TickToSeconds(Kotonoha_SceneTick tick) noexcept {
  return static_cast<double>(tick) / static_cast<double>(kFramesPerSecond);
}

bool CrossDaysOrsParser::ParseCp932Bytes(const std::uint8_t *bytes,
                                         std::size_t size,
                                         OrsScript *outScript,
                                         OrsParseError *error) {
  if (error != nullptr)
    error->Clear();
  if (outScript == nullptr) {
    if (error != nullptr)
      error->Set(OrsParseStatus::InvalidArgument, 0u,
                 "ParseCp932Bytes requires non-null OrsScript output");
    return false;
  }
  outScript->Clear();

  std::string utf8;
  if (!DecodeCp932Strict(bytes, size, &utf8, error))
    return false;

  if (!ParseUtf8(utf8, outScript, error))
    return false;
  outScript->totalDecodedBytes = utf8.size();
  return true;
}

bool CrossDaysOrsParser::ParseUtf8(std::string_view utf8Text,
                                   OrsScript *outScript,
                                   OrsParseError *error) {
  if (error != nullptr)
    error->Clear();
  if (outScript == nullptr) {
    if (error != nullptr)
      error->Set(OrsParseStatus::InvalidArgument, 0u,
                 "ParseUtf8 requires non-null OrsScript output");
    return false;
  }
  outScript->Clear();

  if (utf8Text.find('\0') != std::string_view::npos) {
    if (error != nullptr)
      error->Set(OrsParseStatus::EmbeddedNul, 0u,
                 "Embedded NUL byte in UTF-8 ORS script");
    return false;
  }

  // Strip optional UTF-8 BOM.
  if (utf8Text.size() >= 3u &&
      static_cast<std::uint8_t>(utf8Text[0u]) == 0xefu &&
      static_cast<std::uint8_t>(utf8Text[1u]) == 0xbbu &&
      static_cast<std::uint8_t>(utf8Text[2u]) == 0xbfu) {
    utf8Text.remove_prefix(3u);
  }
  outScript->totalDecodedBytes = utf8Text.size();

  std::size_t pos = 0u;
  std::size_t lineNumber = 0u;
  while (pos < utf8Text.size()) {
    ++lineNumber;
    const std::size_t nl = utf8Text.find('\n', pos);
    const std::size_t lineEnd = (nl == std::string_view::npos) ? utf8Text.size() : nl;
    std::string_view line = utf8Text.substr(pos, lineEnd - pos);
    pos = (nl == std::string_view::npos) ? utf8Text.size() : nl + 1u;

    if (!line.empty() && line.back() == '\r')
      line.remove_suffix(1u);

    const std::string_view trimmed = TrimAsciiWhitespace(line);
    if (trimmed.empty())
      continue;
    // Matches FUN_004229f0: '#' starts a line comment.
    if (trimmed.front() == '#') {
      ++outScript->commentLineCount;
      continue;
    }
    // Every retail Cross Days .ORS file ends with a standalone ';' line.
    if (trimmed == ";") {
      ++outScript->terminatorLineCount;
      continue;
    }

    if (trimmed.front() != '[') {
      if (error != nullptr)
        error->Set(OrsParseStatus::MalformedCommandLine, lineNumber,
                   "Expected '[' at start of ORS command line");
      outScript->Clear();
      return false;
    }

    const std::size_t closeBracket = trimmed.find(']');
    if (closeBracket == std::string_view::npos || closeBracket <= 1u) {
      if (error != nullptr)
        error->Set(OrsParseStatus::MalformedCommandLine, lineNumber,
                   "Missing or empty '[Command]' header");
      outScript->Clear();
      return false;
    }

    const std::string_view cmdName = trimmed.substr(1u, closeBracket - 1u);
    std::string_view rest = trimmed.substr(closeBracket + 1u);
    if (rest.size() < 3u || rest[0u] != '=' || rest[1u] != '"') {
      if (error != nullptr)
        error->Set(OrsParseStatus::MalformedCommandLine, lineNumber,
                   "Expected '=\"' immediately after '[" + std::string(cmdName) +
                       "]'");
      outScript->Clear();
      return false;
    }

    OrsEvent ev;
    ev.ordinal = outScript->events.size();
    ev.lineNumber = lineNumber;
    ev.rawCommand = std::string(cmdName);
    ev.kind = ClassifyCommand(cmdName);

    std::size_t closeQuoteOffset = 0u;
    const std::string_view afterOpenQuote = rest.substr(2u);
    if (!SplitQuotedPayload(afterOpenQuote, &ev.rawFields, &closeQuoteOffset)) {
      if (error != nullptr)
        error->Set(OrsParseStatus::UnterminatedQuote, lineNumber,
                   "Unterminated quoted payload in [" + ev.rawCommand + "]");
      outScript->Clear();
      return false;
    }

    const std::string_view trailing =
        TrimAsciiWhitespace(afterOpenQuote.substr(closeQuoteOffset + 1u));
    if (trailing != ";") {
      if (error != nullptr)
        error->Set(OrsParseStatus::MalformedCommandLine, lineNumber,
                   "Expected trailing ';' after closing quote in [" +
                       ev.rawCommand + "]");
      outScript->Clear();
      return false;
    }

    if (!ValidateAndPopulateEvent(&ev, error)) {
      outScript->Clear();
      return false;
    }

    if (ev.kind == OrsCommandKind::Unknown)
      ++outScript->unknownCommandCount;
    outScript->events.push_back(std::move(ev));
  }

  return true;
}

std::string CrossDaysOrsParser::DecodeOrsLineBreaks(std::string_view rawOrsText) {
  std::string out;
  out.reserve(rawOrsText.size());
  for (std::size_t i = 0u; i < rawOrsText.size(); ++i) {
    if (rawOrsText[i] == '\\' && i + 1u < rawOrsText.size() &&
        rawOrsText[i + 1u] == 'n') {
      out.push_back('\n');
      ++i;
      continue;
    }
    out.push_back(rawOrsText[i]);
  }
  return out;
}

std::string CrossDaysOrsParser::EscapeForAss(std::string_view displayUtf8Text) {
  std::string out;
  out.reserve(displayUtf8Text.size() + 8u);
  for (char ch : displayUtf8Text) {
    if (ch == '\r')
      continue;
    if (ch == '\n') {
      out += "\\N";
    } else if (ch == '{' || ch == '}' || ch == '\\') {
      out.push_back('\\');
      out.push_back(ch);
    } else {
      out.push_back(ch);
    }
  }
  return out;
}

const char *CrossDaysOrsParser::CommandKindName(OrsCommandKind kind) noexcept {
  switch (kind) {
  case OrsCommandKind::Unknown:
    return "Unknown";
  case OrsCommandKind::CreateBG:
    return "CreateBG";
  case OrsCommandKind::PlaySe:
    return "PlaySe";
  case OrsCommandKind::PlayMovie:
    return "PlayMovie";
  case OrsCommandKind::MoveSom:
    return "MoveSom";
  case OrsCommandKind::PlayBgm:
    return "PlayBgm";
  case OrsCommandKind::PlayVoice:
    return "PlayVoice";
  case OrsCommandKind::PrintText:
    return "PrintText";
  case OrsCommandKind::BlackFade:
    return "BlackFade";
  case OrsCommandKind::WhiteFade:
    return "WhiteFade";
  case OrsCommandKind::SkipFRAME:
    return "SkipFRAME";
  case OrsCommandKind::Next:
    return "Next";
  case OrsCommandKind::Exit:
    return "Exit";
  case OrsCommandKind::SetSELECT:
    return "SetSELECT";
  case OrsCommandKind::EndRoll:
    return "EndRoll";
  }
  return "Unknown";
}

} // namespace CrossDays
