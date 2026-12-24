// The Modeling mode's mesh operations (editor/src/modeling/EditMesh.hpp), headless.
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <map>
#include <set>

#include "modeling/EditMesh.hpp" // raylib.h first: raymath.h after it

#include <raymath.h>

using namespace editor::mesh;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

/// Closed and consistently wound: every edge in exactly two faces, once each way.
bool closed(const EditMesh& m) {
    std::map<std::pair<uint32_t, uint32_t>, int> dir;
    for (const Face& f : m.faces)
        for (size_t i = 0; i < f.size(); ++i) ++dir[{f[i], f[(i + 1) % f.size()]}];
    for (const auto& [e, n] : dir)
        if (n != 1 || !dir.contains({e.second, e.first})) return false;
    return !m.faces.empty();
}

/// Every face of a convex shape faces away from its middle.
bool outward(const EditMesh& m) {
    Vector3 c{};
    for (const Vector3 v : m.verts) c = Vector3Add(c, v);
    c = Vector3Scale(c, 1.0f / static_cast<float>(m.verts.size()));
    for (size_t f = 0; f < m.faces.size(); ++f)
        if (Vector3DotProduct(m.faceNormal(f), Vector3Subtract(m.faceCenter(f), c)) <= 0.0f) return false;
    return true;
}

/// The cube's face whose normal is `n`.
size_t faceFacing(const EditMesh& m, Vector3 n) {
    for (size_t f = 0; f < m.faces.size(); ++f)
        if (Vector3DotProduct(m.faceNormal(f), n) > 0.99f) return f;
    return SIZE_MAX;
}

Selection faceSel(const EditMesh& m, size_t f) {
    Selection s;
    s.resize(m);
    s.faces[f] = 1;
    s.sync(m, Mode::Faces);
    return s;
}

Selection vertSel(const EditMesh& m, std::initializer_list<uint32_t> vs) {
    Selection s;
    s.resize(m);
    for (const uint32_t v : vs) s.verts[v] = 1;
    s.sync(m, Mode::Verts);
    return s;
}

float area(const EditMesh& m, const std::vector<uint32_t>& tris) {
    float a = 0;
    for (size_t i = 0; i + 2 < tris.size(); i += 3)
        a += 0.5f * Vector3Length(Vector3CrossProduct(Vector3Subtract(m.verts[tris[i + 1]], m.verts[tris[i]]), Vector3Subtract(m.verts[tris[i + 2]], m.verts[tris[i]])));
    return a;
}

} // namespace

int main() {
    // ---- primitives
    const EditMesh box = cube();
    check(box.verts.size() == 8 && box.faces.size() == 6 && box.edges().size() == 12 && closed(box) && outward(box), "cube: 8 verts, 6 quads, closed, facing out");
    bool prims = true;
    for (const std::string_view name : primitiveNames())
        if (name != "Plane") prims = prims && primitive(name) && closed(*primitive(name)) && outward(*primitive(name));
    check(prims && primitive("plane") && primitive("plane")->faceNormal(0).y > 0.99f && !primitive("teapot"),
          "cylinder, cone and sphere are closed and face out; the plane faces up");

    // ---- extrude
    {
        EditMesh m = box;
        Selection s = faceSel(m, faceFacing(m, {0, 1, 0}));
        const auto dir = extrude(m, s, Mode::Faces);
        for (const uint32_t v : s.selectedVerts()) m.verts[v].y += 1.0f;
        check(dir && dir->y > 0.99f && m.faces.size() == 10 && m.verts.size() == 12 && closed(m) && s.selectedFaces().size() == 1,
              "extrude the top face: 4 new side quads, still closed, moving up its normal");
        check(m.faceNormal(s.selectedFaces()[0]).y > 0.99f && m.verts[m.faces[s.selectedFaces()[0]][0]].y > 1.4f, "...the moved face still faces up");

        EditMesh p = plane();
        Selection es = vertSel(p, {0, 1});
        extrude(p, es, Mode::Edges);
        check(p.faces.size() == 2 && p.verts.size() == 6 && es.selectedVerts().size() == 2, "extrude an edge of a plane: a new quad");
        bool agree = true;
        for (size_t f = 0; f < p.faces.size(); ++f) agree = agree && p.faceNormal(f).y > 0.99f;
        check(agree, "...facing the same way as the plane");

        EditMesh v = plane();
        Selection vs = vertSel(v, {2});
        extrude(v, vs, Mode::Verts);
        check(v.loose.size() == 1 && v.verts.size() == 5 && vs.selectedVerts() == std::vector<uint32_t>{4}, "extrude a vertex: a new loose edge");
    }

    // ---- inset
    {
        EditMesh m = box;
        Selection s = faceSel(m, faceFacing(m, {0, 1, 0}));
        const auto ring = inset(m, s);
        insetAmount(m, ring, 0.5f);
        const size_t top = s.selectedFaces().at(0);
        float r = 0;
        for (const uint32_t v : m.faces[top]) r = std::max(r, std::fabs(m.verts[v].x));
        check(ring.size() == 4 && m.faces.size() == 10 && closed(m) && std::fabs(r - 0.25f) < 1e-5f, "inset the top face halfway: a ring of 4 quads, closed");
    }

    // ---- delete, fill
    {
        EditMesh m = box;
        Selection s = faceSel(m, faceFacing(m, {0, 1, 0}));
        remove(m, s, Mode::Faces);
        check(m.faces.size() == 5 && m.verts.size() == 8 && !closed(m), "delete the top face: an open box");
        Selection top;
        top.resize(m);
        for (uint32_t v = 0; v < m.verts.size(); ++v) top.verts[v] = m.verts[v].y > 0 ? 1 : 0;
        check(fill(m, top, Mode::Verts) && m.faces.size() == 6 && closed(m) && m.faceNormal(5).y > 0.99f, "fill (F) the hole's 4 vertices: closed again, facing out");

        EditMesh one = box;
        Selection vs = vertSel(one, {0});
        remove(one, vs, Mode::Verts);
        check(one.faces.size() == 3 && one.verts.size() == 7, "delete a corner vertex: its 3 faces go too");

        EditMesh two = box;
        Selection pair = vertSel(two, {0, 6});
        check(fill(two, pair, Mode::Verts) && two.loose.size() == 1, "fill two vertices: an edge");
        Selection again = vertSel(two, {0, 6});
        check(!fill(two, again, Mode::Verts), "...not twice");
    }

    // ---- merge, duplicate
    {
        EditMesh m = box;
        Selection s = faceSel(m, faceFacing(m, {0, 1, 0}));
        merge(m, s, Mode::Faces);
        bool tris = true;
        for (const Face& f : m.faces) tris = tris && (f.size() == 3 || f.size() == 4);
        check(m.verts.size() == 5 && m.faces.size() == 5 && closed(m) && tris, "merge the top face's corners: a pyramid");

        EditMesh d = box;
        Selection ds = faceSel(d, 0);
        duplicate(d, ds, Mode::Faces);
        check(d.faces.size() == 7 && d.verts.size() == 12 && ds.selectedFaces() == std::vector<uint32_t>{6}, "duplicate a face: a separate copy, selected");
    }

    // ---- loop cut
    {
        EditMesh m = box;
        Selection s;
        check(edgeRing(m, edge(0, 3)).size() == 4, "the ring across a vertical edge goes round the 4 sides");
        const auto loop = loopCut(m, s, edge(0, 3));
        bool middle = loop.size() == 4;
        for (const uint32_t v : loop) middle = middle && std::fabs(m.verts[v].y) < 1e-6f;
        check(middle && m.faces.size() == 10 && m.verts.size() == 12 && closed(m) && outward(m), "loop cut: a new loop of 4 round the middle, still closed");

        EditMesh t = cone(5); // triangles and a pentagon
        Selection ts;
        check(loopCut(t, ts, edge(0, 1)).empty(), "no quads across the edge: no cut");
    }

    // ---- normals
    {
        EditMesh m = box;
        std::ranges::reverse(m.faces[1]), std::ranges::reverse(m.faces[4]);
        recalcNormals(m);
        check(closed(m) && outward(m), "Shift+N: mixed-up faces wound again, facing out");
        EditMesh inside = box;
        for (Face& f : inside.faces) std::ranges::reverse(f);
        recalcNormals(inside);
        check(outward(inside), "...an inside-out cube turned right side out");
        EditMesh f = box;
        Selection s = faceSel(f, 0);
        flip(f, s, Mode::Faces);
        check(!outward(f), "Alt+N flips the selected face");
    }

    // ---- select linked
    {
        EditMesh m = box;
        append(m, cube(), {3, 0, 0});
        Selection s = vertSel(m, {9});
        selectLinked(m, s, Mode::Verts);
        check(s.selectedVerts().size() == 8 && s.selectedVerts().front() == 8, "Ctrl+L selects the whole piece, not the other cube");
    }

    // ---- triangulate a concave face
    {
        EditMesh l;
        l.verts = {{0, 0, 0}, {0, 0, 2}, {2, 0, 2}, {2, 0, 1}, {1, 0, 1}, {1, 0, 0}}; // an L, facing up
        l.faces = {{0, 1, 2, 3, 4, 5}};
        const auto tris = triangulate(l, 0);
        check(l.faceNormal(0).y > 0.99f && tris.size() == 12 && std::fabs(area(l, tris) - 3.0f) < 1e-5f, "an L-shaped face makes 4 triangles covering it exactly");
    }

    // ---- files
    {
        EditMesh m = box;
        Selection s = faceSel(m, faceFacing(m, {0, 1, 0}));
        inset(m, s);
        m.loose.push_back(edge(0, 6));
        const auto back = fromObj(toObj(m));
        check(back && back->faces == m.faces && back->loose == m.loose && back->verts.size() == m.verts.size(), "OBJ round trip keeps quads and loose edges");
        const auto plain = fromObj("v 0 0 0\nv 1 0 0\nv 1 0 1\nv 0 0 1\nf 1/1/1 4/2/1 3/3/1 2/4/1\n");
        check(plain && plain->faces.size() == 1 && plain->faces[0].size() == 4, "another tool's OBJ: its polygons");
        check(!fromObj("v 0 0 0\nf 1 2 3\n") && !fromObj("hello"), "a broken OBJ is refused");
        const Triangles t = triangles(box);
        check(t.positions.size() == 36 && t.normals.size() == 36 && t.uvs.size() == 36, "what's drawn: 12 triangles with normals and UVs");
    }

    // ---- from a triangle soup
    {
        const Triangles t = triangles(box); // 36 separate corners
        std::vector<uint32_t> idx(t.positions.size());
        for (uint32_t i = 0; i < idx.size(); ++i) idx[i] = i;
        const EditMesh m = fromTriangles(t.positions, idx);
        bool quads = true;
        for (const Face& f : m.faces) quads = quads && f.size() == 4;
        check(m.verts.size() == 8 && m.faces.size() == 6 && quads && closed(m) && outward(m), "a triangle soup cube comes back as 8 verts and 6 quads");
    }

    { // P: separate the selection, and by loose parts
        EditMesh m = cube();
        Selection sel;
        sel.resize(m);
        sel.faces[0] = 1;
        sel.sync(m, Mode::Faces);
        const EditMesh part = separate(m, sel, Mode::Faces);
        check(part.faces.size() == 1 && part.verts.size() == 4 && m.faces.size() == 5 && m.verts.size() == 8, "separate: the face leaves, its border verts stay in both");
        EditMesh two = cube();
        append(two, cube(), {3, 0, 0});
        const auto parts = looseParts(two);
        check(parts.size() == 1 && two.faces.size() == 6 && parts[0].faces.size() == 6 && two.verts[0].x < 1.0f && parts[0].verts[0].x > 2.0f,
              "loose parts: each piece its own mesh, the first stays");
        EditMesh one = cube();
        check(looseParts(one).empty() && one.faces.size() == 6, "one piece: nothing to separate");
    }

    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
