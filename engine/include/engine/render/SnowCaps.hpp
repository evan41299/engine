#pragma once
#include <cstdint>
#include <vector>

#include <raylib.h>

namespace eng {

/// Low-poly snow standing on what faces the sky: a mesh's upward faces (placed in the world by `world`), split into
/// a coarse grid, raised `depth` metres with a little jitter per vertex (facets, once flat shaded) and rounded down
/// toward their outer edges, with a skirt down to the surface there. World-space vertices; nothing is shared with
/// the source mesh. The building block of WeatherRenderer's snow; pure CPU (a compute shader could do the same).
struct SnowCap {
    std::vector<float> positions; // xyz per vertex, triangles (no index buffer)
    BoundingBox bounds{{0, 0, 0}, {0, 0, 0}};
    [[nodiscard]] bool empty() const noexcept { return positions.empty(); }
};

struct SnowCapOptions {
    float depth = 0.15f;    // m at the middle of a face
    float spacing = 0.7f;   // m between grid vertices, about (coarser on big faces: at most `maxDivisions` per edge)
    int maxDivisions = 16;
    float minUp = 0.55f;    // faces whose normal's y is less hold no snow
    float rim = 0.3f;       // m from an outer edge over which it rounds down
    size_t maxTriangles = 20000; // bigger meshes are skipped (imported detail models: their faces are tiny anyway)
};

[[nodiscard]] SnowCap buildSnowCap(const Mesh& mesh, const Matrix& world, const SnowCapOptions& options);

} // namespace eng
