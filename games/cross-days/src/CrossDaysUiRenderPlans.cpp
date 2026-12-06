#include <CrossDays/CrossDaysUiRenderPlans.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace CrossDays {
namespace {

std::string ParseQuotedIniKey(std::string_view text, std::string_view key) {
  const std::string needle = "[" + std::string(key) + "]=\"";
  const std::size_t pos = text.find(needle);
  if (pos == std::string_view::npos)
    return {};
  const std::size_t start = pos + needle.size();
  const std::size_t end = text.find('"', start);
  if (end == std::string_view::npos)
    return {};
  return std::string(text.substr(start, end - start));
}

int ParseIntIniKey(std::string_view text, std::string_view key, int fallback) {
  const std::string v = ParseQuotedIniKey(text, key);
  if (v.empty())
    return fallback;
  try {
    return std::stoi(v);
  } catch (...) {
    return fallback;
  }
}

UiDrawOp MakeFullTexture(std::string assetId, float dx = 0.0f, float dy = 0.0f,
                         float w = 800.0f, float h = 450.0f,
                         std::uint8_t alpha = 255u) {
  UiDrawOp op;
  op.kind = UiDrawKind::FullTexture;
  op.textureAssetId = std::move(assetId);
  op.dstBase = {dx, dy, w, h};
  op.alpha = alpha;
  return op;
}

UiDrawOp MakeChipSprite(std::string assetId, const CrossDaysSpriteRecord &r,
                        std::uint8_t alpha = 255u) {
  UiDrawOp op;
  op.kind = UiDrawKind::SpriteCrop;
  op.textureAssetId = std::move(assetId);
  op.hasSrc = true;
  op.src = {r.sx, r.sy, r.w, r.h};
  op.dstBase = {r.dx, r.dy, r.w, r.h};
  op.alpha = alpha;
  return op;
}

UiDrawOp MakeChipSpriteScaled(std::string assetId, SDL_FRect src,
                              SDL_FRect dst, std::uint8_t alpha = 255u) {
  UiDrawOp op;
  op.kind = UiDrawKind::SpriteCrop;
  op.textureAssetId = std::move(assetId);
  op.hasSrc = true;
  op.src = src;
  op.dstBase = dst;
  op.alpha = alpha;
  return op;
}

UiDrawOp MakeSolidRect(float dx, float dy, float w, float h, SDL_Color color) {
  UiDrawOp op;
  op.kind = UiDrawKind::SolidRect;
  op.dstBase = {dx, dy, w, h};
  op.color = color;
  return op;
}

UiDrawOp MakeCaption(float dx, float dy, float w, float h, std::string text,
                     SDL_Color fg, SDL_Color bgTint, bool centered = true,
                     int fontSizePx = 15, bool dropShadow = true) {
  UiDrawOp op;
  op.kind = UiDrawKind::LocalizedCaption;
  op.dstBase = {dx, dy, w, h};
  op.text = std::move(text);
  op.color = fg;
  op.bgTint = bgTint;
  op.centered = centered;
  op.fontSizePx = fontSizePx;
  op.dropShadow = dropShadow;
  return op;
}

// Compute bbox of a CMAP ID scaled to 800x450 base coordinates.
bool FindCmapIdBox800x450(const CrossDaysCmap *cmap, std::uint8_t targetId,
                          SDL_FRect *outRect) {
  if (cmap == nullptr || outRect == nullptr || cmap->Width() <= 0 ||
      cmap->Height() <= 0) {
    return false;
  }
  const int w = cmap->Width();
  const int h = cmap->Height();
  const auto &px = cmap->Regions();
  int minX = w, minY = h, maxX = -1, maxY = -1;
  for (int y = 0; y < h; ++y) {
    const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(w);
    for (int x = 0; x < w; ++x) {
      if (px[row + static_cast<std::size_t>(x)] == targetId) {
        if (x < minX) minX = x;
        if (x > maxX) maxX = x;
        if (y < minY) minY = y;
        if (y > maxY) maxY = y;
      }
    }
  }
  if (maxX < minX)
    return false;
  const float sx = 800.0f / static_cast<float>(w);
  const float sy = 450.0f / static_cast<float>(h);
  *outRect = {minX * sx, minY * sy, (maxX - minX + 1) * sx,
              (maxY - minY + 1) * sy};
  return true;
}

} // namespace

CrossDaysBootConfig
CrossDaysBootConfig::LoadFromProvider(const Kotonoha::AssetProvider *assets) {
  CrossDaysBootConfig cfg;
  if (assets == nullptr)
    return cfg;

  auto readIniText = [&](const char *candA, const char *candB) -> std::string {
    for (const char *c : {candA, candB}) {
      if (assets->contains(c)) {
        try {
          const auto raw = assets->read(c);
          return std::string(reinterpret_cast<const char *>(raw.data()),
                             raw.size());
        } catch (...) {
        }
      }
    }
    return {};
  };

  const std::string startIni =
      readIniText("Ini/STARTSCRIPT.INI", "STARTSCRIPT.INI");
  if (!startIni.empty()) {
    cfg.movieView = (ParseIntIniKey(startIni, "MovieView", 1) != 0);
    cfg.logoView = (ParseIntIniKey(startIni, "LogoView", 1) != 0);
    cfg.endBgView = (ParseIntIniKey(startIni, "EndBGView", 1) != 0);
    if (auto v = ParseQuotedIniKey(startIni, "StartMode"); !v.empty())
      cfg.startMode = v;
    if (auto v = ParseQuotedIniKey(startIni, "StartScript"); !v.empty())
      cfg.startScript = v;
    if (auto v = ParseQuotedIniKey(startIni, "TitleBGM"); !v.empty())
      cfg.titleBgm = v;
    if (auto v = ParseQuotedIniKey(startIni, "SystemBGM"); !v.empty())
      cfg.systemBgm = v;
    if (auto v = ParseQuotedIniKey(startIni, "LogoFile"); !v.empty())
      cfg.logoFileBase = v;
    if (auto v = ParseQuotedIniKey(startIni, "BaseFile"); !v.empty())
      cfg.titleBaseFile = v;
    if (auto v = ParseQuotedIniKey(startIni, "SystemBase"); !v.empty())
      cfg.systemBaseFile = v;
  }

  const std::string filmIni =
      readIniText("Ini/FILMENGINE.INI", "FILMENGINE.INI");
  if (!filmIni.empty()) {
    cfg.telopInStartTick = ParseIntIniKey(filmIni, "InStart", 24);
    cfg.telopInEndTick = ParseIntIniKey(filmIni, "InEnd", 48);
    cfg.telopOutStartTick = ParseIntIniKey(filmIni, "OutStart", 96);
    cfg.telopOutEndTick = ParseIntIniKey(filmIni, "OutEnd", 120);
  }
  return cfg;
}

bool CrossDaysBootConfig::ShouldTriggerEpisodeTelop(int route,
                                                    int scene) noexcept {
  // Exact CrossDays.exe FUN_004132a0 switch table!
  if (scene != 0)
    return false;
  switch (route) {
  case 2:
  case 4:
  case 5:
  case 6:
  case 7:
  case 8:
  case 9:
  case 10:
  case 27:
  case 28:
    return true;
  default:
    return false;
  }
}

std::string CrossDaysBootConfig::TelopAssetForEpisode(int episode) {
  const int ep = std::clamp(episode, 1, 4);
  char buf[64];
  std::snprintf(buf, sizeof(buf), "System/SCREEN/TELOP/TELOP%02d.PNG", ep);
  return buf;
}

float CrossDaysBootConfig::ComputeTelopAlpha(double elapsedSec) const noexcept {
  const double tick = elapsedSec * 24.0;
  if (tick < static_cast<double>(telopInStartTick) ||
      tick >= static_cast<double>(telopOutEndTick)) {
    return 0.0f;
  }
  if (tick < static_cast<double>(telopInEndTick)) {
    const double span =
        std::max(1.0, static_cast<double>(telopInEndTick - telopInStartTick));
    return static_cast<float>((tick - telopInStartTick) / span);
  }
  if (tick < static_cast<double>(telopOutStartTick)) {
    return 1.0f;
  }
  const double span =
      std::max(1.0, static_cast<double>(telopOutEndTick - telopOutStartTick));
  return static_cast<float>(1.0 - (tick - telopOutStartTick) / span);
}

// Exact SystemMenu.dll .data 0x10022510 (Title 5 buttons, 463x86 TITLE_CHIP)
const std::array<CrossDaysSpriteRecord, 5> &
CrossDaysUiRenderPlans::TitleButtonRects() noexcept {
  static constexpr std::array<CrossDaysSpriteRecord, 5> kTitle = {{
      {0.0f, 339.0f, 91.0f, 85.0f, 1.0f, 1.0f},     // 0: New Game
      {94.0f, 339.0f, 93.0f, 85.0f, 93.0f, 1.0f},   // 1: Load
      {191.0f, 339.0f, 93.0f, 85.0f, 185.0f, 1.0f}, // 2: Replay
      {286.0f, 339.0f, 92.0f, 85.0f, 278.0f, 1.0f}, // 3: Options
      {381.0f, 339.0f, 93.0f, 85.0f, 370.0f, 1.0f}, // 4: Exit
  }};
  return kTitle;
}

// Exact SystemMenu.dll .data 0x1001f6e8 (Exit/Popup 2 buttons, 252x44 CHIP)
const std::array<CrossDaysSpriteRecord, 2> &
CrossDaysUiRenderPlans::PopupButtonRects() noexcept {
  static constexpr std::array<CrossDaysSpriteRecord, 2> kPopup = {{
      {259.0f, 323.0f, 125.0f, 43.0f, 1.0f, 1.0f},   // 0: Yes
      {417.0f, 323.0f, 125.0f, 42.0f, 127.0f, 1.0f}, // 1: No
  }};
  return kPopup;
}

// Exact SystemMenu.dll .data 0x100225a0..0x100229a8 + retail TOP MENUBAR.CMAP
// (800x75 docked at y=0..75 in base 800x450 canvas; all 14 controls preserved!)
const std::array<CrossDaysSpriteRecord, 14> &
CrossDaysUiRenderPlans::MenuBarRects() noexcept {
  static constexpr std::array<CrossDaysSpriteRecord, 14> kBar = {{
      {15.0f, 4.0f, 69.0f, 63.0f, 71.0f, 101.0f},    // ID 1: Auto / Off book
      {128.0f, 7.0f, 96.0f, 39.0f, 1.0f, 1.0f},      // ID 2: Pause / Play
      {229.0f, 7.0f, 47.0f, 39.0f, 98.0f, 1.0f},     // ID 3: Back (|<<)
      {277.0f, 7.0f, 48.0f, 39.0f, 146.0f, 1.0f},    // ID 4: Skip (>>|)
      {331.0f, 7.0f, 48.0f, 39.0f, 195.0f, 1.0f},    // ID 5: Speed >x1
      {380.0f, 7.0f, 47.0f, 39.0f, 244.0f, 1.0f},    // ID 6: Speed >x2
      {428.0f, 7.0f, 49.0f, 39.0f, 292.0f, 1.0f},    // ID 7: Speed >x4
      {478.0f, 7.0f, 48.0f, 39.0f, 342.0f, 1.0f},    // ID 8: Speed >x16
      {527.0f, 7.0f, 48.0f, 39.0f, 391.0f, 1.0f},    // ID 9: Speed >x32
      {133.0f, 48.0f, 99.0f, 19.0f, 1.0f, 229.0f},   // ID 10: SAVE
      {235.0f, 48.0f, 99.0f, 19.0f, 101.0f, 229.0f}, // ID 11: LOAD
      {337.0f, 48.0f, 98.0f, 19.0f, 201.0f, 229.0f}, // ID 12: BACKLOG (preserved!)
      {439.0f, 48.0f, 98.0f, 19.0f, 300.0f, 229.0f}, // ID 13: OPTION
      {540.0f, 48.0f, 99.0f, 19.0f, 399.0f, 229.0f}, // ID 14: TOPMENU
  }};
  return kBar;
}

// Exact SystemMenu.dll .data 0x10022750..0x10022828 (10-frame AUTO animated
// book page flip driven by MenuBar::Render 0x1000d6b0 at 1000/(speedIdx+1) ms
// per frame; frames 0..1 at 0x10022720/0x10022738 are the OFF/ON hover states).
const std::array<CrossDaysSpriteRecord, 10> &
CrossDaysUiRenderPlans::MenuBarAutoBookAnimRects() noexcept {
  static constexpr std::array<CrossDaysSpriteRecord, 10> kAutoFrames = {{
      {15.0f, 4.0f, 69.0f, 63.0f, 211.0f, 101.0f},
      {15.0f, 4.0f, 69.0f, 63.0f, 281.0f, 101.0f},
      {15.0f, 4.0f, 69.0f, 63.0f, 351.0f, 101.0f},
      {15.0f, 4.0f, 69.0f, 63.0f, 421.0f, 101.0f},
      {15.0f, 4.0f, 69.0f, 63.0f, 1.0f, 165.0f},
      {15.0f, 4.0f, 69.0f, 63.0f, 71.0f, 165.0f},
      {15.0f, 4.0f, 69.0f, 63.0f, 141.0f, 165.0f},
      {15.0f, 4.0f, 69.0f, 63.0f, 211.0f, 165.0f},
      {15.0f, 4.0f, 69.0f, 63.0f, 281.0f, 165.0f},
      {15.0f, 4.0f, 69.0f, 63.0f, 351.0f, 165.0f},
  }};
  return kAutoFrames;
}

// Exact CrossDays.exe FUN_00427ac0 + FUN_004285e0/FUN_00428710 + FUN_00428300
// choice slot layout converted cleanly to 800x450 base coordinates for
// CrossDaysUiLayout::ProjectToLogical1280x720.
SDL_FRect CrossDaysUiRenderPlans::ComputeOriginalChoiceSlotRectBase(
    int optionCount, int optionIndex, ResolutionGrid grid) noexcept {
  const int n = (optionCount <= 1) ? 1 : 2;
  const int idx = (n == 1) ? 0 : std::clamp(optionIndex, 0, 1);

  // Exact CrossDays.exe FUN_00427ac0 + FUN_004285e0/8710 + FUN_00428300:
  //   - 1280x720: scale=1.0,  xCenter = 640 (1-opt) / 320, 960 (2-opt), y=680, h=32
  //   - 1024x576: scale=0.8,  xCenter = 512 (1-opt) / 256, 768 (2-opt), y=544, h=25.6
  //   - 800x450:  scale=0.75, xCenter = 400 (1-opt) / 200, 600 (2-opt), y=421.5, h=24
  //   - 800x600:  scale=0.75, xCenter = 400 (1-opt) / 200, 600 (2-opt), y=531.375, h=24
  const auto layout = CrossDaysUiLayout::ForGrid(grid);
  float choiceScale = 1.0f;
  float yPx = 680.0f;
  switch (grid) {
  case ResolutionGrid::Res1280x720:
    choiceScale = 1.0f;
    yPx = (70.0f + 562.0f + 48.0f) * 1.0f; // 680.0
    break;
  case ResolutionGrid::Res1024x576:
    choiceScale = 0.8f;
    yPx = (70.0f + 562.0f + 48.0f) * 0.8f; // 544.0
    break;
  case ResolutionGrid::Res800x450:
    choiceScale = 0.75f;
    yPx = 562.0f * 0.75f; // 421.5
    break;
  case ResolutionGrid::Res800x600:
    choiceScale = 0.75f;
    yPx = (562.0f + 74.5f + 72.0f) * 0.75f; // 531.375
    break;
  }

  const float xCenterPx =
      (n == 1) ? (static_cast<float>(layout.width) * 0.5f)
               : ((idx == 0) ? (static_cast<float>(layout.width) * 0.25f)
                             : (static_cast<float>(layout.width) * 0.75f));
  const float hPx = 32.0f * choiceScale;
  const float wPx = (n == 1 ? 620.0f : 560.0f) * choiceScale;

  // Convert active-grid pixel coords back to 800x450 base coords:
  //   gridPx.x = base.x * layout.scale
  //   gridPx.y = (base.y + layout.yOffset) * layout.scale
  const float baseX = (xCenterPx - wPx * 0.5f) / layout.scale;
  const float baseY = (yPx / layout.scale) - layout.yOffset;
  const float baseW = wPx / layout.scale;
  const float baseH = hPx / layout.scale;
  return SDL_FRect{baseX, baseY, baseW, baseH};
}

// Exact SystemMenu.dll .data 0x100220a0 (Replay 3x3 thumbnail grid, 166x96)
const std::array<CrossDaysSpriteRecord, 9> &
CrossDaysUiRenderPlans::ReplayThumbRects() noexcept {
  static constexpr std::array<CrossDaysSpriteRecord, 9> kThumbs = {{
      {144.0f, 67.0f, 166.0f, 96.0f, 1.0f, 1.0f},
      {317.0f, 67.0f, 166.0f, 96.0f, 168.0f, 1.0f},
      {490.0f, 67.0f, 166.0f, 96.0f, 335.0f, 1.0f},
      {144.0f, 170.0f, 166.0f, 96.0f, 1.0f, 98.0f},
      {317.0f, 170.0f, 166.0f, 96.0f, 168.0f, 98.0f},
      {490.0f, 170.0f, 166.0f, 96.0f, 335.0f, 98.0f},
      {144.0f, 273.0f, 166.0f, 96.0f, 1.0f, 195.0f},
      {317.0f, 273.0f, 166.0f, 96.0f, 168.0f, 195.0f},
      {490.0f, 273.0f, 166.0f, 96.0f, 335.0f, 195.0f},
  }};
  return kThumbs;
}

// Exact SystemMenu.dll .data 0x1001f070 (BackLog 5 controls)
const std::array<CrossDaysSpriteRecord, 5> &
CrossDaysUiRenderPlans::BackLogButtonRects() noexcept {
  static constexpr std::array<CrossDaysSpriteRecord, 5> kBackLog = {{
      {23.0f, 405.0f, 77.0f, 31.0f, 1.0f, 1.0f},   // ID 1: Prev Page
      {110.0f, 405.0f, 77.0f, 31.0f, 79.0f, 1.0f}, // ID 2: Up
      {613.0f, 405.0f, 77.0f, 31.0f, 1.0f, 33.0f}, // ID 3: Down
      {700.0f, 405.0f, 77.0f, 31.0f, 79.0f, 33.0f},// ID 4: Next Page
      {698.0f, 11.0f, 102.0f, 34.0f, 1.0f, 65.0f}, // ID 5: Close
  }};
  return kBackLog;
}

UiRenderPlan
CrossDaysUiRenderPlans::BuildTitlePlan(const CrossDaysTitleViewState &st,
                                       const CrossDaysUiCatalog &) {
  UiRenderPlan plan;
  plan.screenId = "title";
  plan.cmapAssetId = "TITLE/TITLE";

  // 1. Background artwork (TITLEBASE.PNG or unlocked END_*.PNG / ALL-COMPLETE)
  plan.ops.push_back(MakeFullTexture(st.backgroundAsset.empty()
                                         ? "System/TITLE/TITLEBASE.PNG"
                                         : st.backgroundAsset));
  // 2. Authentic Title UI chrome overlay (100% untouched retail TITLE.PNG:
  //    pixel-identical between original System.GPK and English patch Ex01.gpk!
  //    Zero invented sub-captions, zero Replay dimming mask!)
  plan.ops.push_back(MakeFullTexture("System/TITLE/TITLE.PNG"));

  // 3. Active/hovered button frosted highlight sprite from TITLE_CHIP.PNG
  //    (exact SystemMenu.dll 0x10022510; all 5 buttons including REPLAY!)
  const auto &rects = TitleButtonRects();
  if (st.hoveredButton >= 0 && st.hoveredButton < 5) {
    plan.ops.push_back(MakeChipSprite(
        "System/TITLE/TITLE_CHIP.PNG",
        rects[static_cast<std::size_t>(st.hoveredButton)]));
  }
  return plan;
}

UiRenderPlan
CrossDaysUiRenderPlans::BuildPopupPlan(const CrossDaysPopupViewState &st,
                                       const CrossDaysUiCatalog &) {
  UiRenderPlan plan;
  plan.screenId = "popup";
  plan.cmapAssetId = "EXIT/POPUP";

  std::string bgAsset = "System/EXIT/POPUP_EXIT.PNG";
  if (st.kind == CrossDaysPopupViewState::Kind::ReturnToTitle) {
    bgAsset = "System/EXIT/POPUP_TITLE.PNG";
  } else if (st.kind == CrossDaysPopupViewState::Kind::SaveConfirm) {
    bgAsset = "System/SAVELOAD/POPUP_SAVE.PNG";
  } else if (st.kind == CrossDaysPopupViewState::Kind::LoadConfirm) {
    bgAsset = "System/SAVELOAD/POPUP_LOAD.PNG";
  }

  plan.ops.push_back(MakeFullTexture(bgAsset));

  const auto &rects = PopupButtonRects();
  if (st.hoveredButton == 0 || st.hoveredButton == 1) {
    plan.ops.push_back(MakeChipSprite(
        "System/EXIT/POPUP_CHIP.PNG",
        rects[static_cast<std::size_t>(st.hoveredButton)]));
  }
  return plan;
}

UiRenderPlan
CrossDaysUiRenderPlans::BuildMenuBarPlan(const CrossDaysMenuBarViewState &st,
                                         const CrossDaysUiCatalog &) {
  UiRenderPlan plan;
  plan.screenId = "menubar";
  plan.cmapAssetId = "MENUBAR/MENUBAR";

  const float clampedFade =
      st.visible ? std::clamp(st.fadeAlpha, 0.0f, 1.0f) : 0.0f;
  const std::uint8_t barAlpha = static_cast<std::uint8_t>(
      std::clamp(std::lround(clampedFade * 255.0f), 0L, 255L));
  const auto &rects = MenuBarRects();
  const auto &autoAnimRects = MenuBarAutoBookAnimRects();
  const int autoFrameIdx =
      ((st.autoBookAnimFrame % 10) + 10) % 10;
  const bool speedsEnabled = st.skipAllowed;
  const int speedIdx = std::clamp(st.playbackSpeedIndex, 0, 4);
  // Exact SystemMenu.dll MenuBar::Render (0x1000d6b0 @ 0x1000d89d..0x1000d8bd)
  // & FUN_1000d160 (UpdateFade) & FUN_1000dc30 (MenuBar::Update):
  //   - 0x1000d8a2 calls host->GetPlaybackRate() (+0xc8) and compares via
  //     fcomps [0x1001a30c] where float[0x1001a30c] == 2.0f.
  //   - When rate >= 2.0f (i.e. speedIdx >= 1), sprite this+0x7c
  //     (DAT_100225e8 + speedIdx*0x18 = rects[4 + speedIdx]) is rendered at
  //     FULL ALPHA 255 (never faded by FUN_1000d160) even after mouse leave!
  //   - Enablement gates the base/hover controls, not this independent draw.
  //     >x1 has no selected overlay; its active sprite is hover-only.
  //   - Speed enablement is host+0xc0 false AND host+0x70 true; SetSELECT's
  //     keyboard modal gate (+0x19c) does not participate in this mouse UI
  //     predicate. Similarly, if AutoMode is ON and _GetAutoDraw_0() is enabled, the
  //     animated AUTO book (this+0x78) persists at alpha=255.
  const bool persistentFastSpeed = speedIdx >= 1 &&
                                   st.speedSpriteIndex >= 0 &&
                                   st.speedSpriteIndex <= 4;

  if (barAlpha == 0u) {
    if (persistentFastSpeed) {
      plan.ops.push_back(MakeChipSprite(
          "System/MENUBAR/MENUBAR_CHIP.PNG",
          rects[static_cast<std::size_t>(4 + st.speedSpriteIndex)], 255u));
    }
    if (st.autoMode && st.autoDrawAlwaysVisible) {
      plan.ops.push_back(MakeChipSprite(
          "System/MENUBAR/MENUBAR_CHIP.PNG",
          autoAnimRects[static_cast<std::size_t>(autoFrameIdx)], 255u));
    }
    return plan;
  }

  // Authentic 800x75 MenuBar docked at TOP of screen (y=0..75 in base 800x450)!
  plan.ops.push_back(MakeFullTexture("System/MENUBAR/MENUBAR.PNG", 0.0f, 0.0f,
                                     800.0f, 75.0f, barAlpha));

  // ID 1: AUTO / OFF book icon [15, 4, 69, 63] from MENUBAR_CHIP.PNG
  // Exact 0x1000d6b0 + 0x1000dc30 + 0x10022720..0x10022828:
  //   - Auto OFF idle:  {15,4,69,63, 1,101} (0x10022588)
  //   - Auto OFF hover: {15,4,69,63, 71,101} (0x10022720)
  //   - Auto ON anim:   10 cycling frames 0x10022750..0x10022828
  //   - Auto ON hover:  {15,4,69,63, 141,101} (0x10022738)
  if (!st.autoMode) {
    const CrossDaysSpriteRecord autoOffRec{
        15.0f, 4.0f, 69.0f, 63.0f, 1.0f, 101.0f};
    plan.ops.push_back(
        MakeChipSprite("System/MENUBAR/MENUBAR_CHIP.PNG", autoOffRec, barAlpha));
  }

  // ID 2: Pause (||) / Play (>) [128, 7, 96, 39] from exact 0x100225a0/6d8/6f0/708
  CrossDaysSpriteRecord pauseRec{128.0f, 7.0f, 96.0f, 39.0f, 98.0f, 61.0f};
  if (st.paused) {
    pauseRec.sx = (st.hoveredControlId == 2) ? 1.0f : 195.0f;
    pauseRec.sy = 61.0f;
  } else if (st.hoveredControlId == 2) {
    pauseRec.sx = 1.0f;
    pauseRec.sy = 1.0f;
  }
  plan.ops.push_back(
      MakeChipSprite("System/MENUBAR/MENUBAR_CHIP.PNG", pauseRec, barAlpha));

  // ID 3: Back (|<<) hover orange sprite (idle icon is baked in MENUBAR.PNG)
  if (st.hoveredControlId == 3) {
    plan.ops.push_back(
        MakeChipSprite("System/MENUBAR/MENUBAR_CHIP.PNG", rects[2], barAlpha));
  }
  // ID 4: Skip (>>|) hover orange sprite (idle icon is baked in MENUBAR.PNG).
  // Exact SystemMenu.dll FUN_1000c9c0(3): ALWAYS enabled (never gated on
  // skipAllowed; only blocked during active SetSELECT choice).
  if (st.hoveredControlId == 4 && !st.inChoice) {
    plan.ops.push_back(
        MakeChipSprite("System/MENUBAR/MENUBAR_CHIP.PNG", rects[3], barAlpha));
  }

  // IDs 5..9: Playback speed buttons >x1, >x2, >x4, >x16, >x32
  // Exact SystemMenu.dll FUN_1000c9c0:
  //   Idle     = 0x10022930..990 (sy=269, sx=1..197)
  //   Disabled = 0x100229a8..a08 (sy=269, sx=246..442) when !skipAllowed || inChoice
  //   Active/Hover = 0x100225e8..648 (sy=1)
  static constexpr std::array<CrossDaysSpriteRecord, 5> kSpeedIdle = {{
      {331.0f, 7.0f, 48.0f, 39.0f, 1.0f, 269.0f},
      {380.0f, 7.0f, 47.0f, 39.0f, 50.0f, 269.0f},
      {428.0f, 7.0f, 49.0f, 39.0f, 98.0f, 269.0f},
      {478.0f, 7.0f, 48.0f, 39.0f, 148.0f, 269.0f},
      {527.0f, 7.0f, 48.0f, 39.0f, 197.0f, 269.0f},
  }};
  static constexpr std::array<CrossDaysSpriteRecord, 5> kSpeedDisabled = {{
      {331.0f, 7.0f, 48.0f, 39.0f, 246.0f, 269.0f},
      {380.0f, 7.0f, 47.0f, 39.0f, 294.0f, 269.0f},
      {428.0f, 7.0f, 49.0f, 39.0f, 344.0f, 269.0f},
      {478.0f, 7.0f, 48.0f, 39.0f, 393.0f, 269.0f},
      {527.0f, 7.0f, 48.0f, 39.0f, 442.0f, 269.0f},
  }};
  for (int k = 0; k < 5; ++k) {
    if (!speedsEnabled) {
      plan.ops.push_back(MakeChipSprite(
          "System/MENUBAR/MENUBAR_CHIP.PNG",
          kSpeedDisabled[static_cast<std::size_t>(k)], barAlpha));
      continue;
    }
    // Normal speed row fades with the bar; the selected and hover sprites
    // are separate layers rendered later (0x1000d89d and 0x1000d9ab).
    plan.ops.push_back(MakeChipSprite(
        "System/MENUBAR/MENUBAR_CHIP.PNG",
        kSpeedIdle[static_cast<std::size_t>(k)], barAlpha));
  }

  // IDs 10..14: Bottom 5 commands [133..540, y=48, h=19].
  static constexpr std::array<CrossDaysSpriteRecord, 5> kCmdHover = {{
      {133.0f, 48.0f, 99.0f, 19.0f, 1.0f, 41.0f},
      {235.0f, 48.0f, 99.0f, 19.0f, 101.0f, 41.0f},
      {337.0f, 48.0f, 98.0f, 19.0f, 201.0f, 41.0f},
      {439.0f, 48.0f, 98.0f, 19.0f, 300.0f, 41.0f},
      {540.0f, 48.0f, 99.0f, 19.0f, 399.0f, 41.0f},
  }};
  for (int k = 0; k < 5; ++k) {
    const int id = 10 + k;
    const auto &r = rects[static_cast<std::size_t>(9 + k)];
    const bool disabledCmd =
        st.isReplay && (id == 10 || id == 11 || id == 12);
    const bool hovered = (st.hoveredControlId == id) && !disabledCmd;
    const std::uint8_t cmdAlpha = static_cast<std::uint8_t>(std::clamp(
        std::lround((disabledCmd ? 120.0 : 255.0) * clampedFade), 0L, 255L));
    if (id == 12 && st.englishLabels) {
      UiDrawOp op = MakeChipSprite("System/MENUBAR/MENUBAR_CHIP.PNG", r,
                                   cmdAlpha);
      op.forceLayer1Original = true;
      if (hovered) {
        op.color = SDL_Color{255, 175, 45, 255};
      }
      plan.ops.push_back(std::move(op));
    } else if (hovered) {
      plan.ops.push_back(MakeChipSprite("System/MENUBAR/MENUBAR_CHIP.PNG",
                                        kCmdHover[static_cast<std::size_t>(k)],
                                        barAlpha));
    } else {
      plan.ops.push_back(
          MakeChipSprite("System/MENUBAR/MENUBAR_CHIP.PNG", r, cmdAlpha));
    }
  }
  // 0x1000d89d..d8bd: independent selected-speed sprite, never faded.
  if (persistentFastSpeed) {
    plan.ops.push_back(MakeChipSprite(
        "System/MENUBAR/MENUBAR_CHIP.PNG",
          rects[static_cast<std::size_t>(4 + st.speedSpriteIndex)], 255u));
  }
  // 0x1000d8bd..d9ab: AUTO book above the selected-speed sprite.
  if (st.autoMode) {
    const std::uint8_t autoAlpha = st.autoDrawAlwaysVisible ? 255u : barAlpha;
    plan.ops.push_back(MakeChipSprite(
        "System/MENUBAR/MENUBAR_CHIP.PNG",
        autoAnimRects[static_cast<std::size_t>(autoFrameIdx)], autoAlpha));
  }
  // 0x1000d9ab..d9c8: hover is a distinct, fading sprite above both.
  if (st.hoveredControlId == 1) {
    plan.ops.push_back(MakeChipSprite(
        "System/MENUBAR/MENUBAR_CHIP.PNG",
        CrossDaysSpriteRecord{15.0f, 4.0f, 69.0f, 63.0f,
                              st.autoMode ? 141.0f : 71.0f, 101.0f},
        barAlpha));
  } else if (speedsEnabled && st.hoveredControlId >= 5 &&
             st.hoveredControlId <= 9) {
    plan.ops.push_back(MakeChipSprite(
        "System/MENUBAR/MENUBAR_CHIP.PNG",
        rects[static_cast<std::size_t>(st.hoveredControlId - 1)], barAlpha));
  }
  return plan;
}

UiRenderPlan
CrossDaysUiRenderPlans::BuildSaveLoadPlan(const CrossDaysSaveLoadViewState &st,
                                          const CrossDaysUiCatalog &) {
  UiRenderPlan plan;
  plan.screenId = st.isSaveMode ? "save" : "load";
  plan.cmapAssetId = "SAVELOAD/SAVELOAD";

  plan.ops.push_back(MakeFullTexture("System/SYSTEM/SYSBASE.PNG"));
  plan.ops.push_back(MakeFullTexture(
      st.isSaveMode ? "System/SAVELOAD/SAVE.PNG" : "System/SAVELOAD/LOAD.PNG"));

  // Exact SystemMenu.dll .data tables for SAVELOAD_CHIP.PNG (0x10021518..18f0)
  static constexpr std::array<CrossDaysSpriteRecord, 10> kSlotHover = {{
      {278.0f, 96.0f, 511.0f, 33.0f, 1.0f, 1.0f},
      {278.0f, 130.0f, 511.0f, 34.0f, 1.0f, 35.0f},
      {278.0f, 165.0f, 511.0f, 33.0f, 1.0f, 70.0f},
      {278.0f, 199.0f, 511.0f, 34.0f, 1.0f, 105.0f},
      {278.0f, 234.0f, 511.0f, 33.0f, 1.0f, 140.0f},
      {278.0f, 269.0f, 511.0f, 33.0f, 1.0f, 174.0f},
      {278.0f, 303.0f, 511.0f, 33.0f, 1.0f, 208.0f},
      {278.0f, 337.0f, 511.0f, 34.0f, 1.0f, 242.0f},
      {278.0f, 372.0f, 511.0f, 33.0f, 1.0f, 277.0f},
      {278.0f, 406.0f, 511.0f, 35.0f, 1.0f, 311.0f},
  }};
  static constexpr float kPageDx[10] = {212.0f, 270.0f, 329.0f, 387.0f, 445.0f,
                                        504.0f, 562.0f, 620.0f, 679.0f, 737.0f};
  static constexpr float kPageW[10] = {57.0f, 57.0f, 57.0f, 57.0f, 58.0f,
                                       57.0f, 57.0f, 57.0f, 57.0f, 57.0f};
  static constexpr float kPageSx[10] = {1.0f,   59.0f,  117.0f, 175.0f, 233.0f,
                                        292.0f, 350.0f, 408.0f, 466.0f, 524.0f};

  // 1. Authentic page tabs 01..10 from SAVELOAD_CHIP.PNG (active=sy 378, hover=sy 347)
  for (int p = 0; p < 10; ++p) {
    const int cmapId = 11 + p;
    const bool active = (p == st.currentPage);
    const bool hovered = (st.hoveredCmapId == cmapId);
    if (active) {
      plan.ops.push_back(MakeChipSprite(
          "System/SAVELOAD/SAVELOAD_CHIP.PNG",
          CrossDaysSpriteRecord{kPageDx[p], 54.0f, kPageW[p], 30.0f, kPageSx[p],
                                378.0f}));
    } else if (hovered) {
      plan.ops.push_back(MakeChipSprite(
          "System/SAVELOAD/SAVELOAD_CHIP.PNG",
          CrossDaysSpriteRecord{kPageDx[p], 54.0f, kPageW[p], 30.0f, kPageSx[p],
                                347.0f}));
    }
  }

  // 2. Authentic 10 slots on current page: EMPTY SLOTS REMAIN 100% BLANK!
  //    Only occupied slots render their scene/timestamp label.
  for (int i = 0; i < 10; ++i) {
    const int globalSlot = st.currentPage * 10 + i;
    const bool hovered = (st.hoveredCmapId == i + 1);
    const auto &sr = kSlotHover[static_cast<std::size_t>(i)];
    if (hovered) {
      plan.ops.push_back(
          MakeChipSprite("System/SAVELOAD/SAVELOAD_CHIP.PNG", sr));
    }
    if (globalSlot >= 0 &&
        static_cast<std::size_t>(globalSlot) < st.slots.size() &&
        st.slots[static_cast<std::size_t>(globalSlot)].occupied) {
      const auto &s = st.slots[static_cast<std::size_t>(globalSlot)];
      const std::string line =
          s.metadataString.empty()
              ? ("Episode " + std::to_string(s.episode))
              : s.metadataString;
      const SDL_Color fg = hovered ? SDL_Color{34, 42, 38, 255}
                                   : SDL_Color{236, 244, 240, 255};
      plan.ops.push_back(MakeCaption(sr.dx + 10.0f, sr.dy + 1.0f, sr.w - 20.0f,
                                     sr.h - 2.0f, line, fg,
                                     SDL_Color{0, 0, 0, 0}, false, 13));
    }
  }

  // 3. Left box [6, 97, 263, 134] (CMAP ID 22): ROUTEMAP hover sprite directly
  //    from SAVELOAD_CHIP.PNG (Layer 2 Ex01/ENG/SAVELD/SAVELOAD_CHIP.PNG has
  //    crisp English "ROUTEMAP" baked verbatim at [1, 475, 263, 134]!).
  if (!st.isSaveMode && st.hoveredCmapId == 22) {
    plan.ops.push_back(MakeChipSprite(
        "System/SAVELOAD/SAVELOAD_CHIP.PNG",
        CrossDaysSpriteRecord{6.0f, 97.0f, 263.0f, 134.0f, 1.0f, 475.0f}));
  }

  // 4. Authentic red CLOSE hover sprite (0x100218d8)
  if (st.hoveredCmapId == 21) {
    plan.ops.push_back(MakeChipSprite(
        "System/SAVELOAD/SAVELOAD_CHIP.PNG",
        CrossDaysSpriteRecord{698.0f, 11.0f, 102.0f, 34.0f, 1.0f, 409.0f}));
  }
  return plan;
}

UiRenderPlan
CrossDaysUiRenderPlans::BuildReplayPlan(const CrossDaysReplayViewState &st,
                                        const CrossDaysUiCatalog &) {
  UiRenderPlan plan;
  plan.screenId = "replay";
  plan.cmapAssetId = "REPLAY/REPLAY";

  const int page = std::clamp(st.currentPage, 0, 3);
  plan.ops.push_back(MakeFullTexture("System/SYSTEM/SYSBASE.PNG"));
  plan.ops.push_back(MakeFullTexture("System/REPLAY/REPLAY.PNG"));

  // Exact SystemMenu.dll Replay 4-page x 9 thumbnail grid:
  //   - Unlocked: REPLAY_THM01..04.PNG (0x100220a0)
  //   - Locked:   authentic retail teal "Cross Days" tiles from REPLAY_CHIP.PNG
  //               (0x10021a90..1b50) — ZERO invented dark "LOCKED" boxes!
  static constexpr std::array<CrossDaysSpriteRecord, 9> kLockedTiles = {{
      {144.0f, 67.0f, 166.0f, 96.0f, 1.0f, 131.0f},
      {317.0f, 67.0f, 166.0f, 96.0f, 168.0f, 131.0f},
      {490.0f, 67.0f, 166.0f, 96.0f, 334.0f, 131.0f},
      {144.0f, 170.0f, 166.0f, 96.0f, 1.0f, 228.0f},
      {317.0f, 170.0f, 166.0f, 96.0f, 168.0f, 228.0f},
      {490.0f, 170.0f, 166.0f, 96.0f, 335.0f, 228.0f},
      {144.0f, 273.0f, 166.0f, 96.0f, 1.0f, 325.0f},
      {317.0f, 273.0f, 166.0f, 96.0f, 168.0f, 325.0f},
      {490.0f, 273.0f, 166.0f, 96.0f, 335.0f, 325.0f},
  }};

  char thmBuf[64];
  std::snprintf(thmBuf, sizeof(thmBuf), "System/REPLAY/REPLAY_THM%02d.PNG",
                page + 1);
  const std::string thmAsset = thmBuf;
  const auto &thumbs = ReplayThumbRects();

  for (int i = 0; i < 9; ++i) {
    const int idx = page * 9 + i;
    if (idx >= static_cast<int>(st.items.size()))
      break; // Page 4 has 3 entries (27, 28, 29 -> 30 total!)
    const auto &r = thumbs[static_cast<std::size_t>(i)];
    const bool unlocked = st.items[static_cast<std::size_t>(idx)].unlocked;
    const bool hovered = (st.hoveredCmapId == 8 + i);
    if (unlocked) {
      // Exact SystemMenu.dll FUN_1000a2c0 (0x10022168..0x10022228):
      // REPLAY_THM01..04.PNG is 501x582 = two stacked 291px halves.
      // Top half (sy=1/98/195) = idle; bottom half (sy+291 = 292/389/486) = hover!
      CrossDaysSpriteRecord thumbRec = r;
      if (hovered) {
        thumbRec.sy += 291.0f;
      }
      plan.ops.push_back(MakeChipSprite(thmAsset, thumbRec));
    } else {
      plan.ops.push_back(MakeChipSprite(
          "System/REPLAY/REPLAY_CHIP.PNG",
          kLockedTiles[static_cast<std::size_t>(i)]));
    }
  }

  // Authentic REPLAY_CHIP.PNG page tabs 1..4 (0x10021928..1a30), < / > & CLOSE
  static constexpr float kPageDx[4] = {267.0f, 337.0f, 406.0f, 475.0f};
  static constexpr float kPageSx[4] = {1.0f, 59.0f, 119.0f, 179.0f};
  for (int p = 0; p < 4; ++p) {
    const bool active = (p == page);
    const bool hovered = (st.hoveredCmapId == p + 1);
    if (active) {
      plan.ops.push_back(MakeChipSprite(
          "System/REPLAY/REPLAY_CHIP.PNG",
          CrossDaysSpriteRecord{kPageDx[p], 392.0f, 57.0f, 31.0f, kPageSx[p],
                                33.0f}));
    } else if (hovered) {
      plan.ops.push_back(MakeChipSprite(
          "System/REPLAY/REPLAY_CHIP.PNG",
          CrossDaysSpriteRecord{kPageDx[p], 392.0f, 57.0f, 31.0f, kPageSx[p],
                                1.0f}));
    }
  }
  if (st.hoveredCmapId == 5) {
    plan.ops.push_back(MakeChipSprite(
        "System/REPLAY/REPLAY_CHIP.PNG",
        CrossDaysSpriteRecord{155.0f, 390.0f, 80.0f, 33.0f, 1.0f, 96.0f}));
  }
  if (st.hoveredCmapId == 6) {
    plan.ops.push_back(MakeChipSprite(
        "System/REPLAY/REPLAY_CHIP.PNG",
        CrossDaysSpriteRecord{567.0f, 390.0f, 81.0f, 33.0f, 82.0f, 96.0f}));
  }
  if (st.hoveredCmapId == 7) {
    plan.ops.push_back(MakeChipSprite(
        "System/REPLAY/REPLAY_CHIP.PNG",
        CrossDaysSpriteRecord{698.0f, 11.0f, 102.0f, 34.0f, 163.0f, 96.0f}));
  }
  return plan;
}

UiRenderPlan
CrossDaysUiRenderPlans::BuildRouteMapPlan(const CrossDaysRouteMapViewState &st,
                                          const CrossDaysUiCatalog &) {
  UiRenderPlan plan;
  const int ep = std::clamp(st.episode, 1, 4);
  char mapBuf[64];
  std::snprintf(mapBuf, sizeof(mapBuf), "System/ROUTEMAP/ROUTEMAP%02d.PNG", ep);
  char cmapBuf[64];
  std::snprintf(cmapBuf, sizeof(cmapBuf), "ROUTEMAP/ROUTEMAP%02d", ep);

  plan.screenId = "routemap";
  plan.cmapAssetId = cmapBuf;
  plan.ops.push_back(MakeFullTexture("System/SYSTEM/SYSBASE.PNG"));
  plan.ops.push_back(MakeFullTexture(mapBuf));

  // Filter checkpoints belonging to this episode (Ep1=13, Ep2=21, Ep3=25, Ep4=18)
  std::vector<const RouteMapCheckpointItem *> epItems;
  for (const auto &it : st.items) {
    if (it.episode == ep)
      epItems.push_back(&it);
  }

  char chipBuf[64];
  std::snprintf(chipBuf, sizeof(chipBuf),
                "System/ROUTEMAP/ROUTEMAP%02d_CHIP.PNG", ep);
  const std::string chipAsset = chipBuf;

  // Render authentic circular glowing orb sprites from ROUTEMAP01..04_CHIP.PNG
  // directly over each unlocked SP circle (yellow row sy=36 when hovered, blue
  // row sy=67 when idle unlocked; locked SP nodes stay hollow as baked in PNG).
  if (st.episodeWideCmap != nullptr) {
    for (std::size_t i = 0u; i < epItems.size(); ++i) {
      if (!epItems[i]->unlocked)
        continue;
      const int cmapId = static_cast<int>(4u + i);
      SDL_FRect box{};
      if (!FindCmapIdBox800x450(st.episodeWideCmap,
                                static_cast<std::uint8_t>(cmapId), &box)) {
        continue;
      }
      const bool hovered = (st.hoveredCmapId == cmapId);
      const bool isActive =
          (!st.activeSpKey.empty() && epItems[i]->spKey == st.activeSpKey);
      const float sx = 1.0f + static_cast<float>(i) * 31.0f;
      // Exact SystemMenu.dll FUN_100066d0:
      //   sy=36 (Row 0 yellow hover), sy=98 (Row 2 red active), sy=67 (Row 1 blue unlocked)
      const float sy = hovered ? 36.0f : (isActive ? 98.0f : 67.0f);
      const float dx = box.x + (box.w - 30.0f) * 0.5f;
      const float dy = box.y + (box.h - 30.0f) * 0.5f;
      plan.ops.push_back(MakeChipSprite(
          chipAsset, CrossDaysSpriteRecord{dx, dy, 30.0f, 30.0f, sx, sy}));
    }
  }

  // Authentic hover sprites for < (ID 1), > (ID 2), and red CLOSE (ID 3)
  // directly from ROUTEMAP01..04_CHIP.PNG — ZERO SolidRects or SDL_ttf labels!
  if (st.hoveredCmapId == 1) {
    plan.ops.push_back(MakeChipSprite(
        chipAsset,
        CrossDaysSpriteRecord{23.0f, 404.0f, 77.0f, 33.0f, 1.0f, 1.0f}));
  }
  if (st.hoveredCmapId == 2) {
    plan.ops.push_back(MakeChipSprite(
        chipAsset,
        CrossDaysSpriteRecord{700.0f, 404.0f, 77.0f, 33.0f, 79.0f, 1.0f}));
  }
  if (st.hoveredCmapId == 3) {
    plan.ops.push_back(MakeChipSprite(
        chipAsset,
        CrossDaysSpriteRecord{698.0f, 11.0f, 102.0f, 34.0f, 157.0f, 1.0f}));
  }
  return plan;
}

UiRenderPlan
CrossDaysUiRenderPlans::BuildBackLogPlan(const CrossDaysBackLogViewState &st,
                                         const CrossDaysUiCatalog &) {
  UiRenderPlan plan;
  plan.screenId = "backlog";
  plan.cmapAssetId = "BACKLOG/BACKLOG";

  plan.ops.push_back(MakeFullTexture("System/BACKLOG/BACKLOG.PNG"));

  const auto &btns = BackLogButtonRects();
  if (st.hoveredCmapId >= 1 && st.hoveredCmapId <= 5) {
    plan.ops.push_back(MakeChipSprite(
        "System/BACKLOG/BACKLOG_CHIP.PNG",
        btns[static_cast<std::size_t>(st.hoveredCmapId - 1)]));
  }

  // Up to 7 visible dialogue rows in the central BACKLOG.PNG viewport (y=58..388)
  const int total = static_cast<int>(st.entries.size());
  const int visibleRows = 7;
  const int startIdx = std::max(0, total - visibleRows - st.scrollOffset);
  const int endIdx = std::min(total, startIdx + visibleRows);
  for (int row = 0; row < (endIdx - startIdx); ++row) {
    const auto &entry = st.entries[static_cast<std::size_t>(startIdx + row)];
    const float y = 58.0f + static_cast<float>(row) * 47.0f;
    const bool hasVoice = !entry.voiceAssetId.empty();
    const bool hovered = (st.hoveredRow == row);
    const std::string prefix =
        (hasVoice ? "[V] " : "") +
        (entry.canonicalSpeakerId.empty() ? "" : (entry.canonicalSpeakerId + ": "));
    std::string cleanText = entry.textUtf8;
    for (char &ch : cleanText) {
      if (ch == '\n' || ch == '\r' || ch == '\t')
        ch = ' ';
    }
    plan.ops.push_back(MakeCaption(
        42.0f, y, 716.0f, 42.0f, prefix + cleanText,
        SDL_Color{245, 250, 248, 255},
        hovered ? SDL_Color{166, 186, 177, 110} : SDL_Color{0, 0, 0, 0},
        false, 14));
  }
  return plan;
}

UiRenderPlan
CrossDaysUiRenderPlans::BuildOptionPlan(const CrossDaysOptionViewState &st,
                                        const CrossDaysUiCatalog &cat) {
  UiRenderPlan plan;
  plan.screenId = "option";
  plan.cmapAssetId = "OPTION/OPTION";

  plan.ops.push_back(MakeFullTexture("System/SYSTEM/SYSBASE.PNG"));
  plan.ops.push_back(MakeFullTexture("System/OPTION/OPTION.PNG"));

  // 1. Exact OPTION_CHIP.PNG volume bar tick sprites (SystemMenu.dll 0x1001f2f8)
  static constexpr float kVolDx[10] = {138.0f, 159.0f, 180.0f, 201.0f, 223.0f,
                                       245.0f, 266.0f, 288.0f, 310.0f, 332.0f};
  static constexpr float kVolW[10] = {21.0f, 21.0f, 21.0f, 22.0f, 22.0f,
                                      21.0f, 22.0f, 22.0f, 22.0f, 20.0f};
  static constexpr float kVolSx[10] = {325.0f, 346.0f, 367.0f, 388.0f, 410.0f,
                                       432.0f, 453.0f, 475.0f, 497.0f, 519.0f};
  static constexpr float kVolDy[3] = {91.0f, 155.0f, 218.0f};
  static constexpr float kVolSy[3] = {1.0f, 32.0f, 63.0f};
  const int levels[3] = {
      std::clamp(static_cast<int>(std::lround(st.options.bgmVolume * 10.0f)), 0, 10),
      std::clamp(static_cast<int>(std::lround(st.options.seVolume * 10.0f)), 0, 10),
      std::clamp(static_cast<int>(std::lround(st.options.voiceVolume * 10.0f)), 0, 10),
  };
  for (int row = 0; row < 3; ++row) {
    for (int step = 0; step < levels[row]; ++step) {
      plan.ops.push_back(MakeChipSprite(
          "System/OPTION/OPTION_CHIP.PNG",
          CrossDaysSpriteRecord{kVolDx[step], kVolDy[row], kVolW[step], 29.0f,
                                kVolSx[step], kVolSy[row]}));
    }
  }

  // 1b. Exact OPTION_CHIP.PNG MIN (-) / MAX (+) white glow hover sprites
  //     (SystemMenu.dll FUN_10004d70 @ 0x1001f118..0x1001f190, CMAP IDs 1..6)!
  static constexpr std::array<CrossDaysSpriteRecord, 6> kMinMaxHover = {{
      {108.0f, 74.0f, 25.0f, 44.0f, 1.0f, 1.0f},   // ID 1: BGM MIN
      {356.0f, 74.0f, 29.0f, 44.0f, 27.0f, 1.0f},  // ID 2: BGM MAX
      {108.0f, 138.0f, 25.0f, 44.0f, 57.0f, 1.0f}, // ID 3: SE MIN
      {356.0f, 138.0f, 29.0f, 44.0f, 83.0f, 1.0f}, // ID 4: SE MAX
      {108.0f, 201.0f, 25.0f, 44.0f, 113.0f, 1.0f},// ID 5: VOICE MIN
      {356.0f, 201.0f, 29.0f, 44.0f, 139.0f, 1.0f},// ID 6: VOICE MAX
  }};
  if (st.hoveredCmapId >= 1 && st.hoveredCmapId <= 6) {
    plan.ops.push_back(MakeChipSprite(
        "System/OPTION/OPTION_CHIP.PNG",
        kMinMaxHover[static_cast<std::size_t>(st.hoveredCmapId - 1)]));
  }

  // 2. Exact OPTION_CHIP.PNG active (rose-red, 0x1001f5c8) & hover (sage-green,
  //    0x1001f1a8) rounded pill sprites for toggle IDs 7..18!
  static constexpr std::array<CrossDaysSpriteRecord, 12> kHoverPills = {{
      {42.0f, 307.0f, 161.0f, 33.0f, 1.0f, 95.0f},     // ID 7:  Male Voice ON
      {209.0f, 307.0f, 161.0f, 33.0f, 163.0f, 95.0f},  // ID 8:  Male Voice OFF
      {42.0f, 380.0f, 161.0f, 33.0f, 1.0f, 129.0f},    // ID 9:  Mute ON
      {209.0f, 380.0f, 161.0f, 33.0f, 163.0f, 129.0f}, // ID 10: Mute OFF
      {429.0f, 90.0f, 161.0f, 32.0f, 1.0f, 163.0f},    // ID 11: WIDE (16:9)
      {596.0f, 90.0f, 161.0f, 32.0f, 163.0f, 163.0f},  // ID 12: STANDARD (4:3)
      {429.0f, 163.0f, 161.0f, 32.0f, 1.0f, 196.0f},   // ID 13: WINDOW
      {596.0f, 163.0f, 162.0f, 32.0f, 163.0f, 196.0f}, // ID 14: FULL
      {429.0f, 235.0f, 161.0f, 32.0f, 1.0f, 229.0f},   // ID 15: Subtitles ON
      {596.0f, 235.0f, 161.0f, 32.0f, 163.0f, 229.0f}, // ID 16: Subtitles OFF
      {429.0f, 308.0f, 161.0f, 32.0f, 1.0f, 262.0f},   // ID 17: Skip Unread ON
      {596.0f, 308.0f, 161.0f, 32.0f, 163.0f, 262.0f}, // ID 18: Skip Unread OFF
  }};
  const bool isWide = (st.activeResolution != ResolutionGrid::Res800x600);
  const std::array<bool, 12> activeFlags = {
      st.options.menVoiceEnabled,
      !st.options.menVoiceEnabled,
      st.options.masterMuted,
      !st.options.masterMuted,
      isWide,
      !isWide,
      !st.fullscreen,
      st.fullscreen,
      st.options.textViewEnabled,
      !st.options.textViewEnabled,
      !st.options.skipReadOnly,
      st.options.skipReadOnly,
  };
  for (int i = 0; i < 12; ++i) {
    const int cmapId = 7 + i;
    auto rec = kHoverPills[static_cast<std::size_t>(i)];
    if (activeFlags[static_cast<std::size_t>(i)]) {
      rec.sx = (i % 2 == 0) ? 325.0f : 487.0f; // Authentic rose-red active pill!
      plan.ops.push_back(MakeChipSprite("System/OPTION/OPTION_CHIP.PNG", rec));
    } else if (st.hoveredCmapId == cmapId) {
      plan.ops.push_back(MakeChipSprite("System/OPTION/OPTION_CHIP.PNG", rec));
    }
  }

  // Owner-authorized replacement of the baked SOMCON label (exact retail bbox
  // 435..504, 360..371). Opaque matched caption tint cleanly masks SOMCON
  // without adding a SolidRect op, and flat uiFont matches ENABLE SKIP above.
  plan.ops.push_back(MakeCaption(
      429.0f, 352.0f, 165.0f, 24.0f, cat.Text("ui.options.display_entry"),
      SDL_Color{235, 242, 238, 255}, SDL_Color{54, 62, 59, 255}, false, 18,
      false));

  // 3. Button ID 19 (DISPLAY OPTIONS -> OPTIONS) & ID 20 (red CLOSE) directly
  //    from OPTION_CHIP.PNG.
  if (st.hoveredCmapId == 19) {
    plan.ops.push_back(MakeChipSprite(
        "System/OPTION/OPTION_CHIP.PNG",
        CrossDaysSpriteRecord{429.0f, 380.0f, 161.0f, 32.0f, 1.0f, 295.0f}));
  }
  if (st.hoveredCmapId == 20) {
    plan.ops.push_back(MakeChipSprite(
        "System/OPTION/OPTION_CHIP.PNG",
        CrossDaysSpriteRecord{698.0f, 11.0f, 102.0f, 34.0f, 175.0f, 1.0f}));
  }
  return plan;
}

UiRenderPlan
CrossDaysUiRenderPlans::BuildSomConPlan(const CrossDaysSomConViewState &st,
                                        const CrossDaysUiCatalog &) {
  UiRenderPlan plan;
  plan.screenId = "somcon";
  plan.cmapAssetId = "OPTION/SOMCON";

  // 100% untouched retail SOMCON.PNG (unmodified in original + English patch!
  // ZERO invented "PORT NUMBER" or "SOMCON TEST" overlays!)
  plan.ops.push_back(MakeFullTexture("System/SYSTEM/SYSBASE.PNG"));
  plan.ops.push_back(MakeFullTexture("System/OPTION/SOMCON.PNG"));

  // Exact SystemMenu.dll .data SOMCON_CHIP.PNG sprite table (0x10022240..24e0)
  // ID 1/2: ON / OFF
  if (st.somEnabled) {
    plan.ops.push_back(MakeChipSprite(
        "System/OPTION/SOMCON_CHIP.PNG",
        CrossDaysSpriteRecord{127.0f, 133.0f, 160.0f, 34.0f, 325.0f, 1.0f}));
    if (st.hoveredCmapId == 2) {
      plan.ops.push_back(MakeChipSprite(
          "System/OPTION/SOMCON_CHIP.PNG",
          CrossDaysSpriteRecord{293.0f, 133.0f, 162.0f, 34.0f, 162.0f, 1.0f}));
    }
  } else {
    plan.ops.push_back(MakeChipSprite(
        "System/OPTION/SOMCON_CHIP.PNG",
        CrossDaysSpriteRecord{293.0f, 133.0f, 162.0f, 34.0f, 486.0f, 1.0f}));
    if (st.hoveredCmapId == 1) {
      plan.ops.push_back(MakeChipSprite(
          "System/OPTION/SOMCON_CHIP.PNG",
          CrossDaysSpriteRecord{127.0f, 133.0f, 160.0f, 34.0f, 1.0f, 1.0f}));
    }
  }

  // IDs 3..12: Port 01..10 (active = sy 108, hover = sy 68)
  static constexpr float kPortDx[10] = {29.0f,  103.0f, 178.0f, 252.0f, 327.0f,
                                        401.0f, 476.0f, 550.0f, 625.0f, 699.0f};
  static constexpr float kPortW[10] = {71.0f, 72.0f, 71.0f, 72.0f, 71.0f,
                                       72.0f, 71.0f, 72.0f, 71.0f, 72.0f};
  static constexpr float kPortSx[10] = {1.0f,   73.0f,  146.0f, 217.0f, 290.0f,
                                        362.0f, 435.0f, 507.0f, 580.0f, 652.0f};
  for (int i = 0; i < 10; ++i) {
    const int port = i + 1;
    const bool active = (port == st.intensityLevel);
    const bool hovered = (st.hoveredCmapId == 3 + i);
    if (active) {
      plan.ops.push_back(MakeChipSprite(
          "System/OPTION/SOMCON_CHIP.PNG",
          CrossDaysSpriteRecord{kPortDx[i], 237.0f, kPortW[i], 38.0f,
                                kPortSx[i], 108.0f}));
    } else if (hovered) {
      plan.ops.push_back(MakeChipSprite(
          "System/OPTION/SOMCON_CHIP.PNG",
          CrossDaysSpriteRecord{kPortDx[i], 237.0f, kPortW[i], 38.0f,
                                kPortSx[i], 68.0f}));
    }
  }

  // ID 13/14: START / STOP hover, ID 15: red CLOSE hover
  if (st.hoveredCmapId == 13) {
    plan.ops.push_back(MakeChipSprite(
        "System/OPTION/SOMCON_CHIP.PNG",
        CrossDaysSpriteRecord{419.0f, 321.0f, 161.0f, 30.0f, 1.0f, 36.0f}));
  }
  if (st.hoveredCmapId == 14) {
    plan.ops.push_back(MakeChipSprite(
        "System/OPTION/SOMCON_CHIP.PNG",
        CrossDaysSpriteRecord{587.0f, 321.0f, 159.0f, 30.0f, 163.0f, 36.0f}));
  }
  if (st.hoveredCmapId == 15) {
    plan.ops.push_back(MakeChipSprite(
        "System/OPTION/SOMCON_CHIP.PNG",
        CrossDaysSpriteRecord{698.0f, 11.0f, 102.0f, 34.0f, 649.0f, 1.0f}));
  }
  return plan;
}

UiRenderPlan CrossDaysUiRenderPlans::BuildDisplayOptionsPlan(
    const CrossDaysDisplayOptionsViewState &st,
    const CrossDaysUiCatalog &cat) {
  UiRenderPlan plan;
  plan.screenId = "display-options";
  plan.cmapAssetId = st.popupOpen ? "OPTION/DISPLAY_POPUP" : "OPTION/DISPLAY";

  constexpr const char *kChip = "System/OPTION/DISPLAY_CHIP.PNG";
  const SDL_Color kText{240, 245, 242, 255};
  const SDL_Color kHoverText{255, 255, 255, 255};
  const SDL_Color kMuted{182, 198, 190, 255};
  const SDL_Color kDim{162, 178, 170, 255};
  const SDL_Color kTransparent{0, 0, 0, 0};
  const auto pageHovered = [&](int id) {
    return !st.popupOpen &&
           (st.hoveredCmapId == id || st.focusedCmapId == id);
  };

  plan.ops.push_back(MakeFullTexture("System/SYSTEM/SYSBASE.PNG"));
  plan.ops.push_back(MakeFullTexture("System/OPTION/DISPLAY.PNG"));

  // Original SomCon header/Close frame retained; clean flat title + breadcrumb
  // drawn directly onto the cleared header strip with no overlapping fill boxes.
  plan.ops.push_back(MakeCaption(12.0f, 12.0f, 250.0f, 32.0f,
                                 cat.Text("ui.display.title"), kText,
                                 kTransparent, false, 24, false));
  plan.ops.push_back(MakeCaption(266.0f, 21.0f, 250.0f, 18.0f,
                                 cat.Text("ui.display.breadcrumb"), kMuted,
                                 kTransparent, false, 12, false));

  // Resolution / refresh rate (exact ID 1 geometry: 32, 82, 736, 34).
  plan.ops.push_back(MakeCaption(26.0f, 59.0f, 500.0f, 22.0f,
                                 cat.Text("ui.display.resolution"), kText,
                                 kTransparent, false, 18, false));
  const bool resolutionHovered = pageHovered(1);
  plan.ops.push_back(MakeChipSprite(
      kChip, resolutionHovered
                 ? CrossDaysSpriteRecord{32, 82, 736, 34, 0, 72}
                 : CrossDaysSpriteRecord{32, 82, 736, 34, 0, 36}));
  plan.ops.push_back(MakeCaption(
      44.0f, 82.0f, 684.0f, 34.0f, st.resolutionValue,
      resolutionHovered ? kHoverText : kText, kTransparent, true, 18, false));

  // Resizable and VSync use the exact SomCon pill silhouettes/states.
  plan.ops.push_back(MakeCaption(26.0f, 124.0f, 220.0f, 22.0f,
                                 cat.Text("ui.display.resizable"), kText,
                                 kTransparent, false, 18, false));
  plan.ops.push_back(MakeCaption(404.0f, 124.0f, 220.0f, 22.0f,
                                 cat.Text("ui.display.vsync"), kText,
                                 kTransparent, false, 18, false));
  auto emitPill = [&](float x, int cmapId, bool active,
                      const std::string &label) {
    const bool hovered = pageHovered(cmapId);
    const float sx = active ? 324.0f : (hovered ? 162.0f : 0.0f);
    plan.ops.push_back(MakeChipSprite(
        kChip, CrossDaysSpriteRecord{x, 147.0f, 160.0f, 34.0f, sx, 0.0f}));
    plan.ops.push_back(MakeCaption(
        x + 4.0f, 147.0f, 152.0f, 34.0f, label,
        (active || hovered) ? kHoverText : kMuted, kTransparent, true, 18,
        false));
  };
  emitPill(32.0f, 2, st.resizable, cat.Text("ui.options.on"));
  emitPill(206.0f, 3, !st.resizable, cat.Text("ui.options.off"));
  emitPill(410.0f, 4, st.vsync, cat.Text("ui.options.on"));
  emitPill(584.0f, 5, !st.vsync, cat.Text("ui.options.off"));

  // Upscaler and built-in shader preset selectors inside the SOMCON-style panel.
  plan.ops.push_back(MakeCaption(30.0f, 199.0f, 340.0f, 22.0f,
                                 cat.Text("ui.display.upscaler"), kText,
                                 kTransparent, false, 18, false));
  plan.ops.push_back(MakeCaption(408.0f, 199.0f, 340.0f, 22.0f,
                                 cat.Text("ui.display.shader_preset"), kText,
                                 kTransparent, false, 18, false));
  const bool upscalerHovered = pageHovered(6);
  plan.ops.push_back(MakeChipSprite(
      kChip, upscalerHovered
                 ? CrossDaysSpriteRecord{36, 222, 350, 34, 352, 108}
                 : CrossDaysSpriteRecord{36, 222, 350, 34, 0, 108}));
  const bool shaderHovered = pageHovered(7) && st.shaderPresetEnabled;
  plan.ops.push_back(MakeChipSprite(
      kChip, shaderHovered
                 ? CrossDaysSpriteRecord{414, 222, 350, 34, 352, 108}
                 : CrossDaysSpriteRecord{414, 222, 350, 34, 0, 108},
      st.shaderPresetEnabled ? 255u : 150u));
  plan.ops.push_back(MakeCaption(
      44.0f, 222.0f, 306.0f, 34.0f, st.upscalerValue,
      upscalerHovered ? kHoverText : kText, kTransparent, true, 18, false));
  plan.ops.push_back(MakeCaption(
      422.0f, 222.0f, 306.0f, 34.0f, st.shaderPresetValue,
      st.shaderPresetEnabled ? (shaderHovered ? kHoverText : kText) : kDim,
      kTransparent, true, 18, false));

  // Seven factor buttons spanning the sub-panel with crimson active states.
  plan.ops.push_back(MakeCaption(30.0f, 268.0f, 350.0f, 22.0f,
                                 cat.Text("ui.display.upscale_factor"), kText,
                                 kTransparent, false, 18, false));
  static constexpr std::array<float, 7> kFactors = {
      1.0f, 1.5f, 2.0f, 2.5f, 3.0f, 3.5f, 4.0f};
  static constexpr std::array<const char *, 7> kFactorLabels = {
      "1x", "1.5x", "2x", "2.5x", "3x", "3.5x", "4x"};
  for (std::size_t i = 0; i < kFactors.size(); ++i) {
    const int cmapId = 8 + static_cast<int>(i);
    const bool selected = std::abs(st.upscaleFactor - kFactors[i]) < 0.01f;
    const bool hovered = pageHovered(cmapId);
    const float sx = selected ? 184.0f : (hovered ? 92.0f : 0.0f);
    const float x = 44.0f + static_cast<float>(i) * 104.0f;
    plan.ops.push_back(MakeChipSprite(
        kChip, CrossDaysSpriteRecord{x, 294.0f, 88.0f, 38.0f, sx, 234.0f},
        st.upscalingEnabled ? 255u : 120u));
    plan.ops.push_back(MakeCaption(
        x + 2.0f, 294.0f, 84.0f, 38.0f, kFactorLabels[i],
        !st.upscalingEnabled
            ? kDim
            : ((selected || hovered) ? kHoverText : kText),
        kTransparent, true, 18, false));
  }

  if (!st.statusText.empty() && !st.popupOpen) {
    plan.ops.push_back(MakeCaption(26.0f, 386.0f, 380.0f, 34.0f,
                                   st.statusText, kMuted, kTransparent, false,
                                   12, false));
  }

  // DEFAULT / APPLY footer aligned with right column + retail red CLOSE hover.
  auto emitFooter = [&](float x, int cmapId, const std::string &label,
                        bool emphasize) {
    const bool hovered = pageHovered(cmapId);
    plan.ops.push_back(MakeChipSprite(
        kChip, CrossDaysSpriteRecord{x, 386.0f, 160.0f, 34.0f,
                                     hovered ? 162.0f : 0.0f, 0.0f}));
    plan.ops.push_back(MakeCaption(
        x + 4.0f, 386.0f, 152.0f, 34.0f, label,
        hovered ? kHoverText : (emphasize ? kText : kMuted), kTransparent, true,
        18, false));
  };
  emitFooter(414.0f, 15, cat.Text("ui.display.default"), false);
  emitFooter(604.0f, 16, cat.Text("ui.display.apply"), st.dirty);
  if (pageHovered(17) || (st.popupOpen && st.hoveredCmapId == 10)) {
    plan.ops.push_back(MakeChipSprite(
        kChip, CrossDaysSpriteRecord{698.0f, 11.0f, 102.0f, 34.0f, 649.0f,
                                     1.0f}));
  }

  if (st.popupOpen) {
    // The popup has its own CMAP, so its rows never steal the page's hitboxes.
    plan.ops.push_back(MakeSolidRect(0.0f, 47.0f, 800.0f, 403.0f,
                                     SDL_Color{0, 0, 0, 115}));
    // Original SomCon popup frame/logo/dashed divider with clean cleared body.
    plan.ops.push_back(MakeFullTexture("System/OPTION/DISPLAY_POPUP.PNG"));
    plan.ops.push_back(MakeCaption(170.0f, 143.0f, 460.0f, 22.0f,
                                   st.popupTitle, kHoverText, kTransparent,
                                   true, 18, false));

    constexpr int kVisibleRows = 7;
    for (int row = 0; row < kVisibleRows; ++row) {
      const int itemIndex = st.popupScrollOffset + row;
      if (itemIndex < 0 ||
          itemIndex >= static_cast<int>(st.popupItems.size()))
        continue;
      const bool enabled =
          itemIndex >= static_cast<int>(st.popupItemEnabled.size()) ||
          st.popupItemEnabled[static_cast<std::size_t>(itemIndex)];
      const bool selected = itemIndex == st.popupSelectedIndex;
      const bool hovered = st.hoveredCmapId == row + 1;
      const float y = 165.0f + static_cast<float>(row) * 23.0f;
      const float sy =
          selected ? 204.0f : (hovered && enabled ? 174.0f : 144.0f);
      plan.ops.push_back(MakeChipSprite(
          kChip, CrossDaysSpriteRecord{180.0f, y, 440.0f, 22.0f, 220.0f, sy},
          enabled ? 255u : 135u));
      plan.ops.push_back(MakeCaption(
          192.0f, y, 416.0f, 22.0f,
          st.popupItems[static_cast<std::size_t>(itemIndex)],
          !enabled ? kDim : ((selected || hovered) ? kHoverText : kText),
          kTransparent, true, 12, false));
    }

    if (st.confirmationSecondsRemaining > 0 && !st.statusText.empty()) {
      plan.ops.push_back(MakeCaption(180.0f, 292.0f, 440.0f, 28.0f,
                                     st.statusText, kHoverText, kTransparent,
                                     true, 18, false));
    } else {
      const bool canPrevious = st.popupScrollOffset > 0;
      const bool canNext = st.popupScrollOffset + kVisibleRows <
                           static_cast<int>(st.popupItems.size());
      const bool previousHover = st.hoveredCmapId == 8 && canPrevious;
      const bool nextHover = st.hoveredCmapId == 9 && canNext;
      plan.ops.push_back(MakeChipSprite(
          kChip,
          previousHover
              ? CrossDaysSpriteRecord{230.0f, 340.0f, 100.0f, 28.0f, 0.0f,
                                      144.0f}
              : CrossDaysSpriteRecord{230.0f, 340.0f, 100.0f, 28.0f, 488.0f,
                                      0.0f},
          canPrevious ? 255u : 110u));
      plan.ops.push_back(MakeCaption(230.0f, 340.0f, 100.0f, 28.0f,
                                     cat.Text("ui.display.previous"),
                                     canPrevious ? kHoverText : kDim,
                                     kTransparent, true, 12, false));
      plan.ops.push_back(MakeChipSprite(
          kChip,
          nextHover
              ? CrossDaysSpriteRecord{470.0f, 340.0f, 100.0f, 28.0f, 0.0f,
                                      144.0f}
              : CrossDaysSpriteRecord{470.0f, 340.0f, 100.0f, 28.0f, 488.0f,
                                      0.0f},
          canNext ? 255u : 110u));
      plan.ops.push_back(MakeCaption(470.0f, 340.0f, 100.0f, 28.0f,
                                     cat.Text("ui.display.next"),
                                     canNext ? kHoverText : kDim, kTransparent,
                                     true, 12, false));
      const int first = st.popupItems.empty() ? 0 : st.popupScrollOffset + 1;
      const int last = std::min(st.popupScrollOffset + kVisibleRows,
                                static_cast<int>(st.popupItems.size()));
      std::ostringstream pageLabel;
      pageLabel << first << "-" << last << " / " << st.popupItems.size();
      plan.ops.push_back(MakeCaption(335.0f, 340.0f, 130.0f, 28.0f,
                                     pageLabel.str(), kHoverText, kTransparent,
                                     true, 12, false));
    }
  }
  return plan;
}

UiRenderPlan
CrossDaysUiRenderPlans::BuildChoicePlan(const CrossDaysChoiceViewState &st) {
  UiRenderPlan plan;
  plan.screenId = "select";

  // Build effective slot list either from explicit A6-R2 animation slots or
  // from st.prompt.displayOptions (for direct pure-data callers).
  std::vector<CrossDaysOriginalChoiceSlot> slots = st.slots;
  if (slots.empty() && st.prompt.active && !st.prompt.displayOptions.empty()) {
    for (std::size_t i = 0u; i < st.prompt.displayOptions.size() && i < 2u; ++i) {
      CrossDaysOriginalChoiceSlot slot;
      slot.text = st.prompt.displayOptions[i];
      slot.animState = 1;
      slot.animElapsedSec = 0.0;
      slot.hovered = (st.hoveredChoiceIndex == static_cast<int>(i));
      slots.push_back(std::move(slot));
    }
  }
  if (slots.empty())
    return plan;

  const int n = static_cast<int>(std::min<std::size_t>(slots.size(), 2u));
  plan.cmapAssetId = (n <= 1) ? "SELECT/SELECT_1" : "SELECT/SELECT_2";

  // 100% binary-proven original Cross Days choice presentation (CrossDays.exe
  // FUN_00427ac0, FUN_00427bb0, FUN_00428300, FUN_004285e0, FUN_00428710,
  // FUN_00428f10, LAB_004290f0):
  //   - ZERO background boxes/cards, ZERO borders, ZERO invented countdown bar!
  //   - Pure floating centered choice text at bottom of screen (y=680 in 1280x720)
  //   - Idle/unhovered color:  #F0F0F0 (240, 240, 240)
  //   - Hovered/selected:      #FE4A1F (254, 74, 31) vermilion-orange
  //     (suppressed when AutoMode is active per FUN_00428980!)
  //   - State 2 (unselected/cancel/timeout): 1.0s (24-tick) smooth #F0F0F0 fade-out
  //   - State 3 (selected): 1.0s solid #FE4A1F hold + 1.0s #FE4A1F fade-out
  //   - Draw order (FUN_00428f10): unselected drawn first, selected drawn last (on top)
  auto emitSlot = [&](int idx) {
    const auto &s = slots[static_cast<std::size_t>(idx)];
    if (s.text.empty())
      return;

    SDL_Color fg{240, 240, 240, 255};
    std::uint8_t alpha = 255u;
    if (s.animState == 1) {
      if (!st.autoMode && s.hovered) {
        fg = SDL_Color{254, 74, 31, 255}; // Exact 0xFFFE4A1F!
      } else {
        fg = SDL_Color{240, 240, 240, 255}; // Exact 0xFFF0F0F0!
      }
      alpha = 255u;
    } else if (s.animState == 2) {
      // Unselected / cancelled / timed-out: 24 ticks (1.0s) white fade-out
      if (s.animElapsedSec >= 1.0)
        return;
      const double t = std::clamp(s.animElapsedSec, 0.0, 1.0);
      alpha = static_cast<std::uint8_t>(
          std::clamp(std::lround((1.0 - t) * 255.0), 0L, 255L));
      fg = SDL_Color{240, 240, 240, alpha};
    } else if (s.animState == 3) {
      // Selected: 24 ticks (1.0s) solid #FE4A1F hold + 24 ticks (1.0s) orange fade-out
      if (s.animElapsedSec >= 2.0)
        return;
      if (s.animElapsedSec < 1.0) {
        alpha = 255u;
      } else {
        const double t = std::clamp(s.animElapsedSec - 1.0, 0.0, 1.0);
        alpha = static_cast<std::uint8_t>(
            std::clamp(std::lround((1.0 - t) * 255.0), 0L, 255L));
      }
      fg = SDL_Color{254, 74, 31, alpha};
    } else {
      return;
    }
    if (alpha == 0u)
      return;

    const SDL_FRect rectBase =
        ComputeOriginalChoiceSlotRectBase(n, idx, st.activeResolution);
    UiDrawOp op = MakeCaption(rectBase.x, rectBase.y, rectBase.w, rectBase.h,
                              s.text, fg, SDL_Color{0, 0, 0, 0}, true, 24);
    op.alpha = alpha;
    plan.ops.push_back(std::move(op));
  };

  if (n == 1) {
    emitSlot(0);
  } else {
    // Exact FUN_00428f10 draw order: draw non-selected first, selected last!
    if (slots[0].animState == 3) {
      emitSlot(1);
      emitSlot(0);
    } else {
      emitSlot(0);
      emitSlot(1);
    }
  }
  return plan;
}

UiRenderPlan CrossDaysUiRenderPlans::BuildTelopPlan(int episode, float alpha,
                                                    bool) {
  UiRenderPlan plan;
  plan.screenId = "telop";
  if (alpha <= 0.001f)
    return plan;
  const std::uint8_t a = static_cast<std::uint8_t>(
      std::clamp(std::lround(alpha * 255.0f), 0L, 255L));
  // Always render exact TELOP01..04.PNG via 2-layer resolution (Layer 2 serves
  // Ex01/ENG/TITLETELOP/TELOP01..04.PNG when active; Layer 1 serves retail JP).
  plan.ops.push_back(MakeFullTexture(
      CrossDaysBootConfig::TelopAssetForEpisode(episode), 0.0f, 0.0f, 800.0f,
      450.0f, a));
  return plan;
}

} // namespace CrossDays
