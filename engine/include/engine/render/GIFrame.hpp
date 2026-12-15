#pragma once
#include <swaggi/atlas.h>

namespace eng {

/// What materials need from global illumination for one view: the probe atlas (a GL texture id)
/// and the clipmap window it holds (lighting.glsl's swaggi* uniforms). Inactive: plain ambient.
struct GIFrame {
    unsigned texture = 0;
    SwagGI::GpuLevels levels;
    float normalBias = 0.25f, visMargin = 0.0f, intensity = 1.0f;
    [[nodiscard]] bool active() const noexcept { return texture != 0 && levels.count > 0; }
};

} // namespace eng
