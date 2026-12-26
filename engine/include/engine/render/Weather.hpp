#pragma once
#include <array>
#include <memory>
#include <unordered_map>
#include <cstdint>
#include <vector>

#include <raylib.h>

#include "engine/render/Environment.hpp"
#include "engine/render/GIFrame.hpp"
#include "engine/render/PointLights.hpp"
#include "engine/render/SnowCaps.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/SceneSubsystem.hpp"

namespace eng {

class MaterialLibrary;

/// Where the snow caps are built (Project Settings > Rendering > Snow Caps Built On).
enum class SnowBuilder : uint8_t { Auto, Cpu, Gpu }; // Auto: the GPU where there are compute shaders

/// The snow's last full build (since the static meshes or its shape changed): where, how long, what. With levels of
/// detail, chunks are rebuilt a few per frame as the camera moves; this sums them until all are done.
struct SnowBuild {
    bool gpu = false;
    double ms = 0.0;        // all of it
    double prepareMs = 0.0; // of which picking the faces and chunking them (on the CPU, either way)
    double buildMs = 0.0;   // and building the chunks: the CPU's grids and uploads, or the GPU's dispatches (and the wait at the end)
    int meshes = 0;         // chunks built
    size_t triangles = 0;
    bool done = false;      // every chunk at its level of detail
};

/// The snow's levels of detail (Project Settings > Rendering > Snow).
struct SnowDetail {
    float spacing = 0.5f;      // m between vertices up close; doubled each level out
    float lodDistance = 12.0f; // m: level 0 out to here, each next to twice as far (5 levels, then none)
    int budget = 200000;       // triangles at most: levels coarsen to fit
    double sliceMs = 4.0;      // building chunks for at most this long a frame (one at least)
    float minSize = 1.0f;      // m: things narrower than this (across, on the ground) get no raised snow, only painted
};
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
    /// `lights`: lamps light the flakes, drops and streaks near them (the nearest 8; a spot's cone only).
    void render(const Scene& scene, const Environment& env, const Camera3D& camera, float aspect, RenderTexture2D& target, bool hdr, float time,
                const CloudShadowFrame& clouds, const std::vector<PointLight>& lights = {});
    void release();
    /// Drops and splashes drawn last frame (stats, tests).
    [[nodiscard]] int instances() const noexcept { return instances_; }
    /// The raised snow (low-poly caps on the static meshes' upward faces, SnowCaps.hpp) for the scene to draw like
    /// its own meshes: culled, shadowed, lit by the Snow material. Rebuilt by prepare() when the static meshes or the
    /// snow's height change; empty with no snow cover or depth.
    [[nodiscard]] const std::vector<SubsystemDraw>& snowDraws() const noexcept { return snowDraws_; }
    /// CPU or GPU (compute: GL 4.3 / GLES 3.1) for the snow caps; changing it rebuilds them.
    void setSnowBuilder(SnowBuilder b) noexcept;
    void setSnowDetail(const SnowDetail& d) noexcept;
    [[nodiscard]] const SnowBuild& lastSnowBuild() const noexcept { return lastSnowBuild_; }
    /// Chunks still to build at their level of detail (a few are each frame).
    [[nodiscard]] size_t snowPending() const noexcept { return snowPending_; }
    /// The triangles of raised snow drawn now (after levels of detail and the budget).
    [[nodiscard]] size_t snowTriangles() const noexcept { return snowTriangles_; }
    /// A drawn snow chunk's vertices or normals, read back (tests: the GPU's against the CPU's). Slow.
    [[nodiscard]] std::vector<float> readSnowVertices(size_t draw, bool normals = false) const;

private:
    bool ready();
    void updateSnow(const Scene& scene, const Camera3D& camera, const SnowShape& shape);
    void releaseSnow();
    void releaseChunkModels();
    [[nodiscard]] Model buildChunk(const SnowChunk& chunk, float spacing, bool gpu);
    bool computeReady();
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
    struct ChunkState {
        SnowChunk chunk;
        int built = 0;  // its level of detail as built, + 1 (0: none)
        std::array<size_t, 5> triangles{}; // at each level (for the budget), at the spacing below
        float trianglesAt = -1.0f;
        Model model{};
        uint64_t revision = 0;
    };
    /// One static mesh the snow stands on: its chunks, kept while it stays put (moving it, or a partition cell loading
    /// or putting it away, re-prepares that one alone and rebuilds only the chunks near it).
    struct SourceState {
        BoundingBox world{};                          // its box in the world (an obstacle for drifts and shelter)
        std::vector<std::unique_ptr<ChunkState>> chunks; // (stable: draws point at their models)
        bool seen = false;                            // still in the scene this frame
    };
    std::unordered_map<uint64_t, SourceState> snowSources_; // by its model and where it is
    std::vector<ChunkState*> snowChunks_;                    // every source's, this frame
    std::vector<SubsystemDraw> snowDraws_;
    MeshRenderer snowRenderer_{};
    SnowShape snowShape_;
    DriftField drift_;
    unsigned driftBuffer_ = 0; // drift_.top on the GPU
    std::vector<unsigned> snowScratch_; // a frame's chunk inputs on the GPU
    uint64_t snowKey_ = 0, snowLook_ = 0, snowRevision_ = 0;
    SnowBuilder snowBuilder_ = SnowBuilder::Auto;
    SnowDetail snowDetail_;
    SnowBuild lastSnowBuild_;
    size_t snowPending_ = 0, snowTriangles_ = 0;
    bool snowGpu_ = false;
    unsigned snowCompute_ = 0;
    bool snowComputeTried_ = false;
};

} // namespace eng
