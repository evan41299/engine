#pragma once
#include <array>
#include <limits>
#include <memory>
#include <unordered_map>
#include <cstdint>
#include <vector>

#include <raylib.h>

#include "engine/render/Environment.hpp"
#include "engine/render/GIFrame.hpp"
#include "engine/render/PointLights.hpp"
#include "engine/render/weather/SnowCaps.hpp"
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
    /// The raised snow (SnowCaps.hpp: from height grids, in 8 m tiles) for the scene to draw like its own meshes:
    /// culled, shadowed, lit by the Snow material. Tiles are rebuilt by prepare() as static meshes near them change,
    /// as the snow's shape changes, and as their level of detail does; empty with no snow cover or depth.
    [[nodiscard]] const std::vector<SubsystemDraw>& snowDraws() const noexcept { return snowDraws_; }
    /// CPU or GPU (compute: GL 4.3 / GLES 3.1) for the raised snow; changing it rebuilds it.
    void setSnowBuilder(SnowBuilder b) noexcept;
    void setSnowDetail(const SnowDetail& d) noexcept;
    [[nodiscard]] const SnowBuild& lastSnowBuild() const noexcept { return lastSnowBuild_; }
    /// Tiles still to build at their level of detail (a few are each frame).
    [[nodiscard]] size_t snowPending() const noexcept { return snowPending_; }
    /// The triangles of raised snow drawn now (after levels of detail and the budget).
    [[nodiscard]] size_t snowTriangles() const noexcept { return snowTriangles_; }
    /// A drawn snow tile's vertices or normals, read back (tests). Slow.
    [[nodiscard]] std::vector<float> readSnowVertices(size_t draw, bool normals = false) const;
    /// Tests: a tile built from this grid by the CPU or the GPU's compute shader, read back.
    [[nodiscard]] SnowCap buildTileForTest(const SnowTileGrid& grid, const SnowShape& shape, const DriftField& drift, bool gpu);
    /// Tests: tile (ix, iz)'s height grid at a level of detail as the GPU renders it, or the CPU rasterizes it (after a
    /// prepare(), from the static meshes it found).
    [[nodiscard]] SnowTileGrid tileTopsForTest(int ix, int iz, int lod, bool gpu);
    /// Tests: the trail map at p (the lowest bottom of what pressed in there; 1e9 nothing), read back. Slow.
    [[nodiscard]] float trailCeilingForTest(Vector3 p) const;

private:
    bool ready();
    void updateSnow(const Scene& scene, const Camera3D& camera, const SnowShape& shape);
    void releaseSnow();
    struct TileState;
    [[nodiscard]] SnowTileGrid tileGrid(const TileState& tile, int lod) const; // its corner, cells and apron (no heights)
    void tileTops(const TileState& tile, SnowTileGrid& grid, bool gpu);         // its heights (the GPU's: into a target)
    [[nodiscard]] Model buildTile(const TileState& tile, int lod, bool gpu);
    [[nodiscard]] Model runTileCompute(const SnowTileGrid& grid, unsigned topTexture, const SnowShape& shape);
    unsigned topTarget(int side); // the GPU's height render target for a grid this size (kept for reuse)
    bool computeReady();
    void drawShelter(const Scene& scene, Vector2 corner, float baseY, Vector2 slope);
    MaterialLibrary& materials_;
    Shader shelter_{}, rain_{}, snow_{};
    // The snow's trail map (trail.glsl): what pressed into the snow around the camera.
    void updateTrail(const Scene& scene, const Camera3D& camera);
    void trailQuad(int x0, int z0, int x1, int z1); // the bound trail program over these world texels (wrapping)
    RenderTexture2D trail_{};
    Shader trailShader_{};
    int trailX_ = std::numeric_limits<int>::min(), trailZ_ = 0; // its corner, in world texels
    double trailTime_ = -1.0;
    bool tried_ = false;
    RenderTexture2D shelterMap_{};
    Vector4 shelterArea_{};
    Vector3 shelterAt_{};
    Vector2 shelterSlope_{}; // the rain's sideways drift per metre fallen, the map was drawn along
    double shelterTime_ = -1.0;
    unsigned emptyVao_ = 0;
    int instances_ = 0;
    /// One static mesh the snow can stand on, kept by its model and where it is.
    struct SourceState {
        const Model* model = nullptr;
        Matrix matrix{};
        BoundingBox world{}; // its box in the world (an obstacle for drifts)
        bool seen = false;   // still in the scene this frame
    };
    /// One 8 m tile of raised snow (fall space: x + slope.x y, z + slope.y y).
    struct TileState {
        int ix = 0, iz = 0;
        int built = 0;                  // its level of detail as built, + 1 (0: none; negative: marked to rebuild, still drawn)
        Model model{};
        uint64_t revision = 0;
        float low = 1e30f, high = -1e30f; // what stands on it, bottom to top (bounds)
        std::vector<uint64_t> sources;  // the static meshes over it and its apron
        bool seen = false;
    };
    std::unordered_map<uint64_t, SourceState> snowSources_; // by model and where it is
    std::unordered_map<int64_t, std::unique_ptr<TileState>> snowTiles_; // (stable: draws point at their models)
    std::unordered_map<int, RenderTexture2D> topTargets_;
    Shader snowTop_{}; // the meshes' heights from above (shelter.vs, snowtop.fs)
    std::vector<SubsystemDraw> snowDraws_;
    MeshRenderer snowRenderer_{};
    SnowShape snowShape_;
    DriftField drift_;
    unsigned driftBuffer_ = 0; // drift_.top on the GPU
    std::vector<unsigned> snowScratch_; // a frame's tile scratch buffers on the GPU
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
