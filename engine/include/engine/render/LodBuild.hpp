#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

/// LOD chain generation (meshoptimizer) on plain vertex arrays: no raylib, no GPU, unit-testable.
/// The renderer converts raylib meshes to MeshData and back (Lods.hpp).
namespace eng::lod {

/// One mesh in raylib's layout: separate arrays, all per vertex; optional ones empty.
struct MeshData {
    std::vector<float> positions;          // xyz
    std::vector<float> normals;            // xyz
    std::vector<float> texcoords;          // uv
    std::vector<float> texcoords2;         // uv
    std::vector<float> tangents;           // xyzw
    std::vector<unsigned char> colors;     // rgba
    std::vector<uint32_t> indices;         // triangles

    [[nodiscard]] size_t vertexCount() const noexcept { return positions.size() / 3; }
    [[nodiscard]] size_t triangleCount() const noexcept { return indices.size() / 3; }
    [[nodiscard]] bool operator==(const MeshData&) const = default;
};

/// How a chain is built. Each level keeps about `reduction` of the previous one's triangles while its
/// shape stays within `error` (doubling per level: each level is shown at about half the size).
struct Settings {
    int levels = 3;            // below LOD0
    float reduction = 0.5f;    // triangles kept per level
    float error = 0.01f;       // LOD1's allowed deformation, relative to the mesh's size (1%)
    int minTriangles = 256;    // smaller meshes get no LODs (nothing to gain)
    int maxVertices = 65535;   // raylib's 16-bit indices: a level must fit
    [[nodiscard]] bool operator==(const Settings&) const = default;
};

struct Level {
    MeshData mesh;
    float error = 0.0f; // the deformation it actually has, relative to the mesh's size
};

/// Gives non-indexed meshes (raylib's OBJ loader) an index buffer, merging identical vertices.
void ensureIndexed(MeshData& mesh);

/// Reorders triangles and vertices for the GPU's caches (same triangles, faster to draw).
void optimize(MeshData& mesh);

/// LOD1..n of `mesh` (LOD0 itself not included). Stops early when a level would barely be smaller
/// (under 10% fewer triangles) or would break the vertex limit; empty for small meshes.
[[nodiscard]] std::vector<Level> build(const MeshData& mesh, const Settings& settings);

/// A chain as bytes for the on-disk cache, and back (nullopt-like: empty on a bad/old blob).
[[nodiscard]] std::vector<unsigned char> serialize(std::span<const Level> levels);
[[nodiscard]] bool deserialize(std::span<const unsigned char> bytes, std::vector<Level>& out);

/// FNV-1a of bytes, for cache keys (file contents + settings).
[[nodiscard]] uint64_t hashBytes(std::span<const unsigned char> bytes, uint64_t seed = 1469598103934665603ULL) noexcept;

} // namespace eng::lod
