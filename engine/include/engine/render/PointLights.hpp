#pragma once
#include <string>
#include <unordered_map>
#include <vector>

#include <raylib.h>

#include "engine/render/MaterialParams.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"

namespace eng {

class MaterialLibrary;
class Scene;

/// Light from a point: a glowing object's centre. `color` is linear with the intensity baked in
/// (radiant intensity: the irradiance 1 m away, facing it); it fades to nothing at `range`.
struct PointLight {
    Vector3 position{};
    Vector3 color{};
    float radius = 0.1f; // the glowing object's size: closer than this, the light gets no brighter
    float range = 6.0f;
    // Spot lights: where it points (zero: a point light, all round) and its cone (cosines of the half-angles).
    Vector3 direction{};
    float cosInner = 1.0f, cosOuter = -1.0f;
    // A light function patterning it on surfaces (lighting.glsl): 0 none, 1 blinds, 2 leaves, 3 caustics.
    int pattern = 0;
    float patternScale = 1.0f, patternSpeed = 1.0f;
    float patternIntensity = 1.0f; // 0..1: how much of the pattern shows
};

/// Point lights a view's shaders take (lighting.glsl's MAX_POINT_LIGHTS): the ones that matter most.
inline constexpr int kMaxPointLights = 16;

/// Moving (not Static) MeshRenderers whose material glows, as point lights at their centres: the
/// lit shader lights surfaces with them directly, global illumination bounces them. (Static glowing
/// meshes are part of the GI scene itself, so they aren't lights here: that would count them twice.)
/// A glowing object of radiance L and radius r shines with intensity L * pi * r^2.
class EmitterLights {
public:
    explicit EmitterLights(MaterialLibrary& materials) noexcept : materials_(materials) {}

    /// Main thread. Valid until the next collect.
    const std::vector<PointLight>& collect(const Scene& scene, float range);

private:
    struct CachedSurface {
        material::GISurface surface;
        double at = 0;
    };
    [[nodiscard]] const material::GISurface& surfaceOf(const std::string& material);

    MaterialLibrary& materials_;
    std::unordered_map<std::string, CachedSurface> surfaces_;
    std::unordered_map<const Model*, BoundingBox> bounds_;
    uint64_t boundsRevision_ = 0; // AssetManager::modelRevision()
    std::vector<PointLight> lights_;
};

/// A Light component at a world pose as the shader's light (`t` seconds: flicker and the time-based
/// light functions; `seed` makes lights flicker out of step).
[[nodiscard]] PointLight pointLightOf(const Light& light, const hierarchy::Pose& pose, float seed, float t);

/// The (at most) kMaxPointLights lights brightest at `eye` (intensity over squared distance, past
/// their range last), into `out`.
void pickPointLights(const std::vector<PointLight>& all, Vector3 eye, std::vector<PointLight>& out);

} // namespace eng
