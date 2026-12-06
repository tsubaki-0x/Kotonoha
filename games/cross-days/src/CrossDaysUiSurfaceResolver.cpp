#include <CrossDays/CrossDaysUiSurfaceResolver.hpp>
#include <Kotonoha/media/MediaDecoder.hpp>

#include <algorithm>
#include <cmath>
#include <exception>

namespace CrossDays {
namespace {

std::string NormalizeAssetKey(std::string_view p) {
  std::string out;
  out.reserve(p.size());
  for (char c : p) {
    out.push_back(c == '\\' ? '/' : c);
  }
  while (!out.empty() && out.front() == '/')
    out.erase(out.begin());
  return out;
}

std::string UpperAscii(std::string_view s) {
  std::string out(s);
  for (char &c : out) {
    if (c >= 'a' && c <= 'z')
      c = static_cast<char>(c - 'a' + 'A');
  }
  return out;
}

void DrawLocalizedCaptionBox(Kotonoha::RendererRef renderer, TTF_Font *font,
                             const UiDrawOp &op, const SDL_FRect &dst,
                             float screenFadeAlpha) {
  const std::uint8_t effAlpha = static_cast<std::uint8_t>(std::clamp(
      std::lround(static_cast<double>(op.alpha) * screenFadeAlpha), 0L, 255L));
  SDL_SetRenderDrawBlendMode(&renderer, SDL_BLENDMODE_BLEND);

  if (op.bgTint.a > 0u) {
    const std::uint8_t bgA = static_cast<std::uint8_t>(std::clamp(
        std::lround(static_cast<double>(op.bgTint.a) * screenFadeAlpha), 0L,
        255L));
    SDL_SetRenderDrawColor(&renderer, op.bgTint.r, op.bgTint.g, op.bgTint.b,
                           bgA);
    SDL_RenderFillRect(&renderer, &dst);
  }

  if (font == nullptr || op.text.empty())
    return;

  // Render crisp drop-shadowed caption centered or left-aligned inside dst.
  SDL_Color shadowCol{12, 16, 24, effAlpha};
  SDL_Color fgCol{op.color.r, op.color.g, op.color.b, effAlpha};

  Kotonoha::SurfacePtr shadowSurf(
      TTF_RenderText_Blended(font, op.text.c_str(), 0, shadowCol));
  Kotonoha::SurfacePtr fgSurf(
      TTF_RenderText_Blended(font, op.text.c_str(), 0, fgCol));
  if (!fgSurf)
    return;

  float drawW = static_cast<float>(fgSurf->w);
  float drawH = static_cast<float>(fgSurf->h);
  const float maxW = std::max(8.0f, dst.w - 6.0f);
  const float maxH = std::max(8.0f, dst.h - 4.0f);
  const float fitScale =
      std::min({1.0f, maxW / std::max(1.0f, drawW), maxH / std::max(1.0f, drawH)});
  drawW *= fitScale;
  drawH *= fitScale;

  const float tx = op.centered ? (dst.x + (dst.w - drawW) * 0.5f) : (dst.x + 6.0f);
  const float ty = dst.y + (dst.h - drawH) * 0.5f;

  // Drop shadow ONLY when enabled and on transparent overlays (e.g. Telop /
  // gameplay text); flat Cross Days UI surfaces render crisp unshadowed glyphs.
  if (shadowSurf && op.dropShadow && op.bgTint.a < 250u) {
    Kotonoha::TexturePtr sTex(
        SDL_CreateTextureFromSurface(&renderer, shadowSurf.get()));
    if (sTex) {
      SDL_SetTextureBlendMode(sTex.get(), SDL_BLENDMODE_BLEND);
      const SDL_FRect sDst{tx + 1.0f, ty + 1.0f, drawW, drawH};
      SDL_RenderTexture(&renderer, sTex.get(), nullptr, &sDst);
    }
  }
  Kotonoha::TexturePtr fTex(
      SDL_CreateTextureFromSurface(&renderer, fgSurf.get()));
  if (fTex) {
    SDL_SetTextureBlendMode(fTex.get(), SDL_BLENDMODE_BLEND);
    const SDL_FRect fDst{tx, ty, drawW, drawH};
    SDL_RenderTexture(&renderer, fTex.get(), nullptr, &fDst);
  }
}

} // namespace

CrossDaysUiSurfaceResolver::CrossDaysUiSurfaceResolver(
    Kotonoha::Engine &engine, std::shared_ptr<Kotonoha::AssetProvider> assets)
    : engine_(engine), assets_(std::move(assets)) {}

CrossDaysUiSurfaceResolver::~CrossDaysUiSurfaceResolver() { Shutdown(); }

void CrossDaysUiSurfaceResolver::Shutdown() {
  if (sfxPlayer_) {
    sfxPlayer_->stop();
    sfxPlayer_.reset();
  }
  for (auto &slot : menuBarNoteSlots_) {
    if (slot) {
      slot->stop();
      slot.reset();
    }
  }
  cmapCache_.clear();
  originalTextureCache_.clear();
}

std::string CrossDaysUiSurfaceResolver::ResolveSystemAsset(
    std::string_view logicalPath) const {
  if (!assets_ || logicalPath.empty())
    return {};
  const std::string norm = NormalizeAssetKey(logicalPath);
  if (assets_->contains(norm))
    return norm;
  const std::string upper = UpperAscii(norm);
  if (assets_->contains(upper))
    return upper;
  if (upper.rfind("SYSTEM/", 0u) != 0u) {
    const std::string prefixed = "System/" + norm;
    if (assets_->contains(prefixed))
      return prefixed;
    const std::string prefixedUpper = "SYSTEM/" + upper;
    if (assets_->contains(prefixedUpper))
      return prefixedUpper;
  } else {
    const std::string stripped = norm.substr(7u);
    if (assets_->contains(stripped))
      return stripped;
    const std::string strippedUpper = upper.substr(7u);
    if (assets_->contains(strippedUpper))
      return strippedUpper;
  }
  return {};
}

SDL_Texture *CrossDaysUiSurfaceResolver::ResolveTexture(
    Kotonoha::RendererRef renderer, std::string_view logicalPath,
    bool forceLayer1Original) {
  if (!assets_)
    return nullptr;
  const std::string resolved = ResolveSystemAsset(logicalPath);
  if (resolved.empty())
    return nullptr;
  if (forceLayer1Original) {
    const std::string key = UpperAscii(resolved);
    const auto it = originalTextureCache_.find(key);
    if (it != originalTextureCache_.end())
      return it->second.get();
    try {
      const auto bytes =
          assets_->read(resolved, Kotonoha::AssetSource::Original);
      auto surf = Kotonoha::MediaDecoder::decodePicture(bytes, 0.0);
      if (!surf)
        return nullptr;
      Kotonoha::TexturePtr tex(
          SDL_CreateTextureFromSurface(&renderer, surf.get()));
      if (!tex)
        return nullptr;
      SDL_Texture *raw = tex.get();
      originalTextureCache_.emplace(key, std::move(tex));
      return raw;
    } catch (const std::exception &) {
      return nullptr;
    }
  }
  try {
    return &assets_->texture(renderer, resolved);
  } catch (const std::exception &) {
    return nullptr;
  }
}

const CrossDaysCmap *
CrossDaysUiSurfaceResolver::LoadCmapForGrid(std::string_view baseStem,
                                            ResolutionGrid grid) {
  if (!assets_)
    return nullptr;
  const auto layout = CrossDaysUiLayout::ForGrid(grid);
  const std::string stem = NormalizeAssetKey(baseStem);
  const std::string key = UpperAscii(stem + layout.cmapSuffix + ".CMAP");
  const auto it = cmapCache_.find(key);
  if (it != cmapCache_.end())
    return &it->second;

  const std::vector<std::string> candidates = {
      stem + layout.cmapSuffix + ".CMAP",
      stem + "_WIDE_FULL.CMAP",
      stem + "_WIDE.CMAP",
      stem + ".CMAP",
  };
  for (const auto &cand : candidates) {
    const std::string resolved = ResolveSystemAsset(cand);
    if (resolved.empty())
      continue;
    try {
      const auto bytes = assets_->read(resolved);
      CrossDaysCmap parsed;
      CmapParseError err;
      if (parsed.Parse(bytes.data(), bytes.size(), &err)) {
        auto [inserted, _] = cmapCache_.emplace(key, std::move(parsed));
        return &inserted->second;
      }
    } catch (const std::exception &) {
    }
  }
  return nullptr;
}

const CrossDaysCmap *
CrossDaysUiSurfaceResolver::LoadMenuBarCmap(ResolutionGrid grid) {
  if (!assets_)
    return nullptr;
  // Retail System.GPK MenuBar CMAPs:
  //   800x600 / 800x450 -> MENUBAR/MENUBAR.CMAP (800x75, preserves ID 12)
  //   1024x576          -> MENUBAR/MENUBAR_WIDE_NOTE.CMAP (1024x96, ID 12)
  //   1280x720          -> MENUBAR/MENUBAR_WIDE_FULL.CMAP (1280x120, ID 12)
  std::string stem = "MENUBAR/MENUBAR";
  if (grid == ResolutionGrid::Res1280x720)
    stem = "MENUBAR/MENUBAR_WIDE_FULL";
  else if (grid == ResolutionGrid::Res1024x576)
    stem = "MENUBAR/MENUBAR_WIDE_NOTE";

  const std::string key = UpperAscii(stem + ".CMAP");
  const auto it = cmapCache_.find(key);
  if (it != cmapCache_.end())
    return &it->second;

  const std::string resolved = ResolveSystemAsset(stem + ".CMAP");
  if (resolved.empty())
    return nullptr;
  try {
    const auto bytes = assets_->read(resolved);
    CrossDaysCmap parsed;
    CmapParseError err;
    if (parsed.Parse(bytes.data(), bytes.size(), &err)) {
      auto [inserted, _] = cmapCache_.emplace(key, std::move(parsed));
      return &inserted->second;
    }
  } catch (const std::exception &) {
  }
  return nullptr;
}

const CrossDaysCmap *
CrossDaysUiSurfaceResolver::LoadSelectCmap(int choiceCount,
                                           ResolutionGrid grid) {
  if (!assets_)
    return nullptr;
  const int n = (choiceCount <= 1) ? 1 : 2;
  const bool note = (grid == ResolutionGrid::Res1024x576);
  const std::string path =
      "SELECT/SELECT_" + std::to_string(n) + (note ? "_NOTE.CMAP" : "_FULL.CMAP");
  const std::string key = UpperAscii(path);
  const auto it = cmapCache_.find(key);
  if (it != cmapCache_.end())
    return &it->second;

  const std::string resolved = ResolveSystemAsset(path);
  if (resolved.empty())
    return nullptr;
  try {
    const auto bytes = assets_->read(resolved);
    CrossDaysCmap parsed;
    CmapParseError err;
    if (parsed.Parse(bytes.data(), bytes.size(), &err)) {
      auto [inserted, _] = cmapCache_.emplace(key, std::move(parsed));
      return &inserted->second;
    }
  } catch (const std::exception &) {
  }
  return nullptr;
}

void CrossDaysUiSurfaceResolver::ExecutePlan(
    Kotonoha::RendererRef renderer, const UiRenderPlan &plan,
    ResolutionGrid grid, bool enableEnglishOverlays, TTF_Font *uiFont,
    TTF_Font *smallFont, float screenFadeAlpha, TTF_Font *largeFont) {
  const auto layout = CrossDaysUiLayout::ForGrid(grid);
  const float fade = std::clamp(screenFadeAlpha, 0.0f, 1.0f);

  for (const auto &op : plan.ops) {
    const SDL_FRect dst = layout.ProjectToLogical1280x720(
        op.dstBase.x, op.dstBase.y, op.dstBase.w, op.dstBase.h);
    const std::uint8_t effAlpha = static_cast<std::uint8_t>(
        std::clamp(std::lround(static_cast<double>(op.alpha) * fade), 0L, 255L));

    switch (op.kind) {
    case UiDrawKind::FullTexture:
    case UiDrawKind::SpriteCrop: {
      SDL_Texture *tex =
          ResolveTexture(renderer, op.textureAssetId, op.forceLayer1Original);
      if (tex == nullptr)
        break;
      SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
      SDL_SetTextureAlphaMod(tex, effAlpha);
      SDL_SetTextureColorMod(tex, op.color.r, op.color.g, op.color.b);
      if (op.hasSrc) {
        SDL_RenderTexture(&renderer, tex, &op.src, &dst);
      } else {
        SDL_RenderTexture(&renderer, tex, nullptr, &dst);
      }
      SDL_SetTextureAlphaMod(tex, 255u);
      SDL_SetTextureColorMod(tex, 255u, 255u, 255u);
      break;
    }
    case UiDrawKind::SolidRect: {
      SDL_SetRenderDrawBlendMode(&renderer, SDL_BLENDMODE_BLEND);
      const std::uint8_t a = static_cast<std::uint8_t>(std::clamp(
          std::lround(static_cast<double>(op.color.a) * fade), 0L, 255L));
      SDL_SetRenderDrawColor(&renderer, op.color.r, op.color.g, op.color.b, a);
      SDL_RenderFillRect(&renderer, &dst);
      break;
    }
    case UiDrawKind::LocalizedCaption: {
      if (!enableEnglishOverlays && op.bgTint.a == 0u && op.text.empty())
        break;
      TTF_Font *chosen = uiFont;
      if (op.fontSizePx >= 22 && largeFont != nullptr)
        chosen = largeFont;
      else if (op.fontSizePx <= 13 && smallFont != nullptr)
        chosen = smallFont;
      DrawLocalizedCaptionBox(renderer, chosen, op, dst, fade);
      break;
    }
    }
  }
}

const char *CrossDaysUiSurfaceResolver::UiSfxAssetId(UiSfxKind kind) noexcept {
  if (kind == UiSfxKind::Cancel)
    return "Se/SYS/SECANCEL.OGG";
  if (kind == UiSfxKind::Select)
    return "Se/SYS/SESELECT.OGG";
  return "Se/SYS/SECLICK.OGG";
}

bool CrossDaysUiSurfaceResolver::PlayUiSfx(UiSfxKind kind,
                                           Kotonoha::RendererRef renderer) {
  if (!assets_)
    return false;
  const char *raw = UiSfxAssetId(kind);

  std::string resolved;
  for (const std::string &cand :
       {std::string(raw), std::string("SYS/") + (kind == UiSfxKind::Cancel
                                                     ? "SECANCEL.OGG"
                                                     : (kind == UiSfxKind::Select
                                                            ? "SESELECT.OGG"
                                                            : "SECLICK.OGG"))}) {
    if (assets_->contains(cand)) {
      resolved = cand;
      break;
    }
  }
  if (resolved.empty())
    return false;
  try {
    if (!sfxPlayer_) {
      sfxPlayer_ = std::make_unique<Kotonoha::MediaPlayer>(engine_.GetAudio());
    }
    sfxPlayer_->stop();
    sfxPlayer_->open(*assets_, resolved, true, "se");
    sfxPlayer_->setPaused(false);
    sfxPlayer_->update(renderer);
    ++sfxTriggerCount_;
    return true;
  } catch (const std::exception &) {
    return false;
  }
}

void CrossDaysUiSurfaceResolver::UpdateUiSfx(Kotonoha::RendererRef renderer) {
  if (sfxPlayer_ && sfxPlayer_->isOpen()) {
    sfxPlayer_->update(renderer);
    if (sfxPlayer_->finished()) {
      sfxPlayer_->stop();
    }
  }
  UpdateMenuBarNotes(renderer);
}

std::string
CrossDaysUiSurfaceResolver::MenuBarNoteAssetId(int noteNumber1Based) {
  const int clamped = std::clamp(noteNumber1Based, 1, kMenuBarNoteCount);
  char buf[48];
  std::snprintf(buf, sizeof(buf), "Bgm/CD_BGM/cdbgm03_%02d.OGG", clamped);
  return std::string(buf);
}

int CrossDaysUiSurfaceResolver::PlayMenuBarNote(
    int noteNumber1Based, Kotonoha::RendererRef renderer,
    std::string *resolvedAssetOut) {
  if (resolvedAssetOut != nullptr)
    resolvedAssetOut->clear();
  if (!assets_)
    return -1;

  // Poll finished slots first (matching CrossDays.exe FUN_00412ab0).
  UpdateMenuBarNotes(renderer);

  // Exact CrossDays.exe FUN_00412c60: scan 8 slots for the FIRST empty slot.
  // If all 8 slots are currently playing, return without interrupting any!
  int freeSlot = -1;
  for (std::size_t i = 0u; i < kMenuBarNotePoolSize; ++i) {
    if (!menuBarNoteSlots_[i] || !menuBarNoteSlots_[i]->isOpen()) {
      freeSlot = static_cast<int>(i);
      break;
    }
  }
  if (freeSlot < 0)
    return -1;

  const int clamped = std::clamp(noteNumber1Based, 1, kMenuBarNoteCount);
  char stem[48];
  std::snprintf(stem, sizeof(stem), "CD_BGM/cdbgm03_%02d", clamped);
  char stemUpper[48];
  std::snprintf(stemUpper, sizeof(stemUpper), "CD_BGM/CWBGM03_%02d", clamped);
  (void)stemUpper;

  std::string resolved;
  const std::string baseLow(stem);
  const std::string baseUp = UpperAscii(baseLow);
  for (const std::string &cand : {
           "Bgm/" + baseLow + ".OGG",
           "Bgm/" + baseLow + ".ogg",
           "BGM/" + baseUp + ".OGG",
           "BGM/" + baseLow + ".OGG",
           baseLow + ".OGG",
           baseLow + ".ogg",
           baseUp + ".OGG",
       }) {
    if (assets_->contains(cand)) {
      resolved = cand;
      break;
    }
  }
  if (resolved.empty())
    return -1;

  try {
    auto &slot = menuBarNoteSlots_[static_cast<std::size_t>(freeSlot)];
    if (!slot) {
      slot = std::make_unique<Kotonoha::MediaPlayer>(engine_.GetAudio());
    }
    // Exact FUN_00412c60: channel 1 ("se" -> SeVolume + Mute), audio-only OGG,
    // fixed playbackRate 1.0f, never paused by gameplay pause!
    slot->stop();
    slot->open(*assets_, resolved, true, "se");
    slot->setPlaybackRate(1.0);
    slot->setPaused(false);
    slot->update(renderer);
    ++menuBarNoteTriggerCount_;
    peakMenuBarNoteSlots_ =
        std::max(peakMenuBarNoteSlots_, ActiveMenuBarNoteSlotCount());
    if (resolvedAssetOut != nullptr)
      *resolvedAssetOut = resolved;
    return freeSlot;
  } catch (const std::exception &) {
    return -1;
  }
}

void CrossDaysUiSurfaceResolver::UpdateMenuBarNotes(
    Kotonoha::RendererRef renderer) {
  for (auto &slot : menuBarNoteSlots_) {
    if (slot && slot->isOpen()) {
      slot->update(renderer);
      if (slot->finished()) {
        slot->stop();
      }
    }
  }
}

std::size_t
CrossDaysUiSurfaceResolver::ActiveMenuBarNoteSlotCount() const noexcept {
  std::size_t active = 0u;
  for (const auto &slot : menuBarNoteSlots_) {
    if (slot && slot->isOpen() && !slot->finished()) {
      ++active;
    }
  }
  return active;
}

const std::vector<UiLocalizationSurfaceEntry> &
CrossDaysUiSurfaceResolver::CanonicalLocalizationManifest() {
  static const std::vector<UiLocalizationSurfaceEntry> kManifest = {
      {"System/TITLE/TITLE.PNG", "Ex01/ENG/IMG/TITLE.PNG", 800, 450, false,
       "LAYER2_EXACT_EX01_GPK"},
      {"System/TITLE/TITLE_CHIP.PNG", "Ex01/ENG/IMG/TITLE_CHIP.PNG", 463, 86,
       false, "LAYER2_EXACT_EX01_GPK"},
      {"System/EXIT/POPUP_EXIT.PNG", "Ex01/ENG/IMG/EXIT_EXIT.PNG", 800, 450,
       false, "LAYER2_EXACT_EX01_GPK"},
      {"System/EXIT/POPUP_TITLE.PNG", "Ex01/ENG/IMG/EXIT_TITLE.PNG", 800, 450,
       false, "LAYER2_EXACT_EX01_GPK"},
      {"System/EXIT/POPUP_CHIP.PNG", "Ex01/ENG/IMG/EXIT_CHIP.PNG", 252, 44,
       false, "LAYER2_EXACT_EX01_GPK"},
      {"System/MENUBAR/MENUBAR.PNG", "Ex01/ENG/MENU/MENUBAR.PNG", 800, 75,
       false, "LAYER2_EXACT_EX01_GPK"},
      {"System/MENUBAR/MENUBAR_CHIP.PNG", "Ex01/ENG/MENU/MENUBAR_CHIP.PNG", 498,
       308, false, "LAYER2_EXACT_EX01_GPK"},
      {"System/SAVELOAD/SAVE.PNG", "Ex01/ENG/SAVELD/SAVE.PNG", 800, 450, false,
       "LAYER2_EXACT_EX01_GPK"},
      {"System/SAVELOAD/LOAD.PNG", "Ex01/ENG/SAVELD/LOAD.PNG", 800, 450, false,
       "LAYER2_EXACT_EX01_GPK"},
      {"System/SAVELOAD/POPUP_SAVE.PNG", "Ex01/ENG/SAVELD/POPUP_SAVE.PNG", 800,
       450, false, "LAYER2_EXACT_EX01_GPK"},
      {"System/SAVELOAD/POPUP_LOAD.PNG", "Ex01/ENG/SAVELD/POPUP_LOAD.PNG", 800,
       450, false, "LAYER2_EXACT_EX01_GPK"},
      {"System/SAVELOAD/SAVELOAD_CHIP.PNG", "Ex01/ENG/SAVELD/SAVELOAD_CHIP.PNG",
       581, 609, false, "LAYER2_EXACT_EX01_GPK"},
      {"System/REPLAY/REPLAY.PNG", "Ex01/ENG/RPLY/REPLAY.PNG", 800, 450, false,
       "LAYER2_EXACT_EX01_GPK"},
      {"System/REPLAY/REPLAY_CHIP.PNG", "Ex01/ENG/RPLY/REPLAY_CHIP.PNG", 501,
       421, false, "LAYER2_EXACT_EX01_GPK"},
      {"System/ROUTEMAP/ROUTEMAP01..04.PNG",
       "Ex01/ENG/ROUTEM/ROUTEMAP01..04.PNG", 800, 450, false,
       "LAYER2_EXACT_EX01_GPK"},
      {"System/ROUTEMAP/ROUTEMAP01..04_CHIP.PNG",
       "Ex01/ENG/ROUTEM/ROUTEMAP01..04_CHIP.PNG", 774, 159, false,
       "LAYER2_EXACT_EX01_GPK"},
      {"System/OPTION/OPTION.PNG", "Ex01/ENG/IMG/OPTION.PNG", 800, 450, false,
       "LAYER2_EXACT_EX01_GPK"},
      {"System/OPTION/OPTION_CHIP.PNG", "Ex01/ENG/IMG/OPTION_CHIP.PNG", 649,
       327, false, "LAYER2_EXACT_EX01_GPK"},
      {"System/SCREEN/TELOP/TELOP01..04.PNG",
       "Ex01/ENG/TITLETELOP/TELOP01..04.PNG", 800, 452, false,
       "LAYER2_EXACT_EX01_GPK"},
      {"System/BACKLOG/BACKLOG.PNG + OPTION/SOMCON*.PNG",
       "NONE (untranslated in patch)", 800, 450, false,
       "LAYER1_RETAIL_UNMODIFIED"},
  };
  return kManifest;
}

} // namespace CrossDays
