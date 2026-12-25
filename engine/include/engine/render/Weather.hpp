#pragma once
#include <cstdint>
#include <vector>

#include <raylib.h>

#include "engine/render/Environment.hpp"
#include "engine/render/GIFrame.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/SceneSubsystem.hpp"

namespace eng {

class MaterialLibrary;
class Scene;

/// World Settings > Weather for one view: the shelter map (from straight above, the height of the highest surface
/// over each spot around the camera: what roofs keep dry and where rain stops) and the rain around the camera.
///
///     renderer.setWeather(weather.prepare(scene, camera));                   // before the scene
///     weather.render(scene, env, camera, aspect, target, hdr, time, cloudShadow); // after it and the clouds
class WeatherRenderer {
public:
    explicit WeatherRenderer(MaterialLibrary& materials) noexcept : materials_(materials) {}
    ~WeatherRenderer();
    WeatherRenderer(const WeatherRenderer&) = delete;
    WeatherRenderer& operator=(const WeatherRenderer&) = delete;

    /// The frame for the lit shaders, updating the shelter map when the camera has moved enough (or every half
    /// second, for things moving under it). Outside any render target. Inactive when the weather's off.
    [[nodiscard]] WeatherFrame prepare(const Scene& scene, const Camera3D& camera);
    /// Rain streaks (three layers of boxes around the camera: 8, 24 and 70 m) and splashes into `target`, depth tested
    /// against it. `clouds`: the rain mask in its g channel, when it has one.
    void render(const Scene& scene, const Environment& env, const Camera3D& camera, float aspect, RenderTexture2D& target, bool hdr, float time,
                const CloudShadowFrame& clouds);
    void release();
    /// Drops and splashes drawn last frame (stats, tests).
    [[nodiscard]] int instances() const noexcept { return instances_; }
    /// The raised snow (low-poly caps on the static meshes' upward faces, SnowCaps.hpp) for the scene to draw like
    /// its own meshes: culled, shadowed, lit by the Snow material. Rebuilt by prepare() when the static meshes or the
    /// snow's height change; empty with no snow cover or depth.
    [[nodiscard]] const std::vector<SubsystemDraw>& snowDraws() const noexcept { return snowDraws_; }

private:
    bool ready();
    void updateSnow(const Scene& scene, float height);
    void releaseSnow();
    void drawShelter(const Scene& scene, Vector2 corner, float baseY, Vector2 slope);
    MaterialLibrary& materials_;
    Shader shelter_{}, rain_{};
    bool tried_ = false;
    RenderTexture2D shelterMap_{};
    Vector4 shelterArea_{};
    Vector3 shelterAt_{};
    Vector2 shelterSlope_{}; // the rain's sideways drift per metre fallen, the map was drawn along
    double shelterTime_ = -1.0;
    unsigned emptyVao_ = 0;
    int instances_ = 0;
    std::vector<Model> snowModels_;
    std::vector<SubsystemDraw> snowDraws_;
    MeshRenderer snowRenderer_{};
    uint64_t snowKey_ = 0, snowRevision_ = 0;
};

} // namespace eng
