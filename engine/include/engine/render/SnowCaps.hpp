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

/// What both builders start from (CPU, quick: one pass over the triangles): the faces that hold snow, in world space,
/// which of their edges are outer ones, and the grid size. buildSnowCap() expands it on the CPU; the compute shader
/// content/shaders/snowcaps.comp the same on the GPU (WeatherRenderer), into a fixed-size slot per face.
struct SnowCapInput {
    std::vector<float> faces;          // 3 corners per face, as vec4s (std430: xyz, w unused)
    std::vector<uint32_t> faceOuter;   // per face: bit e set when edge e (corner e to e+1) is an outer edge
    std::vector<float> outer;          // 2 ends per outer edge, as vec4s
    int divisions = 1;                 // L: grid steps along each face edge
    float depth = 0.0f, rim = 0.3f;
    BoundingBox bounds{{0, 0, 0}, {0, 0, 0}}; // of the faces, raised by the most the snow can stand
    [[nodiscard]] size_t faceCount() const noexcept { return faceOuter.size(); }
    /// Triangles per face in the fixed layout: L^2 on top, 2 per skirt segment on each of 3 edges (degenerate where
    /// an edge isn't outer).
    [[nodiscard]] size_t slotsPerFace() const noexcept { return static_cast<size_t>(divisions * divisions + 6 * divisions); }
    [[nodiscard]] size_t vertexCount() const noexcept { return faceCount() * slotsPerFace() * 3; }
};

[[nodiscard]] SnowCapInput prepareSnowCap(const Mesh& mesh, const Matrix& world, const SnowCapOptions& options);
[[nodiscard]] SnowCap buildSnowCap(const SnowCapInput& input);
[[nodiscard]] inline SnowCap buildSnowCap(const Mesh& mesh, const Matrix& world, const SnowCapOptions& options) {
    return buildSnowCap(prepareSnowCap(mesh, world, options));
}
/// The jitter both builders use (and snowcaps.comp mirrors): 0..1 from a point quantized to the millimetre.
[[nodiscard]] float snowCapNoise(float x, float y, float z) noexcept;

} // namespace eng
