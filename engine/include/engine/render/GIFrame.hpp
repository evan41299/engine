#pragma once
#include <array>

#include <raylib.h>

#include <swaggi/atlas.h>

namespace eng {

/// What materials need from global illumination for one view: the probe atlas (a GL texture id)
/// and the clipmap window it holds (lighting.glsl's swaggi* uniforms). Inactive: plain ambient.
struct GIFrame {
    unsigned texture = 0;
    SwagGI::GpuLevels levels;
    float normalBias = 0.25f, visMargin = 0.0f, intensity = 1.0f;
    std::array<float, 3> focus{}; // where the windows were centred (gi.glsl's giFocus)
    [[nodiscard]] bool active() const noexcept { return texture != 0 && levels.count > 0; }
};

/// The clouds' shadow on the ground this frame (CloudRenderer::shadow), for the lit shaders.
struct CloudShadowFrame {
    unsigned texture = 0; // transmittance in r; rain amount 0..1 in g (when rainMask)
    Vector4 area{};       // world xz of the corner, size, the plane's height
    float strength = 0.0f; // 0: no shadows (the map may still carry the rain mask)
    bool rainMask = false;
    float beyond = 1.0f;   // the sunlight let through where the map doesn't reach (CloudRenderer::shadow)
    [[nodiscard]] bool active() const noexcept { return texture != 0 && (strength > 0.0f || rainMask); } // the rain mask alone too: wet only where it rains
};

/// The weather this frame (WeatherRenderer::prepare), for the lit shaders: how wet, and what's sheltered.
struct WeatherFrame {
    float wetness = 0.0f, rain = 0.0f;
    unsigned shelter = 0; // height of the highest surface over each spot (r, world y), around the camera
    Vector4 shelterArea{}; // world xz of its corner, size
    Vector3 rainDir{0.0f, -1.0f, 0.0f}; // the way the rain (or, when it's heavier, the snow) falls: roofs and walls shelter along it
    float snow = 0.0f, snowCover = 0.0f, snowDepth = 0.0f;
    int snowShading = 2, snowBands = 4;
    float snowPatchScale = 1.0f, snowPatchEdge = 0.12f, snowSides = 0.0f, snowSideIntensity = 1.0f, windSpeed = 0.0f;
    unsigned trail = 0;   // the snow's trail map (trail.glsl): the lowest bottom of what pressed in, per texel
    Vector4 trailArea{};  // its texel size (m), its corner in world texels (x, z), -
    Vector4 trample{0.40f, 0.45f, 0.55f, 0.3f}; // packed snow: linear colour, edge width (m)
    float trampleDither = 1.0f, trampleThinning = 0.6f;
    [[nodiscard]] bool active() const noexcept { return wetness > 0.0f || rain > 0.0f || snow > 0.0f || snowCover > 0.0f; }
};

/// Contact shadows (ViewBuffers::resolveContactShadows): what the lit shader multiplies indirect light by.
struct AOFrame {
    unsigned texture = 0; // AO in r, at full or half resolution
    int scale = 1;        // 2: half resolution
    bool multiBounce = true;
    [[nodiscard]] bool active() const noexcept { return texture != 0; }
};

/// Half-resolution GI from a depth+normal prepass (ViewBuffers): what the lit shader upsamples.
struct GIBuffer {
    std::array<unsigned, 3> irradiance{}; // half res RGBA16F: irradiance as a + b . n (gi.glsl's GIL1)
    unsigned normals = 0;                 // full res G-buffer: normal + view depth
    [[nodiscard]] bool active() const noexcept { return irradiance[0] != 0 && normals != 0; }
};

} // namespace eng
