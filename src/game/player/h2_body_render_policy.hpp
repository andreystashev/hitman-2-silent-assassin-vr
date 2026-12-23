#pragma once

namespace H2BodyRenderPolicy {
// The complete player outfit can only be exposed in first person when the
// camera and the private head filter both recognize the current renderer.
constexpr bool DefaultHeadFilter = true;
struct Plan {
    bool headFilter = false, coatRebind = false;
    constexpr bool FullBody(bool cameraVerified, bool headFilterVerified) const {
        return headFilter && cameraVerified && headFilterVerified;
    }
};
constexpr Plan Select(bool openGl, bool d3dHeadFilter = DefaultHeadFilter,
                      bool glHeadFilter = DefaultHeadFilter) {
    const bool enabled = openGl ? glHeadFilter : d3dHeadFilter;
    return {enabled, enabled && !openGl};
}
} // namespace H2BodyRenderPolicy
