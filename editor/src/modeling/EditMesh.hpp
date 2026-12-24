#pragma once
// The Modeling mode's mesh: polygons (any number of sides) over shared vertices, plus loose edges
// (in no face). Pure data and operations: no GL, no ImGui, so it's tested headless
// (tests/editmesh_test.cpp). Faces wind counter-clockwise seen from outside.
//
// Files: a plain .obj any tool opens (triangles, flat normals, box-projected UVs, what the engine
// draws) that also keeps the real polygons in `#ngon` lines (and loose edges in `#edge`), so editing it
// again gets quads and n-gons back.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <raylib.h>

namespace editor::mesh {

using Face = std::vector<uint32_t>;

struct Edge {
    uint32_t a = 0, b = 0; // a < b
    friend constexpr bool operator==(Edge, Edge) = default;
    friend constexpr auto operator<=>(Edge, Edge) = default;
};
[[nodiscard]] constexpr Edge edge(uint32_t a, uint32_t b) noexcept { return a < b ? Edge{a, b} : Edge{b, a}; }

struct EditMesh {
    std::vector<Vector3> verts;
    std::vector<Face> faces;
    std::vector<Edge> loose; // edges in no face

    /// Every edge once (faces' and loose), sorted.
    [[nodiscard]] std::vector<Edge> edges() const;
    [[nodiscard]] Vector3 faceNormal(size_t f) const; // unit (Newell: fine for non-planar faces too)
    [[nodiscard]] Vector3 faceCenter(size_t f) const;
    /// Old index -> new (kNone: removed), for vertices and faces.
    struct Remap {
        static constexpr uint32_t kNone = UINT32_MAX;
        std::vector<uint32_t> verts, faces;
    };
    /// Drops degenerate faces (repeated vertices, under 3), duplicate loose edges, loose edges a face
    /// has, and unused vertices.
    Remap compact();
    [[nodiscard]] bool empty() const noexcept { return faces.empty() && loose.empty(); }
};

enum class Mode : uint8_t { Verts, Edges, Faces };

/// What's selected. Vertices are what transforms move; in Face mode faces are chosen and their
/// vertices follow; in Vertex/Edge mode a face counts as selected when all its vertices are.
struct Selection {
    std::vector<uint8_t> verts, faces;

    void resize(const EditMesh& m);
    void clear();
    [[nodiscard]] bool vert(uint32_t v) const { return v < verts.size() && verts[v]; }
    [[nodiscard]] bool face(size_t f) const { return f < faces.size() && faces[f]; }
    [[nodiscard]] bool edgeSelected(Edge e) const { return vert(e.a) && vert(e.b); }
    [[nodiscard]] std::vector<uint32_t> selectedVerts() const;
    [[nodiscard]] std::vector<uint32_t> selectedFaces() const;
    [[nodiscard]] std::vector<Edge> selectedEdges(const EditMesh& m) const;
    [[nodiscard]] bool any() const;
    /// Makes the derived half agree with the chosen half for this mode.
    void sync(const EditMesh& m, Mode mode);
    void selectAll(const EditMesh& m, Mode mode);
    /// Follows EditMesh::compact() (sized to the mesh after it).
    void remap(const EditMesh::Remap& r, const EditMesh& m);
};

// ---- building -----------------------------------------------------------------------------------

[[nodiscard]] EditMesh cube(float size = 1.0f);
[[nodiscard]] EditMesh plane(float size = 1.0f);
[[nodiscard]] EditMesh cylinder(int sides = 16, float radius = 0.5f, float height = 1.0f);
[[nodiscard]] EditMesh cone(int sides = 16, float radius = 0.5f, float height = 1.0f);
[[nodiscard]] EditMesh sphere(int rings = 8, int segments = 16, float radius = 0.5f);
/// Shapes by name (the Add menu): Cube, Plane, Cylinder, Cone, Sphere.
[[nodiscard]] std::optional<EditMesh> primitive(std::string_view name);
[[nodiscard]] const std::vector<std::string_view>& primitiveNames();
/// Adds `other`'s geometry (offset) to `m`; returns the first new vertex.
uint32_t append(EditMesh& m, const EditMesh& other, Vector3 offset = {});
/// From a triangle soup (any model): vertices welded by position, coplanar triangle pairs joined
/// into quads.
[[nodiscard]] EditMesh fromTriangles(const std::vector<Vector3>& positions, const std::vector<uint32_t>& indices);

// ---- operations (each keeps `sel` sized and meaningful afterwards) ---------------------------------

/// Extrude (E): Face mode extrudes the selected region (side walls along its border), Edge mode the
/// selected edges into quads, Vertex mode single vertices into new edges. The new geometry is
/// selected and sits where the old was: move it next. Returns the direction to move along (the
/// region's average normal) when there is one.
std::optional<Vector3> extrude(EditMesh& m, Selection& sel, Mode mode);

/// Inset (I), each selected face on its own: an inner copy joined by a ring of quads. Returns, for
/// each new inner vertex, the outer vertex and its face's center; move them with insetAmount().
struct InsetVertex {
    uint32_t inner, outer;
    Vector3 center;
};
std::vector<InsetVertex> inset(EditMesh& m, Selection& sel);
void insetAmount(EditMesh& m, const std::vector<InsetVertex>& ring, float amount); // 0 = none .. 1 = to the center

/// Delete (X): by mode: vertices (and what uses them), edges (and their faces), or faces.
void remove(EditMesh& m, Selection& sel, Mode mode);
/// Fill (F): two selected vertices make an edge, more make a face (an open border's order, else around
/// their middle), facing the same way as its neighbors. False when it can't (under 2, or it exists).
bool fill(EditMesh& m, Selection& sel, Mode mode);
/// Merge (M) the selected vertices into one at their middle.
void merge(EditMesh& m, Selection& sel, Mode mode);
/// Duplicate (Shift+D) what's selected; the copy is selected.
void duplicate(EditMesh& m, Selection& sel, Mode mode);
/// Loop cut (Ctrl+R): the ring of quads across `across` gets a cut through the middle. Returns the new
/// edge loop's vertices (selected), empty when the edge has no quad.
std::vector<uint32_t> loopCut(EditMesh& m, Selection& sel, Edge across);
/// The ring loopCut() would cut, as the edges it crosses (for a preview).
[[nodiscard]] std::vector<Edge> edgeRing(const EditMesh& m, Edge across);
/// Shift+N: every connected piece wound consistently and facing outward.
void recalcNormals(EditMesh& m);
/// The selected faces (and loose edges between selected vertices) taken out of `m` as their own mesh
/// (Blender's P > Selection). Vertices on the border stay in both.
[[nodiscard]] EditMesh separate(EditMesh& m, Selection& sel, Mode mode);
/// The parts of `m` no edge joins, each its own mesh; `m` keeps the first (P > By Loose Parts).
[[nodiscard]] std::vector<EditMesh> looseParts(EditMesh& m);
/// Alt+N: the selected faces turned inside out.
void flip(EditMesh& m, const Selection& sel, Mode mode);
/// Ctrl+L: everything connected to the selection.
void selectLinked(const EditMesh& m, Selection& sel, Mode mode);

// ---- drawing and files ---------------------------------------------------------------------------

/// Triangles of one face (ear clipping: concave faces too), as indices into m.verts.
[[nodiscard]] std::vector<uint32_t> triangulate(const EditMesh& m, size_t f);
/// What the engine draws: per face corner (flat shading) positions, normals and UVs (1 per meter,
/// projected along each face's main axis).
struct Triangles {
    std::vector<Vector3> positions, normals;
    std::vector<Vector2> uvs;
};
[[nodiscard]] Triangles triangles(const EditMesh& m);

[[nodiscard]] std::string toObj(const EditMesh& m);
[[nodiscard]] std::optional<EditMesh> fromObj(std::string_view text);

} // namespace editor::mesh
