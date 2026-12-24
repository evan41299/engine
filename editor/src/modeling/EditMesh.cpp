#include "modeling/EditMesh.hpp"

#include <algorithm>
#include <cctype>
#include <array>
#include <charconv>
#include <cstdio>
#include <cmath>
#include <map>
#include <numeric>
#include <tuple>
#include <unordered_map>

#include <raymath.h>

namespace editor::mesh {

namespace {

constexpr uint32_t kNone = EditMesh::Remap::kNone;

uint32_t at(const Face& f, size_t i) { return f[i % f.size()]; }

/// Directed edges of every face: (from, to) -> faces having it.
std::multimap<std::pair<uint32_t, uint32_t>, size_t> directed(const EditMesh& m) {
    std::multimap<std::pair<uint32_t, uint32_t>, size_t> out;
    for (size_t f = 0; f < m.faces.size(); ++f)
        for (size_t i = 0; i < m.faces[f].size(); ++i) out.emplace(std::pair{at(m.faces[f], i), at(m.faces[f], i + 1)}, f);
    return out;
}

/// Faces using each undirected edge.
std::map<Edge, std::vector<size_t>> edgeFaces(const EditMesh& m) {
    std::map<Edge, std::vector<size_t>> out;
    for (size_t f = 0; f < m.faces.size(); ++f)
        for (size_t i = 0; i < m.faces[f].size(); ++i) out[edge(at(m.faces[f], i), at(m.faces[f], i + 1))].push_back(f);
    return out;
}

uint32_t addVert(EditMesh& m, Vector3 p) {
    m.verts.push_back(p);
    return static_cast<uint32_t>(m.verts.size() - 1);
}

/// A copy of each listed vertex (same place); old -> new.
std::unordered_map<uint32_t, uint32_t> duplicateVerts(EditMesh& m, const std::vector<uint32_t>& vs) {
    std::unordered_map<uint32_t, uint32_t> dup;
    for (const uint32_t v : vs)
        if (!dup.contains(v)) dup[v] = addVert(m, m.verts[v]);
    return dup;
}

bool same(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return std::tolower(x) == std::tolower(y); });
}

/// A plane's two in-plane axes for `n` (unit).
std::pair<Vector3, Vector3> basis(Vector3 n) {
    const Vector3 ref = std::fabs(n.y) < 0.9f ? Vector3{0, 1, 0} : Vector3{1, 0, 0};
    const Vector3 u = Vector3Normalize(Vector3CrossProduct(ref, n));
    return {u, Vector3CrossProduct(n, u)};
}

} // namespace

// ---- EditMesh -----------------------------------------------------------------------------------

std::vector<Edge> EditMesh::edges() const {
    std::vector<Edge> out = loose;
    for (const Face& f : faces)
        for (size_t i = 0; i < f.size(); ++i) out.push_back(edge(at(f, i), at(f, i + 1)));
    std::ranges::sort(out);
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

Vector3 EditMesh::faceNormal(size_t f) const {
    Vector3 n{};
    const Face& face = faces[f];
    for (size_t i = 0; i < face.size(); ++i) {
        const Vector3 a = verts[at(face, i)], b = verts[at(face, i + 1)];
        n.x += (a.y - b.y) * (a.z + b.z), n.y += (a.z - b.z) * (a.x + b.x), n.z += (a.x - b.x) * (a.y + b.y);
    }
    return Vector3Length(n) > 1e-12f ? Vector3Normalize(n) : Vector3{0, 1, 0};
}

Vector3 EditMesh::faceCenter(size_t f) const {
    Vector3 c{};
    for (const uint32_t v : faces[f]) c = Vector3Add(c, verts[v]);
    return Vector3Scale(c, 1.0f / static_cast<float>(std::max<size_t>(faces[f].size(), 1)));
}

EditMesh::Remap EditMesh::compact() {
    Remap r;
    r.faces.assign(faces.size(), kNone);
    std::vector<Face> kept;
    for (size_t f = 0; f < faces.size(); ++f) {
        Face face;
        for (const uint32_t v : faces[f])
            if (face.empty() || face.back() != v) face.push_back(v);
        while (face.size() > 1 && face.front() == face.back()) face.pop_back();
        if (face.size() < 3) continue;
        r.faces[f] = static_cast<uint32_t>(kept.size());
        kept.push_back(std::move(face));
    }
    faces = std::move(kept);
    std::vector<Edge> faceEdges;
    for (const Face& f : faces)
        for (size_t i = 0; i < f.size(); ++i) faceEdges.push_back(edge(at(f, i), at(f, i + 1)));
    std::ranges::sort(faceEdges);
    std::vector<Edge> keptLoose;
    for (const Edge e : loose)
        if (e.a != e.b && !std::ranges::binary_search(faceEdges, e)) keptLoose.push_back(edge(e.a, e.b));
    std::ranges::sort(keptLoose);
    keptLoose.erase(std::unique(keptLoose.begin(), keptLoose.end()), keptLoose.end());
    loose = std::move(keptLoose);

    std::vector<uint8_t> used(verts.size(), 0);
    for (const Face& f : faces)
        for (const uint32_t v : f) used[v] = 1;
    for (const Edge e : loose) used[e.a] = used[e.b] = 1;
    r.verts.assign(verts.size(), kNone);
    std::vector<Vector3> keptVerts;
    for (size_t v = 0; v < verts.size(); ++v)
        if (used[v]) r.verts[v] = static_cast<uint32_t>(keptVerts.size()), keptVerts.push_back(verts[v]);
    verts = std::move(keptVerts);
    for (Face& f : faces)
        for (uint32_t& v : f) v = r.verts[v];
    for (Edge& e : loose) e = edge(r.verts[e.a], r.verts[e.b]);
    return r;
}

// ---- Selection ----------------------------------------------------------------------------------

void Selection::resize(const EditMesh& m) { verts.resize(m.verts.size(), 0), faces.resize(m.faces.size(), 0); }
void Selection::clear() { std::ranges::fill(verts, 0), std::ranges::fill(faces, 0); }

std::vector<uint32_t> Selection::selectedVerts() const {
    std::vector<uint32_t> out;
    for (uint32_t v = 0; v < verts.size(); ++v)
        if (verts[v]) out.push_back(v);
    return out;
}

std::vector<uint32_t> Selection::selectedFaces() const {
    std::vector<uint32_t> out;
    for (uint32_t f = 0; f < faces.size(); ++f)
        if (faces[f]) out.push_back(f);
    return out;
}

std::vector<Edge> Selection::selectedEdges(const EditMesh& m) const {
    std::vector<Edge> out;
    for (const Edge e : m.edges())
        if (edgeSelected(e)) out.push_back(e);
    return out;
}

bool Selection::any() const { return std::ranges::any_of(verts, [](uint8_t s) { return s != 0; }); }

void Selection::sync(const EditMesh& m, Mode mode) {
    resize(m);
    if (mode == Mode::Faces) {
        std::ranges::fill(verts, 0);
        for (size_t f = 0; f < m.faces.size(); ++f)
            if (faces[f])
                for (const uint32_t v : m.faces[f]) verts[v] = 1;
        return;
    }
    for (size_t f = 0; f < m.faces.size(); ++f)
        faces[f] = std::ranges::all_of(m.faces[f], [&](uint32_t v) { return verts[v] != 0; }) ? 1 : 0;
}

void Selection::selectAll(const EditMesh& m, Mode mode) {
    resize(m);
    std::ranges::fill(verts, 1), std::ranges::fill(faces, 1);
    sync(m, mode);
}

void Selection::remap(const EditMesh::Remap& r, const EditMesh& m) {
    std::vector<uint8_t> v(m.verts.size(), 0), f(m.faces.size(), 0);
    for (size_t i = 0; i < r.verts.size() && i < verts.size(); ++i)
        if (r.verts[i] != kNone) v[r.verts[i]] = verts[i];
    for (size_t i = 0; i < r.faces.size() && i < faces.size(); ++i)
        if (r.faces[i] != kNone) f[r.faces[i]] = faces[i];
    verts = std::move(v), faces = std::move(f);
}

// ---- building -----------------------------------------------------------------------------------

EditMesh cube(float size) {
    const float h = size * 0.5f;
    EditMesh m;
    for (int i = 0; i < 8; ++i) m.verts.push_back({(i & 1) ^ ((i >> 1) & 1) ? h : -h, (i & 2) ? h : -h, (i & 4) ? h : -h});
    // v0 (-,-,-) v1 (+,-,-) v2 (+,+,-) v3 (-,+,-), then the same at +z
    m.faces = {{0, 3, 2, 1}, {4, 5, 6, 7}, {0, 4, 7, 3}, {1, 2, 6, 5}, {0, 1, 5, 4}, {3, 7, 6, 2}};
    return m;
}

EditMesh plane(float size) {
    const float h = size * 0.5f;
    EditMesh m;
    m.verts = {{-h, 0, -h}, {-h, 0, h}, {h, 0, h}, {h, 0, -h}};
    m.faces = {{0, 1, 2, 3}};
    return m;
}

namespace {

/// A ring of `n` points at height y; returns the first index.
uint32_t ring(EditMesh& m, int n, float radius, float y) {
    const auto first = static_cast<uint32_t>(m.verts.size());
    for (int i = 0; i < n; ++i) {
        const float a = 2.0f * PI * static_cast<float>(i) / static_cast<float>(n);
        m.verts.push_back({radius * std::cos(a), y, radius * std::sin(a)});
    }
    return first;
}

} // namespace

EditMesh cylinder(int sides, float radius, float height) {
    sides = std::max(sides, 3);
    EditMesh m;
    const uint32_t b = ring(m, sides, radius, -height * 0.5f), t = ring(m, sides, radius, height * 0.5f);
    const auto n = static_cast<uint32_t>(sides);
    Face bottom, top;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t j = (i + 1) % n;
        m.faces.push_back({b + i, t + i, t + j, b + j});
        bottom.push_back(b + i), top.push_back(t + n - 1 - i);
    }
    m.faces.push_back(bottom), m.faces.push_back(top);
    return m;
}

EditMesh cone(int sides, float radius, float height) {
    sides = std::max(sides, 3);
    EditMesh m;
    const uint32_t b = ring(m, sides, radius, -height * 0.5f), apex = addVert(m, {0, height * 0.5f, 0});
    const auto n = static_cast<uint32_t>(sides);
    Face bottom;
    for (uint32_t i = 0; i < n; ++i) m.faces.push_back({b + i, apex, b + (i + 1) % n}), bottom.push_back(b + i);
    m.faces.push_back(bottom);
    return m;
}

EditMesh sphere(int rings, int segments, float radius) {
    rings = std::max(rings, 3), segments = std::max(segments, 3);
    EditMesh m;
    const uint32_t top = addVert(m, {0, radius, 0});
    std::vector<uint32_t> first;
    for (int k = 1; k < rings; ++k) {
        const float phi = PI * static_cast<float>(k) / static_cast<float>(rings);
        first.push_back(ring(m, segments, radius * std::sin(phi), radius * std::cos(phi)));
    }
    const uint32_t bottom = addVert(m, {0, -radius, 0});
    const auto n = static_cast<uint32_t>(segments);
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t j = (i + 1) % n;
        m.faces.push_back({first.front() + i, top, first.front() + j});
        for (size_t k = 0; k + 1 < first.size(); ++k) {
            const uint32_t t = first[k], b = first[k + 1];
            m.faces.push_back({b + i, t + i, t + j, b + j});
        }
        m.faces.push_back({bottom, first.back() + i, first.back() + j});
    }
    return m;
}

const std::vector<std::string_view>& primitiveNames() {
    static const std::vector<std::string_view> names{"Cube", "Plane", "Cylinder", "Cone", "Sphere"};
    return names;
}

std::optional<EditMesh> primitive(std::string_view name) {
    if (same(name, "Cube")) return cube();
    if (same(name, "Plane")) return plane();
    if (same(name, "Cylinder")) return cylinder();
    if (same(name, "Cone")) return cone();
    if (same(name, "Sphere")) return sphere();
    return std::nullopt;
}

uint32_t append(EditMesh& m, const EditMesh& other, Vector3 offset) {
    const auto base = static_cast<uint32_t>(m.verts.size());
    for (const Vector3 v : other.verts) m.verts.push_back(Vector3Add(v, offset));
    for (Face f : other.faces) {
        for (uint32_t& v : f) v += base;
        m.faces.push_back(std::move(f));
    }
    for (const Edge e : other.loose) m.loose.push_back({e.a + base, e.b + base});
    return base;
}

EditMesh fromTriangles(const std::vector<Vector3>& positions, const std::vector<uint32_t>& indices) {
    EditMesh m;
    std::map<std::tuple<int64_t, int64_t, int64_t>, uint32_t> weld;
    std::vector<uint32_t> id(positions.size());
    for (size_t i = 0; i < positions.size(); ++i) {
        const Vector3 p = positions[i];
        const auto key = std::tuple{std::llround(p.x * 1e4), std::llround(p.y * 1e4), std::llround(p.z * 1e4)};
        const auto [it, fresh] = weld.try_emplace(key, static_cast<uint32_t>(m.verts.size()));
        if (fresh) m.verts.push_back(p);
        id[i] = it->second;
    }
    std::vector<std::array<uint32_t, 3>> tris;
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        const std::array t{id[indices[i]], id[indices[i + 1]], id[indices[i + 2]]};
        if (t[0] != t[1] && t[1] != t[2] && t[0] != t[2]) tris.push_back(t);
    }
    const auto normal = [&](const std::array<uint32_t, 3>& t) {
        return Vector3Normalize(Vector3CrossProduct(Vector3Subtract(m.verts[t[1]], m.verts[t[0]]), Vector3Subtract(m.verts[t[2]], m.verts[t[0]])));
    };
    std::map<std::pair<uint32_t, uint32_t>, size_t> byEdge; // directed
    for (size_t t = 0; t < tris.size(); ++t)
        for (int i = 0; i < 3; ++i) byEdge[{tris[t][i], tris[t][(i + 1) % 3]}] = t;
    std::vector<uint8_t> done(tris.size(), 0);
    for (size_t t = 0; t < tris.size(); ++t) {
        if (done[t]) continue;
        done[t] = 1;
        bool joined = false;
        for (int i = 0; i < 3 && !joined; ++i) {
            const uint32_t x = tris[t][i], p = tris[t][(i + 1) % 3], q = tris[t][(i + 2) % 3]; // shared edge p -> q
            const auto it = byEdge.find({q, p});
            if (it == byEdge.end() || done[it->second]) continue;
            const auto& u = tris[it->second];
            const uint32_t y = u[0] != q && u[0] != p ? u[0] : u[1] != q && u[1] != p ? u[1] : u[2];
            const Vector3 n = normal(tris[t]);
            if (Vector3DotProduct(n, normal(u)) < 0.9999f) continue;
            const Face quad{x, p, y, q};
            bool convex = true;
            for (size_t k = 0; k < 4 && convex; ++k) {
                const Vector3 a = m.verts[at(quad, k)], b = m.verts[at(quad, k + 1)], c = m.verts[at(quad, k + 2)];
                convex = Vector3DotProduct(Vector3CrossProduct(Vector3Subtract(b, a), Vector3Subtract(c, b)), n) > 1e-9f;
            }
            if (!convex) continue;
            done[it->second] = 1;
            m.faces.push_back(quad);
            joined = true;
        }
        if (!joined) m.faces.push_back({tris[t][0], tris[t][1], tris[t][2]});
    }
    m.compact();
    return m;
}

// ---- operations ---------------------------------------------------------------------------------

namespace {

std::optional<Vector3> extrudeEdges(EditMesh& m, Selection& sel, const std::vector<Edge>& edges) {
    std::vector<uint32_t> vs;
    for (const Edge e : edges) vs.push_back(e.a), vs.push_back(e.b);
    const auto dup = duplicateVerts(m, vs);
    const auto dir = directed(m);
    for (const Edge e : edges) {
        const uint32_t a = e.a, b = e.b;
        if (dir.contains({a, b})) m.faces.push_back({b, a, dup.at(a), dup.at(b)});
        else m.faces.push_back({a, b, dup.at(b), dup.at(a)});
    }
    sel.resize(m);
    sel.clear();
    for (const auto& [from, to] : dup) sel.verts[to] = 1;
    sel.sync(m, Mode::Verts);
    return std::nullopt;
}

} // namespace

std::optional<Vector3> extrude(EditMesh& m, Selection& sel, Mode mode) {
    sel.sync(m, mode);
    const std::vector<uint32_t> faces = mode == Mode::Faces ? sel.selectedFaces() : std::vector<uint32_t>{};
    if (faces.empty()) {
        const std::vector<Edge> edges = sel.selectedEdges(m);
        if (!edges.empty()) return extrudeEdges(m, sel, edges);
        const std::vector<uint32_t> vs = sel.selectedVerts();
        if (vs.empty()) return std::nullopt;
        sel.clear();
        for (const uint32_t v : vs) {
            const uint32_t n = addVert(m, m.verts[v]);
            m.loose.push_back(edge(v, n));
        }
        sel.resize(m);
        for (uint32_t v = static_cast<uint32_t>(m.verts.size() - vs.size()); v < m.verts.size(); ++v) sel.verts[v] = 1;
        return std::nullopt;
    }
    // The region's border: edges only one selected face has, in that face's direction.
    std::map<Edge, int> uses;
    std::vector<uint32_t> regionVerts;
    Vector3 normal{};
    for (const uint32_t f : faces) {
        normal = Vector3Add(normal, m.faceNormal(f));
        for (size_t i = 0; i < m.faces[f].size(); ++i) ++uses[edge(at(m.faces[f], i), at(m.faces[f], i + 1))], regionVerts.push_back(m.faces[f][i]);
    }
    std::vector<std::pair<uint32_t, uint32_t>> border;
    for (const uint32_t f : faces)
        for (size_t i = 0; i < m.faces[f].size(); ++i)
            if (const uint32_t a = at(m.faces[f], i), b = at(m.faces[f], i + 1); uses[edge(a, b)] == 1) border.emplace_back(a, b);
    const auto dup = duplicateVerts(m, regionVerts);
    for (const auto& [a, b] : border) m.faces.push_back({a, b, dup.at(b), dup.at(a)});
    for (const uint32_t f : faces)
        for (uint32_t& v : m.faces[f]) v = dup.at(v);
    const EditMesh::Remap r = m.compact(); // the region's inner vertices are left unused
    sel.remap(r, m);
    sel.sync(m, Mode::Faces);
    return Vector3Length(normal) > 1e-4f ? std::optional{Vector3Normalize(normal)} : std::nullopt;
}

std::vector<InsetVertex> inset(EditMesh& m, Selection& sel) {
    sel.sync(m, Mode::Faces);
    std::vector<InsetVertex> out;
    for (const uint32_t f : sel.selectedFaces()) {
        const Face outer = m.faces[f];
        const Vector3 c = m.faceCenter(f);
        Face inner;
        for (const uint32_t v : outer) {
            inner.push_back(addVert(m, m.verts[v]));
            out.push_back({inner.back(), v, c});
        }
        for (size_t i = 0; i < outer.size(); ++i) m.faces.push_back({at(outer, i), at(outer, i + 1), at(inner, i + 1), at(inner, i)});
        m.faces[f] = inner;
    }
    sel.resize(m);
    sel.sync(m, Mode::Faces);
    return out;
}

void insetAmount(EditMesh& m, const std::vector<InsetVertex>& ring, float amount) {
    for (const InsetVertex& v : ring) m.verts[v.inner] = Vector3Lerp(m.verts[v.outer], v.center, std::clamp(amount, 0.0f, 0.999f));
}

void remove(EditMesh& m, Selection& sel, Mode mode) {
    sel.sync(m, mode);
    if (mode == Mode::Faces) {
        for (const uint32_t f : sel.selectedFaces()) m.faces[f].clear();
    } else if (mode == Mode::Edges) {
        for (Face& f : m.faces)
            for (size_t i = 0; i < f.size(); ++i)
                if (sel.edgeSelected(edge(at(f, i), at(f, i + 1)))) {
                    f.clear();
                    break;
                }
        std::erase_if(m.loose, [&](Edge e) { return sel.edgeSelected(e); });
    } else {
        for (Face& f : m.faces)
            if (std::ranges::any_of(f, [&](uint32_t v) { return sel.vert(v); })) f.clear();
        std::erase_if(m.loose, [&](Edge e) { return sel.vert(e.a) || sel.vert(e.b); });
    }
    m.compact();
    sel = {};
    sel.resize(m);
}

bool fill(EditMesh& m, Selection& sel, Mode mode) {
    sel.sync(m, mode);
    std::vector<uint32_t> vs = sel.selectedVerts();
    if (vs.size() < 2) return false;
    if (vs.size() == 2) {
        const Edge e = edge(vs[0], vs[1]);
        if (std::ranges::binary_search(m.edges(), e)) return false;
        m.loose.push_back(e);
        return true;
    }
    // An open border (or a chain of loose edges) through exactly these vertices: its order.
    const auto ef = edgeFaces(m);
    std::map<uint32_t, std::vector<uint32_t>> next;
    const auto chosen = [&](uint32_t v) { return sel.vert(v); };
    for (const auto& [e, fs] : ef)
        if (fs.size() == 1 && chosen(e.a) && chosen(e.b)) next[e.a].push_back(e.b), next[e.b].push_back(e.a);
    for (const Edge e : m.loose)
        if (chosen(e.a) && chosen(e.b)) next[e.a].push_back(e.b), next[e.b].push_back(e.a);
    Face face;
    if (next.size() == vs.size() && std::ranges::all_of(next, [](const auto& kv) { return kv.second.size() == 2; })) {
        uint32_t prev = UINT32_MAX, cur = vs.front();
        do {
            face.push_back(cur);
            const auto& n = next[cur];
            const uint32_t to = n[0] != prev ? n[0] : n[1];
            prev = cur, cur = to;
        } while (cur != vs.front() && face.size() <= vs.size());
        if (face.size() != vs.size()) face.clear();
    }
    if (face.empty()) { // around their middle, in their best-fit plane
        Vector3 c{};
        for (const uint32_t v : vs) c = Vector3Add(c, m.verts[v]);
        c = Vector3Scale(c, 1.0f / static_cast<float>(vs.size()));
        Vector3 d1{}, d2{};
        for (const uint32_t v : vs)
            if (const Vector3 d = Vector3Subtract(m.verts[v], c); Vector3LengthSqr(d) > Vector3LengthSqr(d1)) d1 = d;
        float best = 0.0f;
        for (const uint32_t v : vs)
            if (const float s = Vector3LengthSqr(Vector3CrossProduct(d1, Vector3Subtract(m.verts[v], c))); s > best) best = s, d2 = Vector3Subtract(m.verts[v], c);
        if (best < 1e-12f) return false; // all in a line
        const Vector3 n = Vector3Normalize(Vector3CrossProduct(d1, d2)), u = Vector3Normalize(d1), w = Vector3CrossProduct(n, u);
        std::ranges::sort(vs, {}, [&](uint32_t v) {
            const Vector3 d = Vector3Subtract(m.verts[v], c);
            return std::atan2(Vector3DotProduct(d, w), Vector3DotProduct(d, u));
        });
        face = vs;
    }
    std::vector<uint32_t> key = face;
    std::ranges::sort(key);
    for (const Face& f : m.faces) {
        std::vector<uint32_t> k = f;
        std::ranges::sort(k);
        if (k == key) return false;
    }
    // Face the same way as its neighbors: a shared edge runs the other way in a neighbor.
    const auto dir = directed(m);
    for (size_t i = 0; i < face.size(); ++i)
        if (dir.contains({at(face, i), at(face, i + 1)})) {
            std::ranges::reverse(face);
            break;
        }
    m.faces.push_back(face);
    const EditMesh::Remap r = m.compact();
    sel.remap(r, m);
    sel.faces.back() = 1;
    sel.sync(m, mode == Mode::Faces ? Mode::Faces : Mode::Verts);
    return true;
}

void merge(EditMesh& m, Selection& sel, Mode mode) {
    sel.sync(m, mode);
    const std::vector<uint32_t> vs = sel.selectedVerts();
    if (vs.size() < 2) return;
    Vector3 c{};
    for (const uint32_t v : vs) c = Vector3Add(c, m.verts[v]);
    const uint32_t keep = vs.front();
    m.verts[keep] = Vector3Scale(c, 1.0f / static_cast<float>(vs.size()));
    const auto to = [&](uint32_t v) { return sel.vert(v) ? keep : v; };
    for (Face& f : m.faces)
        for (uint32_t& v : f) v = to(v);
    for (Edge& e : m.loose) e = edge(to(e.a), to(e.b));
    const EditMesh::Remap r = m.compact();
    sel = {};
    sel.resize(m);
    if (r.verts[keep] != kNone) sel.verts[r.verts[keep]] = 1;
    sel.sync(m, Mode::Verts);
}

void duplicate(EditMesh& m, Selection& sel, Mode mode) {
    sel.sync(m, mode);
    const std::vector<uint32_t> faces = sel.selectedFaces();
    std::vector<Edge> edges;
    if (mode != Mode::Faces) {
        std::vector<Edge> faceEdges;
        for (const uint32_t f : faces)
            for (size_t i = 0; i < m.faces[f].size(); ++i) faceEdges.push_back(edge(at(m.faces[f], i), at(m.faces[f], i + 1)));
        std::ranges::sort(faceEdges);
        for (const Edge e : sel.selectedEdges(m))
            if (!std::ranges::binary_search(faceEdges, e)) edges.push_back(e);
    }
    std::vector<uint32_t> vs;
    if (mode == Mode::Faces) {
        for (const uint32_t f : faces) vs.insert(vs.end(), m.faces[f].begin(), m.faces[f].end());
    } else {
        vs = sel.selectedVerts();
    }
    if (vs.empty()) return;
    const auto dup = duplicateVerts(m, vs);
    const size_t firstFace = m.faces.size();
    for (const uint32_t f : faces) {
        Face copy = m.faces[f];
        for (uint32_t& v : copy) v = dup.at(v);
        m.faces.push_back(std::move(copy));
    }
    for (const Edge e : edges) m.loose.push_back(edge(dup.at(e.a), dup.at(e.b)));
    sel = {};
    sel.resize(m);
    for (const auto& [from, to] : dup) sel.verts[to] = 1;
    for (size_t f = firstFace; f < m.faces.size(); ++f) sel.faces[f] = 1;
    sel.sync(m, mode == Mode::Faces ? Mode::Faces : Mode::Verts);
}

namespace {

struct RingStep {
    size_t face;
    size_t entry; // the face's corner where the ring enters: edge (entry, entry+1); it leaves at (entry+2, entry+3)
};

std::vector<RingStep> ringSteps(const EditMesh& m, Edge across) {
    const auto ef = edgeFaces(m);
    std::vector<RingStep> steps;
    std::vector<uint8_t> seen(m.faces.size(), 0);
    const auto it0 = ef.find(across);
    if (it0 == ef.end()) return steps;
    for (const size_t start : it0->second) { // both ways from the edge
        Edge e = across;
        size_t f = start;
        while (!seen[f] && m.faces[f].size() == 4) {
            const Face& q = m.faces[f];
            size_t entry = 0;
            while (entry < 4 && edge(q[entry], q[(entry + 1) % 4]) != e) ++entry;
            if (entry == 4) break;
            seen[f] = 1;
            steps.push_back({f, entry});
            e = edge(q[(entry + 2) % 4], q[(entry + 3) % 4]);
            const auto& next = ef.at(e);
            const auto other = std::ranges::find_if(next, [&](size_t g) { return g != f; });
            if (other == next.end()) break;
            f = *other;
        }
    }
    return steps;
}

} // namespace

std::vector<Edge> edgeRing(const EditMesh& m, Edge across) {
    std::vector<Edge> out;
    for (const RingStep& s : ringSteps(m, across)) {
        const Face& q = m.faces[s.face];
        out.push_back(edge(q[s.entry], q[(s.entry + 1) % 4]));
        out.push_back(edge(q[(s.entry + 2) % 4], q[(s.entry + 3) % 4]));
    }
    std::ranges::sort(out);
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<uint32_t> loopCut(EditMesh& m, Selection& sel, Edge across) {
    const std::vector<RingStep> steps = ringSteps(m, across);
    if (steps.empty()) return {};
    std::map<Edge, uint32_t> mid;
    const auto midpoint = [&](uint32_t a, uint32_t b) {
        const auto [it, fresh] = mid.try_emplace(edge(a, b), 0u);
        if (fresh) it->second = addVert(m, Vector3Lerp(m.verts[a], m.verts[b], 0.5f));
        return it->second;
    };
    std::vector<uint8_t> inRing(m.faces.size(), 0);
    for (const RingStep& s : steps) {
        inRing[s.face] = 1;
        const Face q = m.faces[s.face];
        const uint32_t a = q[s.entry], b = q[(s.entry + 1) % 4], c = q[(s.entry + 2) % 4], d = q[(s.entry + 3) % 4];
        const uint32_t m1 = midpoint(a, b), m2 = midpoint(c, d);
        m.faces[s.face] = {a, m1, m2, d};
        m.faces.push_back({m1, b, c, m2});
        inRing.push_back(1);
    }
    // Faces where the ring stops (not quads) get the new vertex in their split edge.
    for (size_t f = 0; f < m.faces.size(); ++f) {
        if (inRing[f]) continue;
        Face& face = m.faces[f];
        for (size_t i = 0; i < face.size(); ++i)
            if (const auto it = mid.find(edge(at(face, i), at(face, i + 1))); it != mid.end()) {
                face.insert(face.begin() + static_cast<std::ptrdiff_t>(i + 1), it->second);
                ++i;
            }
    }
    std::vector<Edge> loose;
    for (const Edge e : m.loose)
        if (const auto it = mid.find(e); it != mid.end()) loose.push_back(edge(e.a, it->second)), loose.push_back(edge(it->second, e.b));
        else loose.push_back(e);
    m.loose = std::move(loose);
    sel = {};
    sel.resize(m);
    std::vector<uint32_t> out;
    for (const auto& [e, v] : mid) sel.verts[v] = 1, out.push_back(v);
    sel.sync(m, Mode::Verts);
    return out;
}

void recalcNormals(EditMesh& m) {
    const auto ef = edgeFaces(m);
    std::vector<uint8_t> seen(m.faces.size(), 0);
    const auto has = [&](size_t f, uint32_t a, uint32_t b) {
        const Face& face = m.faces[f];
        for (size_t i = 0; i < face.size(); ++i)
            if (at(face, i) == a && at(face, i + 1) == b) return true;
        return false;
    };
    for (size_t start = 0; start < m.faces.size(); ++start) {
        if (seen[start]) continue;
        std::vector<size_t> piece{start}, todo{start};
        seen[start] = 1;
        while (!todo.empty()) {
            const size_t f = todo.back();
            todo.pop_back();
            const Face face = m.faces[f];
            for (size_t i = 0; i < face.size(); ++i) {
                const uint32_t a = at(face, i), b = at(face, i + 1);
                for (const size_t g : ef.at(edge(a, b))) {
                    if (seen[g]) continue;
                    if (has(g, a, b)) std::ranges::reverse(m.faces[g]); // same direction: wound the other way
                    seen[g] = 1;
                    piece.push_back(g), todo.push_back(g);
                }
            }
        }
        // Outward: the piece's signed volume around its middle is positive.
        Vector3 c{};
        size_t n = 0;
        for (const size_t f : piece)
            for (const uint32_t v : m.faces[f]) c = Vector3Add(c, m.verts[v]), ++n;
        c = Vector3Scale(c, 1.0f / static_cast<float>(std::max<size_t>(n, 1)));
        float volume = 0.0f;
        for (const size_t f : piece) {
            const Face& face = m.faces[f];
            const Vector3 p0 = Vector3Subtract(m.verts[face[0]], c);
            for (size_t i = 1; i + 1 < face.size(); ++i)
                volume += Vector3DotProduct(p0, Vector3CrossProduct(Vector3Subtract(m.verts[face[i]], c), Vector3Subtract(m.verts[face[i + 1]], c)));
        }
        if (volume < 0.0f)
            for (const size_t f : piece) std::ranges::reverse(m.faces[f]);
    }
}

void flip(EditMesh& m, const Selection& sel, Mode mode) {
    Selection s = sel;
    s.sync(m, mode);
    for (const uint32_t f : s.selectedFaces()) std::ranges::reverse(m.faces[f]);
}

EditMesh separate(EditMesh& m, Selection& sel, Mode mode) {
    sel.sync(m, mode);
    EditMesh out;
    std::vector<uint32_t> to(m.verts.size(), EditMesh::Remap::kNone);
    const auto map = [&](uint32_t v) {
        if (to[v] == EditMesh::Remap::kNone) to[v] = static_cast<uint32_t>(out.verts.size()), out.verts.push_back(m.verts[v]);
        return to[v];
    };
    for (size_t f = 0; f < m.faces.size(); ++f) {
        if (!sel.face(f) || m.faces[f].empty()) continue;
        Face face;
        for (const uint32_t v : m.faces[f]) face.push_back(map(v));
        out.faces.push_back(std::move(face));
        m.faces[f].clear();
    }
    std::erase_if(m.loose, [&](Edge e) {
        if (!sel.edgeSelected(e)) return false;
        out.loose.push_back(edge(map(e.a), map(e.b)));
        return true;
    });
    m.compact(); // vertices only the separated faces used go
    sel = {};
    sel.resize(m);
    return out;
}

std::vector<EditMesh> looseParts(EditMesh& m) {
    std::vector<EditMesh> parts;
    for (;;) {
        Selection sel;
        sel.resize(m);
        const auto first = std::ranges::find_if(m.faces, [](const Face& f) { return !f.empty(); });
        if (first == m.faces.end()) break;
        sel.faces[static_cast<size_t>(first - m.faces.begin())] = 1;
        sel.sync(m, Mode::Faces);
        selectLinked(m, sel, Mode::Faces);
        if (std::ranges::all_of(sel.faces, [](uint8_t x) { return x != 0; })) break; // all one piece: what's left stays
        parts.push_back(separate(m, sel, Mode::Faces));
    }
    // `m` kept the last part; the first part found goes back into it instead (so it stays the original).
    if (!parts.empty()) std::swap(m, parts.front());
    return parts;
}

void selectLinked(const EditMesh& m, Selection& sel, Mode mode) {
    sel.sync(m, mode);
    std::vector<uint32_t> root(m.verts.size());
    std::iota(root.begin(), root.end(), 0u);
    const auto find = [&](uint32_t v) {
        while (root[v] != v) v = root[v] = root[root[v]];
        return v;
    };
    for (const Edge e : m.edges()) root[find(e.a)] = find(e.b);
    std::vector<uint8_t> chosen(m.verts.size(), 0);
    for (const uint32_t v : sel.selectedVerts()) chosen[find(v)] = 1;
    for (uint32_t v = 0; v < m.verts.size(); ++v) sel.verts[v] = chosen[find(v)];
    for (size_t f = 0; f < m.faces.size(); ++f) sel.faces[f] = !m.faces[f].empty() && sel.verts[m.faces[f][0]];
    sel.sync(m, mode);
}

// ---- drawing and files ---------------------------------------------------------------------------

std::vector<uint32_t> triangulate(const EditMesh& m, size_t f) {
    const Face& face = m.faces[f];
    if (face.size() == 3) return face;
    const Vector3 n = m.faceNormal(f);
    const auto [u, w] = basis(n);
    std::vector<Vector2> p;
    for (const uint32_t v : face) p.push_back({Vector3DotProduct(m.verts[v], u), Vector3DotProduct(m.verts[v], w)});
    const auto cross = [](Vector2 a, Vector2 b, Vector2 c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); };
    const auto inside = [&](Vector2 x, Vector2 a, Vector2 b, Vector2 c) { return cross(a, b, x) >= 0 && cross(b, c, x) >= 0 && cross(c, a, x) >= 0; };
    std::vector<size_t> idx(face.size());
    std::iota(idx.begin(), idx.end(), size_t{0});
    std::vector<uint32_t> out;
    while (idx.size() > 3) {
        bool clipped = false;
        for (size_t k = 0; k < idx.size() && !clipped; ++k) {
            const size_t a = idx[(k + idx.size() - 1) % idx.size()], b = idx[k], c = idx[(k + 1) % idx.size()];
            if (cross(p[a], p[b], p[c]) <= 1e-12f) continue; // reflex (or flat): not an ear
            bool empty = true;
            for (const size_t o : idx)
                if (o != a && o != b && o != c && inside(p[o], p[a], p[b], p[c])) {
                    empty = false;
                    break;
                }
            if (!empty) continue;
            out.insert(out.end(), {face[a], face[b], face[c]});
            idx.erase(idx.begin() + static_cast<std::ptrdiff_t>(k));
            clipped = true;
        }
        if (!clipped) break; // degenerate: fan the rest
    }
    for (size_t k = 1; k + 1 < idx.size(); ++k) out.insert(out.end(), {face[idx[0]], face[idx[k]], face[idx[k + 1]]});
    return out;
}

Triangles triangles(const EditMesh& m) {
    Triangles t;
    for (size_t f = 0; f < m.faces.size(); ++f) {
        const Vector3 n = m.faceNormal(f);
        const float ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
        for (const uint32_t v : triangulate(m, f)) {
            const Vector3 p = m.verts[v];
            t.positions.push_back(p), t.normals.push_back(n);
            t.uvs.push_back(ax >= ay && ax >= az ? Vector2{p.z, p.y} : ay >= az ? Vector2{p.x, p.z} : Vector2{p.x, p.y});
        }
    }
    return t;
}

std::string toObj(const EditMesh& m) {
    std::string out = "# Made in the engine's Modeling mode. The f lines are triangles (what's drawn);\n"
                      "# #ngon and #edge keep the polygons and loose edges for editing it again.\n";
    char buf[128];
    for (const Vector3 v : m.verts) out.append(buf, static_cast<size_t>(std::snprintf(buf, sizeof buf, "v %.6g %.6g %.6g\n", v.x, v.y, v.z)));
    const Triangles t = triangles(m);
    for (const Vector2 uv : t.uvs) out.append(buf, static_cast<size_t>(std::snprintf(buf, sizeof buf, "vt %.6g %.6g\n", uv.x, uv.y)));
    for (size_t f = 0; f < m.faces.size(); ++f) {
        const Vector3 n = m.faceNormal(f);
        out.append(buf, static_cast<size_t>(std::snprintf(buf, sizeof buf, "vn %.6g %.6g %.6g\n", n.x, n.y, n.z)));
    }
    size_t corner = 0;
    for (size_t f = 0; f < m.faces.size(); ++f) {
        const std::vector<uint32_t> tri = triangulate(m, f);
        for (size_t i = 0; i < tri.size(); i += 3) {
            out += "f";
            for (size_t k = 0; k < 3; ++k, ++corner)
                out.append(buf, static_cast<size_t>(std::snprintf(buf, sizeof buf, " %u/%zu/%zu", tri[i + k] + 1, corner + 1, f + 1)));
            out += "\n";
        }
    }
    for (const Face& f : m.faces) {
        out += "#ngon";
        for (const uint32_t v : f) out += " " + std::to_string(v + 1);
        out += "\n";
    }
    for (const Edge e : m.loose) out += "#edge " + std::to_string(e.a + 1) + " " + std::to_string(e.b + 1) + "\n";
    return out;
}

std::optional<EditMesh> fromObj(std::string_view text) {
    EditMesh m;
    std::vector<Face> ngons, fs;
    std::vector<Edge> edges;
    const auto number = [](std::string_view& s, auto& out) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
        const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
        if (ec != std::errc{}) return false;
        s.remove_prefix(static_cast<size_t>(ptr - s.data()));
        return true;
    };
    const auto indices = [&](std::string_view s) {
        std::vector<uint32_t> out;
        long long i = 0;
        while (number(s, i)) {
            const long long v = i < 0 ? static_cast<long long>(m.verts.size()) + i : i - 1; // negative: from the end
            if (v < 0) return std::vector<uint32_t>{};
            out.push_back(static_cast<uint32_t>(v));
            while (!s.empty() && s.front() != ' ' && s.front() != '\t') s.remove_prefix(1); // skip /vt/vn
        }
        return out;
    };
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.starts_with("v ")) {
            line.remove_prefix(2);
            Vector3 v{};
            if (number(line, v.x) && number(line, v.y) && number(line, v.z)) m.verts.push_back(v);
        } else if (line.starts_with("f ")) {
            if (auto f = indices(line.substr(2)); f.size() >= 3) fs.push_back(std::move(f));
        } else if (line.starts_with("#ngon ")) {
            if (auto f = indices(line.substr(6)); f.size() >= 3) ngons.push_back(std::move(f));
        } else if (line.starts_with("#edge ") || line.starts_with("l ")) {
            const auto e = indices(line.substr(line.front() == '#' ? 6 : 2));
            for (size_t i = 0; i + 1 < e.size(); ++i) edges.push_back(edge(e[i], e[i + 1]));
        }
    }
    m.faces = ngons.empty() ? std::move(fs) : std::move(ngons);
    m.loose = std::move(edges);
    for (const Face& f : m.faces)
        for (const uint32_t v : f)
            if (v >= m.verts.size()) return std::nullopt;
    for (const Edge e : m.loose)
        if (e.b >= m.verts.size()) return std::nullopt;
    if (m.verts.empty()) return std::nullopt;
    m.compact();
    return m;
}

} // namespace editor::mesh
