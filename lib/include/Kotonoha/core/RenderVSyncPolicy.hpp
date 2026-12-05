#pragma once

#include <string_view>

namespace Kotonoha {

// SDL's macOS software renderer can forward VSync to its internal window
// texture renderer without updating the outer renderer's reported property.
// When the requested value changes, force the setter for that specific path
// rather than trusting the stale query result.
inline bool ShouldApplyRenderVSync(const char *rendererName, int reportedVsync,
                                   bool requested, bool previous,
                                   bool applePlatform) noexcept {
  const bool software = rendererName &&
                        std::string_view(rendererName) == "software";
  return reportedVsync != (requested ? 1 : 0) ||
         (applePlatform && software && requested != previous);
}

} // namespace Kotonoha
