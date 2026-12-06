#pragma once

#include <CrossDays/CrossDaysLocalization.hpp>
#include <CrossDays/CrossDaysOrsParser.hpp>
#include <CrossDays/CrossDaysSpeakerRegistry.hpp>

#include <Kotonoha/components/SubtitleScene.hpp>
#include <Kotonoha/core/SDL.hpp>
#include <Kotonoha/parsers/AssStyle.hpp>

#include <cstddef>
#include <string>
#include <vector>

namespace CrossDays {

struct FadeInterval {
  enum class Kind : std::uint8_t { Black = 0, White = 1 };
  enum class Direction : std::uint8_t { In = 0, Out = 1 };
  Kind kind = Kind::Black;
  Direction direction = Direction::Out;
  double startSeconds = 0.0;
  double endSeconds = 0.0;
};

struct BoundDialogueCue {
  std::size_t eventOrdinal = 0;
  double startSeconds = 0.0;
  double endSeconds = 0.0;
  std::string canonicalSpeakerId;
  std::string canonicalAssStyle;
  std::string canonicalJapaneseSpeaker;
  std::string canonicalJapaneseText; // Decoded '\n' display breaks.
};

// Cross Days custom ASS/libass subtitle controller (REQ-004).
// Subclasses Kotonoha::SubtitleScene without requiring FONTDATA.DAT:
//  - Uses canonical language-independent ASS style names from
//    CrossDaysSpeakerRegistry so translated speaker names NEVER change color.
//  - Uses CrossDaysLocalization (wrapping Kotonoha::Translation) with
//    contextual @ors:<ordinal>:text lookup and live translationChanged().
//  - Safely escapes '{', '}', '\' and converts '\n' -> '\N' via SubtitleScene's
//    literal ASS builder (cue.assText = false).
//  - Tracks ORS BlackFade/WhiteFade intervals for deterministic overlay
//    layering composition.
class CrossDaysSubtitleController final : public Kotonoha::SubtitleScene {
public:
  explicit CrossDaysSubtitleController(Kotonoha::Engine &engine,
                                       int width = 1280, int height = 720);

  void BindScript(const OrsScript &script, int nodeId,
                  const CrossDaysSpeakerRegistry &speakers,
                  const CrossDaysLocalization *localization = nullptr,
                  float fontSize = 46.0f);

  void SetLocalization(const CrossDaysLocalization *localization);

  // Pure ASS-layer vertical lift applied ONLY while an original SetSELECT
  // choice overlay is visible (124/155 retail choices overlap PrintText).
  // Setting marginV > 0 (e.g. 108) lifts ASS Dialogue events cleanly above
  // y=680 without modifying styles.ass on disk or original choice coordinates.
  void SetChoiceAvoidanceMarginV(int marginV);
  int ActiveChoiceAvoidanceMarginV() const noexcept {
    return choiceAvoidanceMarginV_;
  }

  // Rebuilds ASS cues from canonical Japanese sources + active localization
  // without mutating canonical ASS speaker styles.
  void RefreshLocalizedCues();

  void ClearScript();

  void translationChanged(const std::string &original,
                          const std::string &previous,
                          const std::string &translated) override;

  // Renders fade overlay (if active at current position) followed by subtitles
  // so subtitles remain deterministically layered above scene fades.
  void RenderWithFadeOverlay(Kotonoha::RendererRef renderer, float scale,
                             bool drawSubtitlesAboveFade = true);

  // Evaluates active fade alpha [0..1] at the given time (0 when no fade).
  float EvaluateFadeOverlay(double seconds, FadeInterval::Kind *outKind) const;

  const std::vector<BoundDialogueCue> &BoundCues() const noexcept {
    return boundCues_;
  }
  const std::vector<FadeInterval> &FadeIntervals() const noexcept {
    return fades_;
  }
  const std::vector<Kotonoha::SubtitleCue> &ActiveLocalizedCues() const noexcept {
    return activeCues_;
  }
  int NodeId() const noexcept { return nodeId_; }

  // Pure static helper for unit tests and BackLog/Replay consumers.
  static std::vector<Kotonoha::SubtitleCue> BuildLocalizedCues(
      const std::vector<BoundDialogueCue> &boundCues, int nodeId,
      const CrossDaysLocalization *localization);

protected:
  bool replacesPreviousCue() const override { return true; }

private:
  Kotonoha::Engine *engine_ = nullptr;
  int nodeId_ = -1;
  float fontSize_ = 46.0f;
  int choiceAvoidanceMarginV_ = 0;
  const CrossDaysLocalization *localization_ = nullptr;
  std::vector<BoundDialogueCue> boundCues_;
  std::vector<FadeInterval> fades_;
  std::vector<Kotonoha::SubtitleCue> activeCues_;
};

} // namespace CrossDays
