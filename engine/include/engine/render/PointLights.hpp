#pragma once
#include <string>
#include <unordered_map>
#include <vector>

#include <raylib.h>

#include "engine/render/MaterialParams.hpp"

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

/// The (at most) kMaxPointLights lights brightest at `eye` (intensity over squared distance, past
/// their range last), into `out`.
void pickPointLights(const std::vector<PointLight>& all, Vector3 eye, std::vector<PointLight>& out);

} // namespace eng
