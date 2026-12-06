#include <CrossDays/CrossDaysEnglishUiPrototype.hpp>

#include <Kotonoha/Filesystem/StoragePaths.hpp>

#include <algorithm>
#include <cmath>
#include <exception>
#include <iomanip>
#include <sstream>

namespace CrossDays {

CrossDaysEnglishUiPrototype::CrossDaysEnglishUiPrototype(
    Kotonoha::Engine &engine, std::shared_ptr<Kotonoha::AssetProvider> assets)
    : engine_(engine), assets_(std::move(assets)) {
  try {
    const auto &fontKey = engine_.GetSettings().fontPath;
    const auto fontPath = fontKey.empty()
                              ? Kotonoha::FileResolver::font()
                              : Kotonoha::FileResolver::font(fontKey);
    titleFont_.reset(TTF_OpenFont(fontPath.string().c_str(), 40.0f));
    uiFont_.reset(TTF_OpenFont(fontPath.string().c_str(), 24.0f));
  } catch (const std::exception &) {
    // Headless environments without a font file still execute FSM & CMAP logic.
  }
  InitializeLayouts();
  ApplyOptionsToAudioMixer();
}

CrossDaysEnglishUiPrototype::~CrossDaysEnglishUiPrototype() = default;

bool CrossDaysEnglishUiPrototype::ExtractCmapBoundingBox(
    const CrossDaysCmap &cmap, std::uint8_t hitboxId,
    SDL_FRect *outRect1280x720) {
  if (!cmap.Valid() || outRect1280x720 == nullptr)
    return false;
  int minX = cmap.Width(), minY = cmap.Height(), maxX = -1, maxY = -1;
  for (int y = 0; y < cmap.Height(); ++y) {
    for (int x = 0; x < cmap.Width(); ++x) {
      if (cmap.HitAt(x, y) == static_cast<int>(hitboxId)) {
        minX = std::min(minX, x);
        minY = std::min(minY, y);
        maxX = std::max(maxX, x);
        maxY = std::max(maxY, y);
      }
    }
  }
  if (maxX < minX || maxY < minY)
    return false;
  const float sx = 1280.0f / static_cast<float>(cmap.Width());
  const float sy = 720.0f / static_cast<float>(cmap.Height());
  *outRect1280x720 = {minX * sx, minY * sy, (maxX - minX + 1) * sx,
                      (maxY - minY + 1) * sy};
  return true;
}

bool CrossDaysEnglishUiPrototype::LoadRetailCmap(
    const std::vector<std::string> &candidates, CrossDaysCmap *outCmap,
    std::string *outAssetId) const {
  if (!assets_ || outCmap == nullptr)
    return false;
  for (const auto &cand : candidates) {
    if (!assets_->contains(cand))
      continue;
    try {
      const auto bytes = assets_->read(cand);
      CmapParseError err;
      if (outCmap->Parse(bytes.data(), bytes.size(), &err)) {
        if (outAssetId != nullptr)
          *outAssetId = cand;
        return true;
      }
    } catch (const std::exception &) {
    }
  }
  return false;
}

void CrossDaysEnglishUiPrototype::BuildTitleLayout() {
  UiScreenLayout layout;
  layout.mode = UiScreenMode::Title;

  CrossDaysCmap cmap;
  if (LoadRetailCmap({"System/TITLE/TITLE_WIDE_FULL.CMAP",
                      "System/TITLE/TITLE_WIDE_NOTE.CMAP",
                      "System/TITLE/TITLE_WIDE.CMAP",
                      "System/TITLE/TITLE.CMAP"},
                     &cmap, &layout.cmapAssetId)) {
    layout.loadedRetailCmap = true;
    layout.cmapWidth = cmap.Width();
    layout.cmapHeight = cmap.Height();
    layout.cmapUniqueIds = cmap.UniqueHitboxIds();
    retailCmaps_[UiScreenMode::Title] = cmap;
  }

  // Controls follow SystemMenu.dll Title menu order; aligned cleanly to
  // 1280x720 design coordinates (with CMAP hitbox IDs mapped when present).
  const std::vector<std::tuple<std::uint8_t, std::string, std::string, bool>>
      defs = {
          {1u, "ui.title.new_game", "title.new_game", false},
          {2u, "ui.title.load", "title.load", true},
          {3u, "ui.title.replay", "title.replay", true},
          {4u, "ui.title.options", "title.options", false},
          {5u, "ui.title.exit", "title.exit", false},
      };
  float y = 260.0f;
  for (const auto &[id, labelKey, actionId, isMock] : defs) {
    SDL_FRect box{420.0f, y, 440.0f, 56.0f};
    if (layout.loadedRetailCmap) {
      SDL_FRect cmapBox{};
      if (ExtractCmapBoundingBox(cmap, id, &cmapBox) && cmapBox.w >= 40.0f &&
          cmapBox.h >= 20.0f) {
        box = cmapBox;
      }
    }
    layout.controls.push_back({id, box, labelKey, actionId, isMock});
    y += 72.0f;
  }
  layouts_[UiScreenMode::Title] = std::move(layout);
}

void CrossDaysEnglishUiPrototype::BuildOptionsLayout() {
  UiScreenLayout layout;
  layout.mode = UiScreenMode::Options;

  CrossDaysCmap cmap;
  if (LoadRetailCmap({"System/OPTION/OPTION_WIDE_FULL.CMAP",
                      "System/OPTION/OPTION_WIDE_NOTE.CMAP",
                      "System/OPTION/OPTION_WIDE.CMAP",
                      "System/OPTION/OPTION.CMAP"},
                     &cmap, &layout.cmapAssetId)) {
    layout.loadedRetailCmap = true;
    layout.cmapWidth = cmap.Width();
    layout.cmapHeight = cmap.Height();
    layout.cmapUniqueIds = cmap.UniqueHitboxIds();
    retailCmaps_[UiScreenMode::Options] = cmap;
  }

  layout.controls = {
      {1u, {200.0f, 160.0f, 400.0f, 48.0f}, "ui.options.bgm_volume", "opt.bgm_step", false},
      {2u, {200.0f, 224.0f, 400.0f, 48.0f}, "ui.options.se_volume", "opt.se_step", false},
      {3u, {200.0f, 288.0f, 400.0f, 48.0f}, "ui.options.voice_volume", "opt.voice_step", false},
      {4u, {200.0f, 352.0f, 400.0f, 48.0f}, "ui.options.master_mute", "opt.toggle_mute", false},
      {5u, {680.0f, 160.0f, 400.0f, 48.0f}, "ui.options.men_voice", "opt.toggle_men_voice", false},
      {6u, {680.0f, 224.0f, 400.0f, 48.0f}, "ui.options.text_view", "opt.toggle_text_view", false},
      {7u, {680.0f, 288.0f, 400.0f, 48.0f}, "ui.options.skip_mode", "opt.toggle_skip", false},
      {8u, {680.0f, 352.0f, 400.0f, 48.0f}, "ui.options.display_aspect", "opt.toggle_aspect", false},
      {9u, {490.0f, 560.0f, 300.0f, 56.0f}, "ui.options.back", "opt.back", false},
  };
  layouts_[UiScreenMode::Options] = std::move(layout);
}

void CrossDaysEnglishUiPrototype::BuildExitLayout() {
  UiScreenLayout layout;
  layout.mode = UiScreenMode::ExitConfirm;

  CrossDaysCmap cmap;
  if (LoadRetailCmap({"System/EXIT/POPUP_WIDE_FULL.CMAP",
                      "System/EXIT/POPUP_WIDE_NOTE.CMAP",
                      "System/EXIT/POPUP_WIDE.CMAP",
                      "System/EXIT/POPUP.CMAP"},
                     &cmap, &layout.cmapAssetId)) {
    layout.loadedRetailCmap = true;
    layout.cmapWidth = cmap.Width();
    layout.cmapHeight = cmap.Height();
    layout.cmapUniqueIds = cmap.UniqueHitboxIds();
    retailCmaps_[UiScreenMode::ExitConfirm] = cmap;
  }

  layout.controls = {
      {1u, {390.0f, 410.0f, 210.0f, 58.0f}, "ui.exit.yes", "exit.yes", false},
      {2u, {680.0f, 410.0f, 210.0f, 58.0f}, "ui.exit.no", "exit.no", false},
  };
  layouts_[UiScreenMode::ExitConfirm] = std::move(layout);
}

void CrossDaysEnglishUiPrototype::BuildMenuBarLayout() {
  UiScreenLayout layout;
  layout.mode = UiScreenMode::InSceneWithMenuBar;

  // Uses retail System.GPK MENUBAR CMAP (preserving hitbox ID 12 that the
  // third-party fan patch accidentally omitted in Ex01.gpk!).
  CrossDaysCmap cmap;
  if (LoadRetailCmap({"System/MENUBAR/MENUBAR_WIDE_FULL.CMAP",
                      "System/MENUBAR/MENUBAR_WIDE_NOTE.CMAP",
                      "System/MENUBAR/MENUBAR.CMAP"},
                     &cmap, &layout.cmapAssetId)) {
    layout.loadedRetailCmap = true;
    layout.cmapWidth = cmap.Width();
    layout.cmapHeight = cmap.Height();
    layout.cmapUniqueIds = cmap.UniqueHitboxIds();
    retailCmaps_[UiScreenMode::InSceneWithMenuBar] = cmap;
  }

  layout.controls = {
      {1u, {40.0f, 16.0f, 140.0f, 44.0f}, "ui.menubar.save", "menubar.save", true},
      {2u, {190.0f, 16.0f, 140.0f, 44.0f}, "ui.menubar.load", "menubar.load", true},
      {3u, {340.0f, 16.0f, 160.0f, 44.0f}, "ui.menubar.backlog", "menubar.backlog", true},
      {4u, {510.0f, 16.0f, 170.0f, 44.0f}, "ui.menubar.routemap", "menubar.routemap", true},
      {5u, {690.0f, 16.0f, 140.0f, 44.0f}, "ui.menubar.options", "menubar.options", false},
      {6u, {840.0f, 16.0f, 140.0f, 44.0f}, "ui.menubar.subtitles", "menubar.subtitles", false},
      {11u, {990.0f, 16.0f, 120.0f, 44.0f}, "ui.menubar.title", "menubar.title", false},
      {12u, {1120.0f, 16.0f, 120.0f, 44.0f}, "ui.menubar.exit", "menubar.exit", false},
  };
  layouts_[UiScreenMode::InSceneWithMenuBar] = std::move(layout);
}

bool CrossDaysEnglishUiPrototype::InitializeLayouts() {
  layouts_.clear();
  retailCmaps_.clear();
  BuildTitleLayout();
  BuildOptionsLayout();
  BuildExitLayout();
  BuildMenuBarLayout();
  return true;
}

void CrossDaysEnglishUiPrototype::ApplyOptionsToAudioMixer() {
  auto &audio = engine_.GetAudio();
  audio.setMasterMuted(options_.masterMuted);
  audio.channel("bgm")->setVolume(options_.bgmVolume);
  audio.channel("se")->setVolume(options_.seVolume);
  audio.channel("voice")->setVolume(options_.voiceVolume);
}

const UiScreenLayout &
CrossDaysEnglishUiPrototype::LayoutFor(UiScreenMode mode) const {
  return layouts_.at(mode);
}

UiActionResult
CrossDaysEnglishUiPrototype::TriggerAction(std::string_view actionId) {
  UiActionResult res;
  res.targetId = std::string(actionId);
  res.nextMode = mode_;

  if (actionId == "title.new_game") {
    mode_ = UiScreenMode::InSceneWithMenuBar;
    menuBarOpen_ = true;
    res.kind = UiActionKind::StartScenePrototype;
    res.nextMode = mode_;
    res.message = "Entering isolated scene prototype with MenuBar";
    return res;
  }
  if (actionId == "title.load" || actionId == "title.replay" ||
      actionId == "menubar.save" || actionId == "menubar.load" ||
      actionId == "menubar.backlog" || actionId == "menubar.routemap") {
    res.kind = UiActionKind::MockNotImplemented;
    res.isMock = true;
    res.message = catalog_.Text("ui.mock.notice");
    lastMockNotice_ = res.message;
    return res;
  }
  if (actionId == "title.options" || actionId == "menubar.options") {
    returnMode_ = mode_;
    mode_ = UiScreenMode::Options;
    res.kind = UiActionKind::OpenOptions;
    res.nextMode = mode_;
    return res;
  }
  if (actionId == "title.exit" || actionId == "menubar.exit") {
    returnMode_ = mode_;
    mode_ = UiScreenMode::ExitConfirm;
    res.kind = UiActionKind::OpenExitConfirm;
    res.nextMode = mode_;
    return res;
  }
  if (actionId == "menubar.title") {
    mode_ = UiScreenMode::Title;
    res.kind = UiActionKind::ReturnToPrevious;
    res.nextMode = mode_;
    return res;
  }
  if (actionId == "menubar.subtitles" || actionId == "opt.toggle_text_view") {
    options_.textViewEnabled = !options_.textViewEnabled;
    res.kind = UiActionKind::ToggleOption;
    return res;
  }
  if (actionId == "opt.back") {
    mode_ = returnMode_;
    res.kind = UiActionKind::ReturnToPrevious;
    res.nextMode = mode_;
    return res;
  }
  if (actionId == "exit.no") {
    mode_ = returnMode_;
    res.kind = UiActionKind::ReturnToPrevious;
    res.nextMode = mode_;
    return res;
  }
  if (actionId == "exit.yes") {
    mode_ = UiScreenMode::ExitConfirmed;
    res.kind = UiActionKind::ConfirmExit;
    res.nextMode = mode_;
    return res;
  }
  if (actionId == "opt.bgm_step") {
    options_.bgmVolume =
        options_.bgmVolume >= 0.99f ? 0.0f : std::min(1.0f, options_.bgmVolume + 0.2f);
    ApplyOptionsToAudioMixer();
    res.kind = UiActionKind::AdjustVolume;
    return res;
  }
  if (actionId == "opt.se_step") {
    options_.seVolume =
        options_.seVolume >= 0.99f ? 0.0f : std::min(1.0f, options_.seVolume + 0.2f);
    ApplyOptionsToAudioMixer();
    res.kind = UiActionKind::AdjustVolume;
    return res;
  }
  if (actionId == "opt.voice_step") {
    options_.voiceVolume =
        options_.voiceVolume >= 0.99f ? 0.0f : std::min(1.0f, options_.voiceVolume + 0.2f);
    ApplyOptionsToAudioMixer();
    res.kind = UiActionKind::AdjustVolume;
    return res;
  }
  if (actionId == "opt.toggle_mute") {
    options_.masterMuted = !options_.masterMuted;
    ApplyOptionsToAudioMixer();
    res.kind = UiActionKind::ToggleOption;
    return res;
  }
  if (actionId == "opt.toggle_men_voice") {
    options_.menVoiceEnabled = !options_.menVoiceEnabled;
    res.kind = UiActionKind::ToggleOption;
    return res;
  }
  if (actionId == "opt.toggle_skip") {
    options_.skipReadOnly = !options_.skipReadOnly;
    res.kind = UiActionKind::ToggleOption;
    return res;
  }
  if (actionId == "opt.toggle_aspect") {
    options_.widescreen16x9 = !options_.widescreen16x9;
    res.kind = UiActionKind::ToggleOption;
    return res;
  }
  return res;
}

UiActionResult CrossDaysEnglishUiPrototype::HandlePointerClick(float logicalX,
                                                               float logicalY) {
  if (mode_ == UiScreenMode::ExitConfirmed)
    return {};
  if (mode_ == UiScreenMode::InSceneWithMenuBar && !menuBarOpen_)
    return {};
  const auto it = layouts_.find(mode_);
  if (it == layouts_.end())
    return {};
  for (const auto &ctrl : it->second.controls) {
    if (logicalX >= ctrl.rect.x && logicalX <= ctrl.rect.x + ctrl.rect.w &&
        logicalY >= ctrl.rect.y && logicalY <= ctrl.rect.y + ctrl.rect.h) {
      return TriggerAction(ctrl.actionId);
    }
  }
  return {};
}

void CrossDaysEnglishUiPrototype::DrawTextCentered(
    Kotonoha::RendererRef renderer, const std::string &text,
    const SDL_FRect &box, SDL_Color color) {
  TTF_Font *font = uiFont_.get();
  if (font == nullptr || text.empty())
    return;
  Kotonoha::SurfacePtr surf(
      TTF_RenderText_Blended(font, text.c_str(), text.size(), color));
  if (!surf)
    return;
  Kotonoha::TexturePtr tex(
      SDL_CreateTextureFromSurface(&renderer, surf.get()));
  if (!tex)
    return;
  const float w = static_cast<float>(surf->w);
  const float h = static_cast<float>(surf->h);
  const SDL_FRect dst{box.x + (box.w - w) * 0.5f, box.y + (box.h - h) * 0.5f,
                      w, h};
  SDL_RenderTexture(&renderer, tex.get(), nullptr, &dst);
}

void CrossDaysEnglishUiPrototype::Render(Kotonoha::RendererRef renderer) {
  if (mode_ == UiScreenMode::ExitConfirmed)
    return;

  SDL_SetRenderDrawBlendMode(&renderer, SDL_BLENDMODE_BLEND);

  if (mode_ == UiScreenMode::InSceneWithMenuBar) {
    if (!menuBarOpen_)
      return;
    const SDL_FRect bar{0.0f, 0.0f, 1280.0f, 76.0f};
    SDL_SetRenderDrawColor(&renderer, 20, 24, 38, 225);
    SDL_RenderFillRect(&renderer, &bar);
    for (const auto &ctrl : layouts_.at(mode_).controls) {
      SDL_SetRenderDrawColor(&renderer, ctrl.isMock ? 65 : 44,
                             ctrl.isMock ? 65 : 88, ctrl.isMock ? 80 : 148,
                             235);
      SDL_RenderFillRect(&renderer, &ctrl.rect);
      SDL_SetRenderDrawColor(&renderer, 210, 220, 240, 255);
      SDL_RenderRect(&renderer, &ctrl.rect);
      DrawTextCentered(renderer, catalog_.Text(ctrl.labelKey), ctrl.rect,
                       {245, 248, 255, 255});
    }
    return;
  }

  // Full screen backdrop for Title / Options / ExitConfirm
  SDL_SetRenderDrawColor(&renderer, 18, 22, 36, 255);
  SDL_RenderClear(&renderer);

  // Header panel
  const SDL_FRect header{120.0f, 40.0f, 1040.0f, 92.0f};
  SDL_SetRenderDrawColor(&renderer, 30, 38, 62, 240);
  SDL_RenderFillRect(&renderer, &header);
  SDL_SetRenderDrawColor(&renderer, 120, 150, 210, 255);
  SDL_RenderRect(&renderer, &header);

  const std::string heading =
      mode_ == UiScreenMode::Title
          ? catalog_.Text("ui.title.heading")
      : mode_ == UiScreenMode::Options
          ? catalog_.Text("ui.options.heading")
          : catalog_.Text("ui.exit.heading");
  DrawTextCentered(renderer, heading, header, {255, 255, 255, 255});

  if (mode_ == UiScreenMode::ExitConfirm) {
    const SDL_FRect promptBox{240.0f, 260.0f, 800.0f, 80.0f};
    DrawTextCentered(renderer, catalog_.Text("ui.exit.prompt"), promptBox,
                     {240, 240, 245, 255});
  }

  const auto fmtPct = [](float v) {
    return std::to_string(static_cast<int>(std::lround(v * 100.0f))) + "%";
  };

  for (const auto &ctrl : layouts_.at(mode_).controls) {
    std::string text = catalog_.Text(ctrl.labelKey);
    if (ctrl.actionId == "opt.bgm_step")
      text += ": " + fmtPct(options_.bgmVolume);
    else if (ctrl.actionId == "opt.se_step")
      text += ": " + fmtPct(options_.seVolume);
    else if (ctrl.actionId == "opt.voice_step")
      text += ": " + fmtPct(options_.voiceVolume);
    else if (ctrl.actionId == "opt.toggle_mute")
      text += ": " + catalog_.Text(options_.masterMuted ? "ui.options.on"
                                                        : "ui.options.off");
    else if (ctrl.actionId == "opt.toggle_men_voice")
      text += ": " + catalog_.Text(options_.menVoiceEnabled ? "ui.options.on"
                                                            : "ui.options.off");
    else if (ctrl.actionId == "opt.toggle_text_view")
      text += ": " + catalog_.Text(options_.textViewEnabled ? "ui.options.on"
                                                            : "ui.options.off");
    else if (ctrl.actionId == "opt.toggle_skip")
      text += ": " + catalog_.Text(options_.skipReadOnly ? "ui.options.on"
                                                         : "ui.options.off");
    else if (ctrl.actionId == "opt.toggle_aspect")
      text += ": " + catalog_.Text(options_.widescreen16x9 ? "ui.options.on"
                                                           : "ui.options.off");

    SDL_SetRenderDrawColor(&renderer, ctrl.isMock ? 62 : 46,
                           ctrl.isMock ? 62 : 84, ctrl.isMock ? 74 : 142, 240);
    SDL_RenderFillRect(&renderer, &ctrl.rect);
    SDL_SetRenderDrawColor(&renderer, 200, 215, 245, 255);
    SDL_RenderRect(&renderer, &ctrl.rect);
    DrawTextCentered(renderer, text, ctrl.rect, {245, 248, 255, 255});
  }
}

} // namespace CrossDays
