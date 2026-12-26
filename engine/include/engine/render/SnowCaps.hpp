#pragma once
#include <cstdint>
#include <vector>

#include <raylib.h>

namespace eng {

/// Raised snow on what faces the sky, built in chunks so it can be detailed near the camera and coarse far off:
///  1. prepareSnowChunks (once per static scene / snow change, CPU, quick): a mesh's upward faces in world space, split
///     evenly until no edge is longer than a few metres, grouped into 8 m chunks, each knowing which of its edges are
///     outer ones (where the snow ends, with a skirt down to the surface) and the outer edges nearby (it rounds down
///     toward them).
///  2. buildSnowCap (per chunk, whenever its level of detail changes): each face split into an L x L grid (L from the
///     chunk's longest edge over the spacing), raised by snowHeight(), with a normal per vertex from its slope.
///     content/shaders/snowcaps.comp does step 2 on the GPU, the very same maths (and the same 32-bit hash), into the
///     buffers the chunk is drawn from.

/// How the snow stands (World Settings > Weather > Snow).
struct SnowShape {
    float depth = 0.15f;  // m at the middle of a face, before lumps and drifts
    float rim = 0.35f;    // m from an outer edge over which it rounds down
    float lumps = 0.5f;   // 0..1: smooth mounds and hollows
    float lumpScale = 0.6f; // their tiling: mounds per m (0.6: about one every 1.7 m)
    float drifts = 1.0f;  // 0..2: piled up in the lee of what stands upwind, and against it
    Vector2 wind{0, 0};   // m/s, xz: which way the drifts lie (none below ~0.1 m/s)
    Vector2 slope{0, 0};  // the falling snow's drift per m fallen (xz): what stands upwind keeps it off within this
                          // much of its height, as the painted snow's shelter map does; the caps taper away there
    /// The most it can stand anywhere (bounds): lumps and drifts at their highest.
    [[nodiscard]] float maxHeight() const noexcept { return depth * (1.0f + 0.6f * lumps) * (1.0f + 1.6f * drifts); }
};

/// What stands where, for drifts: the highest static surface over each cell of a coarse top-down grid (from the
/// meshes' boxes: walls and crates are what matter, not their detail).
struct DriftField {
    float originX = 0.0f, originZ = 0.0f, cell = 0.5f;
    int nx = 0, nz = 0;
    std::vector<float> top; // nx * nz: the highest top over each cell (-1e9 where nothing); then nx * nz more: the lowest
                            // underside floating 1 m or more over the cell's ground (a roof, an awning; 1e9 where none)
    [[nodiscard]] float at(float x, float z) const noexcept;
    [[nodiscard]] float roofAt(float x, float z) const noexcept;
    [[nodiscard]] bool empty() const noexcept { return top.empty(); }
};
[[nodiscard]] DriftField buildDriftField(const std::vector<BoundingBox>& obstacles, float cell = 0.5f, int maxCells = 1024);

struct SnowChunk {
    std::vector<float> faces;        // 3 corners per face, as vec4s (std430: xyz, w unused)
    std::vector<uint32_t> faceOuter; // per face: bit e: edge e (corner e to e+1) is an outer edge; bit 3 + e: a seam between chunks
    std::vector<int32_t> neighbor;   // per face, per edge: the face across it in this chunk (-1: none, or another chunk's)
    std::vector<float> faceLongest;  // per face: its longest edge
    std::vector<float> outer;        // the outer edges near it (within the rim), 2 ends each as vec4s
    BoundingBox bounds{{0, 0, 0}, {0, 0, 0}}; // of its faces, raised by the most the snow can stand
    [[nodiscard]] size_t faceCount() const noexcept { return faceOuter.size(); }
    /// Grid steps along a face's edges at a vertex spacing (m): about the same spacing on every face, big or small
    /// (a small face gets a couple of steps up close anyway, or its rounded edge meets in a point).
    [[nodiscard]] static int divisionsFor(float longest, float spacing) noexcept;
    /// How the chunk is built at a spacing: per face its first output triangle, its steps L and which edges get a
    /// skirt (outer edges, seams between chunks, and edges whose neighbour has other steps: no T-junction cracks), as
    /// 4 uints (start, L, skirt bits, 0); its slots: L^2 on top, 2 per skirt segment on each of 3 edges (degenerate
    /// where an edge has none).
    struct Layout {
        std::vector<uint32_t> faces;
        size_t triangles = 0;
    };
    [[nodiscard]] Layout layout(float spacing) const;
    [[nodiscard]] size_t triangles(float spacing) const { return layout(spacing).triangles; }
};

struct SnowCapOptions {
    float minUp = 0.55f;         // faces whose normal's y is less hold no snow
    float chunk = 8.0f;          // m: chunks' size
    float maxEdge = 4.0f;        // m: faces split evenly until no edge is longer
    size_t maxTriangles = 20000; // bigger source meshes are skipped (imported detail models: their faces are tiny anyway)
    size_t maxFaces = 200000;    // splitting stops short of making more than this many faces of one mesh
};

[[nodiscard]] std::vector<SnowChunk> prepareSnowChunks(const Mesh& mesh, const Matrix& world, const SnowShape& shape, const SnowCapOptions& options = {});

struct SnowCap {
    std::vector<float> positions, normals; // xyz per vertex, triangles (no index buffer)
    std::vector<unsigned char> colors;     // RGBA per vertex: white, alpha how much it stands (0 where it's tapered away
                                           // under cover: the Snow material dithers it out there, the painted snow shows)
    [[nodiscard]] bool empty() const noexcept { return positions.empty(); }
};
[[nodiscard]] SnowCap buildSnowCap(const SnowChunk& chunk, const SnowChunk::Layout& layout, const SnowShape& shape, const DriftField& drift);

/// The snow's height over a surface point, as both builders compute it: rounded down within the rim of the nearest
/// outer edge (`outer`: vec4 pairs), lumpy, and drifted.
[[nodiscard]] float snowHeight(Vector3 p, const float* outer, size_t outerCount, const SnowShape& shape, const DriftField& drift);
/// Smooth 0..1 noise (trilinear between hashed lattice points), as snowcaps.comp computes it.
[[nodiscard]] float snowValueNoise(Vector3 p) noexcept;

} // namespace eng
