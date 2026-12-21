#pragma once
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <raylib.h>

#include "engine/scene/Components.hpp"
#include "terrain/TerrainSettings.hpp"

namespace eng {

class Jobs;

/// A level's terrain at runtime: generated from TerrainSettings (only those are saved), in tiles on the
/// world partition grid. Heights are made when something needs them (a camera nearby, physics, a query)
/// and dropped when nothing does; regenerating gives the same numbers.
///
/// Each tile is a grid of (resolution + 1)^2 samples. Cells are split into two triangles along the
/// diagonal from (x, z+1) to (x+1, z), the way Box3D's heightfields are, so what you see is exactly
/// what you stand on, and height() answers on those same triangles.
///
/// Drawing (on the render thread, which has GL): near tiles in 64-sample chunks at four levels of
/// detail, far ones as a single coarse mesh; skirts (strips hanging under every edge) hide the cracks
/// between neighbours drawn at different levels.
class Terrain {
public:
    /// Where tile generation runs; null (default): the application's workers (Jobs::shared()), if any.
    static void setDefaultJobs(Jobs* jobs) noexcept;

    Terrain();
    ~Terrain();
    Terrain(const Terrain&) = delete;
    Terrain& operator=(const Terrain&) = delete;

    /// Follows these settings: when anything that shapes the ground changed, everything made from the
    /// old ones goes (tiles, meshes) and version() moves on. Cheap when nothing changed: call it often.
    void configure(const TerrainSettings& settings, float cellSize);
    [[nodiscard]] bool enabled() const noexcept { return settings_.enabled && tilesX_ > 0 && tilesZ_ > 0; }
    /// Changes whenever the shape does (collision, GI and caches made from the old one are stale).
    [[nodiscard]] uint64_t version() const noexcept { return version_; }
    [[nodiscard]] const TerrainSettings& settings() const noexcept { return settings_; }

    // ---- the shape ----
    /// Is (x, z) on the terrain?
    [[nodiscard]] bool covers(float x, float z) const noexcept;
    /// Ground height at (x, z) on the tile triangles (generating that tile if needed). 0 off the terrain.
    [[nodiscard]] float height(float x, float z) const;
    /// Up-facing normal of the ground there.
    [[nodiscard]] Vector3 normal(float x, float z) const;
    /// Where a ray first meets the ground within `maxDistance` (editor drops and placement), if it does.
    [[nodiscard]] std::optional<Vector3> raycast(Vector3 origin, Vector3 direction, float maxDistance = 10000.0f) const;

    // ---- tiles ----
    struct TileKey {
        int x = 0, z = 0; // grid coordinates: tile (0, 0) starts at origin(0, 0)
        bool operator==(const TileKey&) const = default;
    };
    [[nodiscard]] int tilesX() const noexcept { return tilesX_; }
    [[nodiscard]] int tilesZ() const noexcept { return tilesZ_; }
    [[nodiscard]] int resolution() const noexcept { return res_; }
    [[nodiscard]] float cellSize() const noexcept { return cell_; }
    [[nodiscard]] float spacing() const noexcept { return cell_ / static_cast<float>(res_); }
    /// The tile's corner with the lowest x and z.
    [[nodiscard]] Vector2 origin(TileKey t) const noexcept;
    /// The tile under (x, z) (may be off the terrain: check contains()).
    [[nodiscard]] TileKey tileAt(float x, float z) const noexcept;
    [[nodiscard]] bool contains(TileKey t) const noexcept { return t.x >= 0 && t.z >= 0 && t.x < tilesX_ && t.z < tilesZ_; }
    /// The tile's samples, row by row along z ((resolution + 1)^2), made now if they aren't yet.
    [[nodiscard]] const std::vector<float>& heights(TileKey t) const;
    /// Makes several tiles' samples at once, on the workers.
    void generate(const std::vector<TileKey>& tiles) const;
    /// Drops samples of tiles not used for `idleSeconds` (drawing, physics and queries count as use).
    void evict(float idleSeconds) const;
    [[nodiscard]] size_t tilesInMemory() const noexcept;
    /// The lowest and highest heights the samples can hold (for Box3D's quantization: every tile
    /// uses the same range, so neighbours line up exactly).
    [[nodiscard]] float minHeight() const noexcept { return minH_; }
    [[nodiscard]] float maxHeight() const noexcept { return maxH_; }

    // ---- drawing (render thread) ----
    /// Levels of detail follow the nearest viewer of the last moments (every view of this frame counts,
    /// so split screen and several viewports agree). Builds the meshes that need it (a few per call).
    void prepareView(Vector3 viewer);
    struct ChunkDraw {
        const Model* model;
        Matrix transform;
        Vector3 center, extent; // world bounds
        int lod;                // 0 finest .. 4 the far mesh
        uint64_t revision;      // changes whenever this mesh is rebuilt (the model's address doesn't)
    };
    /// What to draw now (after prepareView): every tile within view distance.
    void draws(std::vector<ChunkDraw>& out) const;
    /// What terrain draws are drawn as (material, shadows, static).
    [[nodiscard]] const MeshRenderer& renderer() const noexcept { return renderer_; }
    /// Frees every GL mesh (keeps heights). Call with the GL context current.
    void releaseMeshes();

    /// Triangles for global illumination (world space), coarse enough to keep the whole terrain cheap.
    void appendTriangles(std::vector<Vector3>& vertices, std::vector<uint32_t>& indices, int maxTriangles = 150000) const;

    /// The terrain's vertex colors at a point (r grass, g rock, b snow, a sand): its layer rules.
    [[nodiscard]] Color layerWeights(float height, Vector3 normal) const;

private:
    struct Tile;
    struct Chunk;
    [[nodiscard]] Tile& tile(TileKey t) const;
    [[nodiscard]] float sample(int gx, int gz) const; // global sample index: a tile's, or straight from the generator
    void fill(Tile& t) const;
    [[nodiscard]] int wantedLevel(const Tile& t, int cx, int cz) const;
    [[nodiscard]] float distanceTo(Vector3 center, Vector3 extent) const;
    void touch(Tile& t) const;

    TerrainSettings settings_;
    MeshRenderer renderer_;
    float cell_ = 256.0f;
    int res_ = 256, tilesX_ = 0, tilesZ_ = 0;
    float halfX_ = 0.0f, halfZ_ = 0.0f, minH_ = -1000.0f, maxH_ = 2000.0f;
    uint64_t version_ = 0;
    uint64_t shapeHash_ = 0;
    uint64_t builds_ = 0; // mesh uploads so far: each mesh's revision
    mutable std::vector<std::unique_ptr<Tile>> tiles_;
    struct Viewer {
        Vector3 position;
        std::chrono::steady_clock::time_point seen;
    };
    std::vector<Viewer> viewers_;
};

} // namespace eng
