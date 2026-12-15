#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include <swaggi/settings.h>

namespace eng {

/// How the sun/moon light reaches surfaces. New techniques (GI, probes...) get a value here,
/// a case in SceneRenderer::prepare and their own settings struct below.
enum class Illumination : uint8_t { None, CascadedShadows };

inline constexpr std::array<std::string_view, 2> kIlluminationNames{"none", "cascadedShadows"};
inline constexpr std::array<const char*, 2> kIlluminationLabels{"None (unshadowed)", "Cascaded Shadow Maps"};

[[nodiscard]] constexpr std::string_view toString(Illumination m) noexcept { return kIlluminationNames[static_cast<size_t>(m)]; }
[[nodiscard]] constexpr std::optional<Illumination> illuminationFrom(std::string_view s) noexcept {
    for (size_t i = 0; i < kIlluminationNames.size(); ++i)
        if (kIlluminationNames[i] == s) return static_cast<Illumination>(i);
    return std::nullopt;
}

/// Cascaded shadow maps for the directional light. Biases are in shadow-map texels, so they
/// scale with each cascade's resolution instead of needing retuning per distance.
struct ShadowSettings {
    static constexpr int kMaxCascades = 4;
    int cascades = 3;           // 1..4 slices of the view, each with its own map
    int resolution = 2048;      // texels per cascade side
    float distance = 60.0f;     // meters from the camera that get shadows
    float splitLambda = 0.75f;  // 0 = even splits, 1 = logarithmic (more detail near the camera)
    float bias = 1.0f;          // depth bias, texels
    float normalBias = 1.5f;    // receiver offset along its normal, texels
    int softness = 1;           // PCF radius in texels: 0 = hard
    float strength = 1.0f;      // 0 = no darkening, 1 = full shadow
    float blend = 0.1f;         // fraction of each cascade cross-faded into the next (and out at the end)
};

/// Diffuse global illumination (SwaGI): light bouncing off surfaces, sky light kept out of
/// covered areas, glowing materials lighting what's around them. Probes around the camera are
/// re-lit on the worker threads; Static meshes are what their rays hit. Works with any
/// Illumination method (the sun's shadows stay the shadow maps' job).
struct GlobalIlluminationSettings {
    bool enabled = false;
    float intensity = 1.0f;        // scales the bounced/sky light
    bool dynamicEmitters = true;   // moving glowing objects' light bounces too (LightingSettings::emitters)
    float smoothing = 0.15f;       // seconds: probe changes fade in over about this long (0 = at once)
    SwagGI::GISettings probes = SwagGI::GISettings::preset(SwagGI::Quality::Medium); // grid, rays, quality
};

/// Moving (not Static) MeshRenderers with a glowing material light their surroundings: point lights
/// at their centres (the nearest/brightest kMaxPointLights per view, no shadows). Static glowing
/// meshes light things through global illumination instead.
struct EmitterLightSettings {
    bool enabled = true;
    float range = 6.0f; // meters: where their light has faded out (and GI re-lights around one that moved)
};

/// Contact shadows: SwaGI's GTAO, screen-space ambient occlusion from the depth+normal prepass (so it
/// needs Depth Prepass on). It darkens the indirect light (GI or the plain ambient) in creases and
/// where things meet, finer than the GI probes' spacing can.
inline SwagGI::AOSettings defaultContactShadows() {
    SwagGI::AOSettings a;
    a.enabled = false; // costs two full-screen passes: opt in
    a.halfRes = true;  // about 3x cheaper; the depth-aware blur keeps edges clean
    return a;
}

struct LightingSettings {
    Illumination method = Illumination::CascadedShadows;
    ShadowSettings shadows;
    GlobalIlluminationSettings gi;
    EmitterLightSettings emitters;
    SwagGI::AOSettings contactShadows = defaultContactShadows();
};

} // namespace eng
