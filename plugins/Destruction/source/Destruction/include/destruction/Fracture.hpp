#pragma once
// Pre-fracturing: a closed mesh cut into convex-ish pieces, each one watertight (its cut faces capped), and the
// bonds between pieces that share a face. Pure geometry, no GL: the editor's Fracture mode and the runtime's
// cache both build on it. Deterministic: the same mesh and settings give the same pieces on every machine.
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include <raylib.h>

namespace eng::fracture {

struct Vertex {
    Vector3 p{}, n{};
    Vector2 uv{};
    bool inside = false; // on a cut face (the piece's interior)
};

struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices; // triangles, counter-clockwise from outside
};

/// How the cells are laid out. Each preset is a pattern plus a few numbers.
enum class Pattern : uint8_t {
    Uniform,   // random cells: stone, concrete, ice chunks
    Splinters, // cells stretched along the longest axis: wood
    Radial,    // shards around an impact point, small near it: glass
    Bricks,    // boxes in offset rows: brick, slabs, tiles
};
inline constexpr const char* kPatternNames[] = {"uniform", "splinters", "radial", "bricks"};

struct Settings {
    Pattern pattern = Pattern::Uniform;
    int pieces = 16;        // about this many (cells that miss the mesh make none)
    uint32_t seed = 1;
    float grain = 4.0f;     // Splinters: pieces this many times longer than wide; Bricks: their length / height
    Vector3 origin{};       // Radial: the impact point, in the mesh's space
};

/// A piece: its mesh in the source mesh's space, where it is and how big.
struct Piece {
    MeshData mesh;
    std::vector<Vector3> hull; // its distinct corners (a convex shape for physics)
    Vector3 center{};          // centre of its volume
    Vector3 min{}, max{};
    float volume = 0.0f;
    bool base = false;         // touches the bottom of the whole (anchors to the ground: walls)
};

/// Two pieces glued along a shared face.
struct Bond {
    uint16_t a = 0, b = 0;
    float area = 0.0f;
    Vector3 point{}; // a point on the shared face
};

struct Result {
    std::vector<Piece> pieces;
    std::vector<Bond> bonds;
    Vector3 min{}, max{}; // the whole mesh
};

/// The cells' seed points for these settings (what the editor previews before cutting).
[[nodiscard]] std::vector<Vector3> sites(const MeshData& mesh, const Settings& settings);
/// Cuts `mesh` (closed, welded or not) into pieces.
[[nodiscard]] Result fracture(const MeshData& mesh, const Settings& settings);
/// A model's vertices (through its own transform) as one MeshData.
[[nodiscard]] MeshData fromModel(const Model& model);
/// A piece's mesh as a GPU mesh (its cut faces' vertex colour `inside`, the rest white). Uploads.
[[nodiscard]] Mesh toMesh(const MeshData& mesh, Color inside);
/// The pieces in one mesh, each vertex naming its piece (bone id 0: its index in `pieces`) for the PIECES
/// shader variants. Empty (no vertices) if they don't fit: more than 256 pieces or 65535 vertices.
[[nodiscard]] Mesh toPiecesMesh(std::span<const Piece> pieces, Color inside);

[[nodiscard]] std::string_view patternName(Pattern p);
[[nodiscard]] Pattern patternFrom(std::string_view name);

} // namespace eng::fracture
