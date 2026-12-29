#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <Kotonoha/routing/SchoolDaysRouteMapModel.hpp>

namespace Kotonoha {

// Renderer-neutral projection of the authenticated MENU::RouteMap v1.02
// sprite tables.  All dimensions are authored logical-canvas coordinates;
// physical output sizing belongs to the presenter/viewport layer.
class SchoolDaysRouteMapRenderPlan {
public:
    struct Rect {
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float h = 0.0f;
    };

    struct Record {
        Rect source{};
        Rect destination{};
    };

    struct Size {
        int width = 0;
        int height = 0;
    };

    enum class Texture : uint8_t { Base, Chip };

    enum class Role : uint8_t {
        Base,
        NodeLocked,
        NodeAvailable,
        NodeHover,
        CommonControl,
        NodeCurrent,
        CurrentMajorPrimary,
        CurrentMajorSecondary,
        AlternateHostMajorMask,
        NavigationOverlay,
    };

    // Native table layout is exactly 33 common records followed by four N-wide
    // node bands verified in SysMenuSDHQ.dll FUN_1000CE40 / FUN_1000C3D0:
    //   Band 0 (Hover):     hovered jumpable node (+0x138)
    //   Band 1 (Locked):    globally visited SP, not jumpable in current run
    //   Band 2 (Current):   active gameplay cursor marker (+0x1e0)
    //   Band 3 (Available): jumpable SP in current run (+0x46c != 0)
    enum class NodeBand : uint8_t {
        Hover = 0,
        Locked = 1,
        Current = 2,
        Available = 3,
    };

    struct Sprite {
        Texture texture = Texture::Base;
        Role role = Role::Base;
        int index = -1;
        int recordIndex = -1;
        bool hasSource = false;
        Rect source{};
        Rect destination{};
    };

    struct Layout {
        float scale = 1.0f;
        float yOffset = 75.0f;
        int logicalWidth = 800;
        int logicalHeight = 600;
    };

    struct CompletionText {
        std::u16string text;
        Rect destination{};
        uint32_t color = UINT32_C(0xFFFFFFFF);
        int displayedPercent = 0;
    };

    static Layout LayoutFor(SchoolDaysRouteMapModel::Variant variant);
    static Size ChipSizeForPage(int major, int subpage);
    static Record CommonRecord(int recordIndex);
    static Record NodeRecord(int major, int subpage, int localIndex,
                             NodeBand band);
    static int NodeRecordIndex(int major, int subpage, int localIndex,
                               NodeBand band);
    static CompletionText CompletionTextFor(const SchoolDaysRouteMapModel& model,
                                            bool useEnglish);
    static int CompletionGlyphAdvance(uint16_t code) {
        return code < UINT16_C(0x80) ? 24 : 45;
    }

    // Proven via SysMenuSDHQ.dll v1.02 FUN_1000CE40 / FUN_1000C3D0:
    // base, per-node loop (badge Band 1/3 -> optional current Band 2 ->
    // optional hovered Band 0), hovered common 0..10, disabled nav 29..32,
    // current major tab (17+major hovered else 11+major), optional alternate
    // host mask 24..28.
    static constexpr bool NodeHoverPrecedenceProven() { return true; }

    static std::vector<Sprite> Build(const SchoolDaysRouteMapModel& model);
};

} // namespace Kotonoha
