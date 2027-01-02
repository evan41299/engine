#pragma once
#include "engine/render/BlobShadows.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include <swaggi/settings.h>

namespace eng {

/// How the sun/moon light reaches surfaces. New techniques (GI, probes...) get a value here,
/// a case in SceneRenderer::prepare and their own settings struct below.
enum class Illumination : uint8_t { None, BlobShadows, CascadedShadows };

inline constexpr std::array<std::string_view, 3> kIlluminationNames{"none", "blobShadows", "cascadedShadows"};
inline constexpr std::array<const char*, 3> kIlluminationLabels{"None (unshadowed)", "Blob Shadows (cheap, moving objects)", "Cascaded Shadow Maps"};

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
    // Far shadows: one more map, far wider and coarser, of Static meshes only. Cached: redrawn only
    // when the camera has moved a quarter of its range, the light has turned, or static geometry
    // changed. The last cascade cross-fades into it instead of into no shadow.
    bool farShadows = true;
    float farDistance = 300.0f; // meters around the camera it covers (fades out towards ~3/4 of it)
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
    float geometryInterval = 0.25f; // seconds between looks for static geometry that changed: what breaks or moves meanwhile is one update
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

/// Planar reflections: meshes with a PlanarReflection component (floors, water, mirrors) show the scene
/// mirrored in them, re-rendered from a mirrored camera. Only the planes nearest the camera get one,
/// smaller the farther away they are; within a plane the image blurs with distance; past `distance`
/// surfaces fall back to the sky reflection every material already has. Sharpness follows each
/// material's roughness, so a mirror wants a low one. The reflected scene is drawn without shadows
/// (cascades or blobs): cheaper, and rarely noticed in a mirror image.
struct ReflectionSettings {
    enum class Quality : uint8_t { Low, Medium, High, Ultra, Custom };
    bool enabled = false;          // each reflection is another scene render: opt in
    Quality quality = Quality::Medium;
    float resolution = 0.5f;       // of the view's size, for the nearest planes
    float fullDistance = 8.0f;     // meters: planes this close get full `resolution`; each doubling halves it (to a quarter)
    float distance = 40.0f;        // meters: planes farther than this get none (they fade out towards it)
    int maxPlanes = 2;             // reflections rendered per view, nearest first
    float blur = 1.0f;             // how fast reflections blur with distance (0 = sharp all the way)

    /// The preset's values (Custom keeps the current ones).
    void apply(Quality q) noexcept {
        quality = q;
        switch (q) {
        case Quality::Low: resolution = 0.25f, fullDistance = 4.0f, distance = 20.0f, maxPlanes = 1, blur = 1.5f; break;
        case Quality::Medium: resolution = 0.5f, fullDistance = 8.0f, distance = 40.0f, maxPlanes = 2, blur = 1.0f; break;
        case Quality::High: resolution = 0.75f, fullDistance = 15.0f, distance = 70.0f, maxPlanes = 3, blur = 0.75f; break;
        case Quality::Ultra: resolution = 1.0f, fullDistance = 30.0f, distance = 120.0f, maxPlanes = 4, blur = 0.5f; break;
        case Quality::Custom: break;
        }
    }
};
inline constexpr std::array<std::string_view, 5> kReflectionQualityNames{"low", "medium", "high", "ultra", "custom"};
inline constexpr std::array<const char*, 5> kReflectionQualityLabels{"Low", "Medium", "High", "Ultra", "Custom"};

struct LightingSettings {
    Illumination method = Illumination::CascadedShadows;
    ShadowSettings shadows;
    BlobShadowSettings blobs;
    GlobalIlluminationSettings gi;
    EmitterLightSettings emitters;
    SwagGI::AOSettings contactShadows = defaultContactShadows();
    ReflectionSettings reflections;
};

} // namespace eng
