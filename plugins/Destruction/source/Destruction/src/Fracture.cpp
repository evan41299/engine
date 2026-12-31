#include "destruction/Fracture.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <random>
#include <unordered_map>

#include <raymath.h>

namespace eng::fracture {

namespace {

// ---- a working mesh: every vertex knows which welded position it is (pid), so cuts stay closed ----

struct WV {
    Vector3 p{}, n{};
    Vector2 uv{};
    bool inside = false;
    uint32_t pid = 0;
};
struct WMesh {
    std::vector<WV> v;
    std::vector<uint32_t> idx;
};
struct Plane {
    Vector3 n{};
    float d = 0.0f;
};
struct CapPlane { // a cut face of a piece, for finding its neighbours
    Plane plane;
    float area = 0.0f;
};

constexpr uint64_t edgeKey(uint32_t a, uint32_t b) { return a < b ? uint64_t{a} << 32 | b : uint64_t{b} << 32 | a; }

float cross2(Vector2 a, Vector2 b, Vector2 c) { return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x); }

bool inTriangle(Vector2 p, Vector2 a, Vector2 b, Vector2 c) {
    return cross2(a, b, p) >= 0.0f && cross2(b, c, p) >= 0.0f && cross2(c, a, p) >= 0.0f;
}

float area2(const std::vector<Vector2>& poly) {
    float a = 0.0f;
    for (size_t i = 0, n = poly.size(); i < n; ++i) a += poly[i].x * poly[(i + 1) % n].y - poly[(i + 1) % n].x * poly[i].y;
    return a * 0.5f;
}

bool insidePolygon(Vector2 p, const std::vector<Vector2>& poly) {
    bool in = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
        if ((poly[i].y > p.y) != (poly[j].y > p.y) && p.x < (poly[j].x - poly[i].x) * (p.y - poly[i].y) / (poly[j].y - poly[i].y) + poly[i].x) in = !in;
    return in;
}

/// Ear clipping of a counter-clockwise polygon: triangles as positions in `pts`.
void earClip(const std::vector<Vector2>& pts, std::vector<uint32_t>& out) {
    std::vector<uint32_t> ring(pts.size());
    std::iota(ring.begin(), ring.end(), 0u);
    size_t guard = 0;
    while (ring.size() > 3 && guard++ < pts.size() * pts.size() + 8) {
        const size_t n = ring.size();
        size_t ear = n;
        for (size_t i = 0; i < n && ear == n; ++i) {
            const Vector2 a = pts[ring[(i + n - 1) % n]], b = pts[ring[i]], c = pts[ring[(i + 1) % n]];
            if (cross2(a, b, c) <= 1e-12f) continue; // reflex or flat
            bool empty = true;
            for (size_t k = 0; k < n && empty; ++k) {
                if (k == i || k == (i + 1) % n || k == (i + n - 1) % n) continue;
                const Vector2 p = pts[ring[k]];
                if ((p.x == a.x && p.y == a.y) || (p.x == b.x && p.y == b.y) || (p.x == c.x && p.y == c.y)) continue; // a bridge's twin
                empty = !inTriangle(p, a, b, c);
            }
            if (empty) ear = i;
        }
        if (ear == n) ear = 0; // degenerate leftovers: cut anyway rather than loop forever
        out.insert(out.end(), {ring[(ear + n - 1) % n], ring[ear], ring[(ear + 1) % n]});
        ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(ear));
    }
    if (ring.size() == 3) out.insert(out.end(), {ring[0], ring[1], ring[2]});
}

/// Keeps the part of `m` where n.x <= d and closes the cut with flat faces. Returns the cut's area.
float clip(WMesh& m, const Plane& pl, uint32_t& nextPid, float eps, float uvScale) {
    const size_t nv = m.v.size();
    std::vector<float> dist(nv);
    bool out = false, in = false;
    for (size_t i = 0; i < nv; ++i) {
        dist[i] = Vector3DotProduct(pl.n, m.v[i].p) - pl.d;
        (dist[i] > eps ? out : in) = true;
    }
    if (!out) return 0.0f;
    if (!in) return m.v.clear(), m.idx.clear(), 0.0f;

    WMesh r;
    r.v.reserve(nv);
    std::vector<uint32_t> remap(nv, UINT32_MAX);
    const auto keep = [&](uint32_t i) {
        if (remap[i] == UINT32_MAX) remap[i] = static_cast<uint32_t>(r.v.size()), r.v.push_back(m.v[i]);
        return remap[i];
    };
    std::unordered_map<uint64_t, uint32_t> splitVertex, splitPid; // by (vertex, vertex) / by (pid, pid)
    std::unordered_map<uint32_t, Vector3> where;                  // a cut point's position, by pid
    const auto split = [&](uint32_t a, uint32_t b) {              // a inside, b outside
        if (const auto it = splitVertex.find(edgeKey(a, b)); it != splitVertex.end()) return it->second;
        const WV &va = m.v[a], &vb = m.v[b];
        const float t = std::clamp(dist[a] / (dist[a] - dist[b]), 0.0f, 1.0f);
        WV w{Vector3Lerp(va.p, vb.p, t), Vector3Normalize(Vector3Lerp(va.n, vb.n, t)), Vector2Lerp(va.uv, vb.uv, t), va.inside && vb.inside, 0};
        const auto [pit, fresh] = splitPid.try_emplace(edgeKey(va.pid, vb.pid), nextPid);
        if (fresh) ++nextPid, where[pit->second] = w.p;
        w.pid = pit->second;
        w.p = where[w.pid]; // both sides of a seam: exactly the same point
        const auto id = static_cast<uint32_t>(r.v.size());
        r.v.push_back(w);
        return splitVertex[edgeKey(a, b)] = id;
    };
    std::unordered_map<uint32_t, uint32_t> next; // cut segments: pid -> pid, counter-clockwise around +n
    for (size_t t = 0; t + 2 < m.idx.size(); t += 3) {
        const uint32_t tri[3] = {m.idx[t], m.idx[t + 1], m.idx[t + 2]};
        const bool ins[3] = {dist[tri[0]] <= eps, dist[tri[1]] <= eps, dist[tri[2]] <= eps};
        const int count = ins[0] + ins[1] + ins[2];
        if (count == 0) continue;
        if (count == 3) {
            r.idx.insert(r.idx.end(), {keep(tri[0]), keep(tri[1]), keep(tri[2])});
            continue;
        }
        uint32_t poly[4];
        int n = 0;
        uint32_t leave = 0, enter = 0;
        for (int k = 0; k < 3; ++k) {
            const uint32_t cur = tri[k], nxt = tri[(k + 1) % 3];
            if (ins[k]) poly[n++] = keep(cur);
            if (ins[k] != ins[(k + 1) % 3]) {
                const uint32_t s = ins[k] ? split(cur, nxt) : split(nxt, cur);
                poly[n++] = s;
                (ins[k] ? leave : enter) = s;
            }
        }
        for (int k = 1; k + 1 < n; ++k) r.idx.insert(r.idx.end(), {poly[0], poly[k], poly[k + 1]});
        if (r.v[enter].pid != r.v[leave].pid) next[r.v[enter].pid] = r.v[leave].pid;
    }

    // The cut's outline as loops, then flat faces over them (outer loops counter-clockwise, holes clockwise).
    const Vector3 u = Vector3Normalize(std::fabs(pl.n.x) < 0.9f ? Vector3CrossProduct(pl.n, {1, 0, 0}) : Vector3CrossProduct(pl.n, {0, 1, 0}));
    const Vector3 v = Vector3CrossProduct(pl.n, u);
    struct Loop {
        std::vector<uint32_t> pids;
        std::vector<Vector2> pts;
        float area;
    };
    std::vector<Loop> outer, holes;
    while (!next.empty()) {
        Loop l;
        uint32_t at = next.begin()->first;
        for (size_t guard = 0, most = next.size(); guard <= most; ++guard) {
            const auto it = next.find(at);
            if (it == next.end()) break;
            l.pids.push_back(at);
            at = it->second;
            next.erase(it);
        }
        if (l.pids.size() < 3 || at != l.pids.front()) continue; // open (the input had a hole): no face
        for (const uint32_t p : l.pids) {
            const Vector3 w = where.at(p);
            l.pts.push_back({Vector3DotProduct(w, u), Vector3DotProduct(w, v)});
        }
        l.area = area2(l.pts);
        (l.area >= 0.0f ? outer : holes).push_back(std::move(l));
    }
    for (Loop& h : holes) { // bridged into the outer loop around it
        Loop* host = nullptr;
        for (Loop& o : outer)
            if (insidePolygon(h.pts[0], o.pts) && (!host || o.area < host->area)) host = &o;
        if (!host) continue;
        const size_t hi = static_cast<size_t>(std::ranges::max_element(h.pts, {}, &Vector2::x) - h.pts.begin());
        size_t oi = 0;
        float best = INFINITY;
        for (size_t k = 0; k < host->pts.size(); ++k)
            if (const float dd = Vector2DistanceSqr(host->pts[k], h.pts[hi]); host->pts[k].x >= h.pts[hi].x && dd < best) best = dd, oi = k;
        Loop merged{{}, {}, host->area + h.area};
        for (size_t k = 0; k <= oi; ++k) merged.pids.push_back(host->pids[k]), merged.pts.push_back(host->pts[k]);
        for (size_t k = 0; k <= h.pids.size(); ++k) {
            const size_t j = (hi + k) % h.pids.size();
            merged.pids.push_back(h.pids[j]), merged.pts.push_back(h.pts[j]);
        }
        for (size_t k = oi; k < host->pids.size(); ++k) merged.pids.push_back(host->pids[k]), merged.pts.push_back(host->pts[k]);
        *host = std::move(merged);
    }
    float area = 0.0f;
    std::vector<uint32_t> tris;
    for (const Loop& l : outer) {
        area += l.area;
        const auto base = static_cast<uint32_t>(r.v.size());
        for (size_t k = 0; k < l.pids.size(); ++k)
            r.v.push_back({where.at(l.pids[k]), pl.n, Vector2Scale(l.pts[k], uvScale), true, l.pids[k]});
        tris.clear();
        earClip(l.pts, tris);
        for (const uint32_t k : tris) r.idx.push_back(base + k);
    }
    m = std::move(r);
    return area;
}

WMesh weld(const MeshData& in, float size) {
    WMesh m;
    m.v.reserve(in.vertices.size());
    std::unordered_map<uint64_t, uint32_t> pids;
    const float q = 1.0f / std::max(size * 1e-5f, 1e-7f);
    for (const Vertex& x : in.vertices) {
        const auto k = [&](float f) { return static_cast<uint64_t>(static_cast<int64_t>(std::lround(f * q)) & 0x1FFFFF); };
        const uint64_t key = k(x.p.x) << 42 | k(x.p.y) << 21 | k(x.p.z);
        const auto [it, fresh] = pids.try_emplace(key, static_cast<uint32_t>(pids.size()));
        m.v.push_back({x.p, x.n, x.uv, x.inside, it->second});
    }
    m.idx = in.indices;
    return m;
}

struct Box {
    Vector3 min{INFINITY, INFINITY, INFINITY}, max{-INFINITY, -INFINITY, -INFINITY};
    void add(Vector3 p) { min = Vector3Min(min, p), max = Vector3Max(max, p); }
    [[nodiscard]] Vector3 size() const { return Vector3Subtract(max, min); }
    [[nodiscard]] Vector3 center() const { return Vector3Scale(Vector3Add(min, max), 0.5f); }
};

Box bounds(const MeshData& m) {
    Box b;
    for (const Vertex& v : m.vertices) b.add(v.p);
    return b;
}

float axisOf(Vector3 v, int a) { return a == 0 ? v.x : a == 1 ? v.y : v.z; }
void setAxis(Vector3& v, int a, float f) { (a == 0 ? v.x : a == 1 ? v.y : v.z) = f; }
/// Axes from longest to shortest.
std::array<int, 3> axesBySize(Vector3 size) {
    std::array<int, 3> a{0, 1, 2};
    std::ranges::sort(a, [&](int x, int y) { return axisOf(size, x) > axisOf(size, y); });
    return a;
}

/// Whether `p` is inside the closed mesh (a ray's crossings, odd: inside).
bool contains(const MeshData& m, Vector3 p) {
    int hits = 0;
    const Vector3 dir = Vector3Normalize({1.0f, 0.0013f, 0.0007f}); // off-axis: no grazing along edges
    for (size_t t = 0; t + 2 < m.indices.size(); t += 3) {
        const Vector3 a = m.vertices[m.indices[t]].p, b = m.vertices[m.indices[t + 1]].p, c = m.vertices[m.indices[t + 2]].p;
        const Vector3 e1 = Vector3Subtract(b, a), e2 = Vector3Subtract(c, a), h = Vector3CrossProduct(dir, e2);
        const float det = Vector3DotProduct(e1, h);
        if (std::fabs(det) < 1e-12f) continue;
        const Vector3 s = Vector3Subtract(p, a);
        const float uu = Vector3DotProduct(s, h) / det;
        if (uu < 0.0f || uu > 1.0f) continue;
        const Vector3 qv = Vector3CrossProduct(s, e1);
        const float vv = Vector3DotProduct(dir, qv) / det;
        if (vv < 0.0f || uu + vv > 1.0f) continue;
        if (Vector3DotProduct(e2, qv) / det > 0.0f) ++hits;
    }
    return hits & 1;
}

/// The mesh's space squashed along its longest axis (Splinters: round cells there are long ones here).
struct Squash {
    int axis = 0;
    float k = 1.0f; // multiply that axis by this going in
    [[nodiscard]] Vector3 in(Vector3 p) const { return setAxis(p, axis, axisOf(p, axis) * k), p; }
    [[nodiscard]] Vector3 out(Vector3 p) const { return setAxis(p, axis, axisOf(p, axis) / k), p; }
    [[nodiscard]] Vector3 normalOut(Vector3 n) const { return setAxis(n, axis, axisOf(n, axis) * k), Vector3Normalize(n); }
};

Squash squashFor(const MeshData& m, const Settings& s) {
    if (s.pattern != Pattern::Splinters) return {};
    return {axesBySize(bounds(m).size())[0], 1.0f / std::max(s.grain, 1.0f)};
}

std::vector<Vector3> sitesIn(const MeshData& m, const Settings& s, std::mt19937& rng) {
    const Box b = bounds(m);
    const Vector3 size = b.size();
    const int want = std::clamp(s.pieces, 1, 512);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::vector<Vector3> out;
    const auto inBox = [&] { return Vector3{b.min.x + unit(rng) * size.x, b.min.y + unit(rng) * size.y, b.min.z + unit(rng) * size.z}; };
    switch (s.pattern) {
    case Pattern::Radial: {
        const auto ax = axesBySize(size);
        const int thin = ax[2];
        const float reach = std::max(axisOf(size, ax[0]), axisOf(size, ax[1])) * 0.75f;
        const int rings = std::max(2, static_cast<int>(std::lround(std::sqrt(want / 3.0f))));
        const int spokes = std::max(4, want / rings);
        for (int i = 0; i < rings; ++i) {
            const float rad = reach * std::pow((static_cast<float>(i) + 0.5f) / static_cast<float>(rings), 1.7f);
            for (int j = 0; j < spokes; ++j) {
                const float ang = (static_cast<float>(j) + 0.5f * static_cast<float>(i & 1) + (unit(rng) - 0.5f) * 0.4f) * 2.0f * PI / static_cast<float>(spokes);
                Vector3 p = s.origin;
                setAxis(p, ax[0], axisOf(p, ax[0]) + std::cos(ang) * rad * (0.85f + 0.3f * unit(rng)));
                setAxis(p, ax[1], axisOf(p, ax[1]) + std::sin(ang) * rad * (0.85f + 0.3f * unit(rng)));
                setAxis(p, thin, axisOf(b.center(), thin) + (unit(rng) - 0.5f) * axisOf(size, thin) * 0.2f);
                out.push_back(p);
            }
        }
        return out;
    }
    case Pattern::Bricks: return {}; // boxes, not cells around points
    default: break;
    }
    for (int tries = 0; static_cast<int>(out.size()) < want && tries < want * 40; ++tries)
        if (const Vector3 p = inBox(); contains(m, p)) out.push_back(p);
    while (static_cast<int>(out.size()) < want) out.push_back(inBox()); // open meshes: anywhere in the box
    return out;
}

/// The bricks' boxes as half-spaces (only the cuts inside the mesh: its own sides bound the rest).
std::vector<std::vector<Plane>> brickCells(const MeshData& m, const Settings& s) {
    const Box b = bounds(m);
    const Vector3 size = b.size();
    const auto ax = axesBySize(size);
    const int along = ax[0], up = ax[1];
    const float L = axisOf(size, along), H = axisOf(size, up);
    const float grain = std::max(s.grain, 1.0f);
    const float h = std::sqrt(L * H / static_cast<float>(std::clamp(s.pieces, 1, 512)) / grain);
    const int rows = std::max(1, static_cast<int>(std::lround(H / std::max(h, 1e-4f))));
    const int cols = std::max(1, static_cast<int>(std::lround(L / std::max(h * grain, 1e-4f))));
    const float rowH = H / static_cast<float>(rows), colW = L / static_cast<float>(cols);
    Vector3 nA{}, nU{};
    setAxis(nA, along, 1.0f), setAxis(nU, up, 1.0f);
    const float a0 = axisOf(b.min, along), u0 = axisOf(b.min, up);
    std::vector<std::vector<Plane>> cells;
    for (int r = 0; r < rows; ++r) {
        const float shift = (r & 1) ? colW * 0.5f : 0.0f;
        const int count = cols + ((r & 1) ? 1 : 0);
        for (int c = 0; c < count; ++c) {
            std::vector<Plane> cell;
            const float lo = a0 - shift + static_cast<float>(c) * colW, hi = lo + colW;
            if (c > 0) cell.push_back({Vector3Negate(nA), -lo});
            if (c < count - 1) cell.push_back({nA, hi});
            if (r > 0) cell.push_back({Vector3Negate(nU), -(u0 + static_cast<float>(r) * rowH)});
            if (r < rows - 1) cell.push_back({nU, u0 + static_cast<float>(r + 1) * rowH});
            cells.push_back(std::move(cell));
        }
    }
    return cells;
}

Piece finish(const WMesh& w, const Squash& sq) {
    Piece p;
    std::unordered_map<uint32_t, uint32_t> corner;
    Box box;
    p.mesh.vertices.reserve(w.v.size());
    for (const WV& x : w.v) {
        const Vector3 pos = sq.out(x.p);
        p.mesh.vertices.push_back({pos, x.inside && sq.k != 1.0f ? sq.normalOut(x.n) : x.n, x.uv, x.inside});
        box.add(pos);
        if (corner.try_emplace(x.pid, static_cast<uint32_t>(p.hull.size())).second) p.hull.push_back(pos);
    }
    p.mesh.indices = w.idx;
    p.min = box.min, p.max = box.max;
    Vector3 c{};
    for (size_t t = 0; t + 2 < w.idx.size(); t += 3) {
        const Vector3 a = p.mesh.vertices[w.idx[t]].p, b = p.mesh.vertices[w.idx[t + 1]].p, d = p.mesh.vertices[w.idx[t + 2]].p;
        const float vol = Vector3DotProduct(a, Vector3CrossProduct(b, d)) / 6.0f;
        p.volume += vol;
        c = Vector3Add(c, Vector3Scale(Vector3Add(Vector3Add(a, b), d), vol / 4.0f));
    }
    p.center = std::fabs(p.volume) > 1e-12f ? Vector3Scale(c, 1.0f / p.volume) : box.center();
    p.volume = std::fabs(p.volume);
    return p;
}

} // namespace

std::string_view patternName(Pattern p) { return kPatternNames[static_cast<size_t>(p)]; }
Pattern patternFrom(std::string_view name) {
    for (size_t i = 0; i < std::size(kPatternNames); ++i)
        if (name == kPatternNames[i]) return static_cast<Pattern>(i);
    return Pattern::Uniform;
}

std::vector<Vector3> sites(const MeshData& mesh, const Settings& settings) {
    std::mt19937 rng(settings.seed);
    const Squash sq = squashFor(mesh, settings);
    if (sq.k == 1.0f) return sitesIn(mesh, settings, rng);
    MeshData squashed = mesh;
    for (Vertex& v : squashed.vertices) v.p = sq.in(v.p);
    auto out = sitesIn(squashed, settings, rng);
    for (Vector3& p : out) p = sq.out(p);
    return out;
}

Result fracture(const MeshData& mesh, const Settings& settings) {
    Result res;
    if (mesh.indices.size() < 3) return res;
    const Box whole = bounds(mesh);
    res.min = whole.min, res.max = whole.max;
    const float size = std::max(Vector3Length(whole.size()), 1e-4f);
    const float eps = size * 1e-6f, uvScale = 1.0f / size;
    const Squash sq = squashFor(mesh, settings);

    MeshData work = mesh;
    for (Vertex& v : work.vertices) v.p = sq.in(v.p);
    const WMesh base = weld(work, size);
    uint32_t firstPid = 0;
    for (const WV& v : base.v) firstPid = std::max(firstPid, v.pid + 1);

    std::vector<WMesh> cells;
    std::vector<std::vector<CapPlane>> caps;
    const auto cut = [&](WMesh& cell, std::vector<CapPlane>& planes, const Plane& pl, uint32_t& pid) {
        if (const float a = clip(cell, pl, pid, eps, uvScale); a > 0.0f) planes.push_back({pl, a});
    };
    if (settings.pattern == Pattern::Bricks) {
        for (const auto& planes : brickCells(work, settings)) {
            WMesh cell = base;
            std::vector<CapPlane> cp;
            uint32_t pid = firstPid;
            for (const Plane& pl : planes) {
                cut(cell, cp, pl, pid);
                if (cell.idx.empty()) break;
            }
            cells.push_back(std::move(cell)), caps.push_back(std::move(cp));
        }
    } else {
        std::mt19937 rng(settings.seed);
        const std::vector<Vector3> pts = sitesIn(work, settings, rng);
        std::vector<size_t> order(pts.size());
        for (size_t i = 0; i < pts.size(); ++i) {
            WMesh cell = base;
            std::vector<CapPlane> cp;
            uint32_t pid = firstPid;
            std::iota(order.begin(), order.end(), size_t{0});
            std::ranges::sort(order, {}, [&](size_t j) { return Vector3DistanceSqr(pts[i], pts[j]); });
            float reach = 0.0f; // the cell's farthest point from its site: sites beyond twice that can't cut it
            for (const WV& v : cell.v) reach = std::max(reach, Vector3Distance(v.p, pts[i]));
            for (const size_t j : order) {
                if (j == i) continue;
                const float gap = Vector3Distance(pts[i], pts[j]);
                if (gap < 1e-6f) continue; // the same point twice: one cell
                if (gap * 0.5f > reach) break;
                const Vector3 n = Vector3Scale(Vector3Subtract(pts[j], pts[i]), 1.0f / gap);
                const size_t before = cp.size();
                cut(cell, cp, {n, Vector3DotProduct(n, Vector3Scale(Vector3Add(pts[i], pts[j]), 0.5f))}, pid);
                if (cell.idx.empty()) break;
                if (cp.size() != before) {
                    reach = 0.0f;
                    for (const WV& v : cell.v) reach = std::max(reach, Vector3Distance(v.p, pts[i]));
                }
            }
            cells.push_back(std::move(cell)), caps.push_back(std::move(cp));
        }
    }

    // Pieces (cells that kept something), then bonds: two pieces with cut faces on the same plane, facing
    // each other, whose boxes overlap across it.
    std::vector<std::vector<CapPlane>> pieceCaps;
    for (size_t i = 0; i < cells.size(); ++i) {
        if (cells[i].idx.size() < 12) continue; // less than a tetrahedron
        res.pieces.push_back(finish(cells[i], sq));
        pieceCaps.push_back(std::move(caps[i]));
    }
    const float tol = size * 1e-4f, height = whole.max.y - whole.min.y;
    for (Piece& p : res.pieces) p.base = p.min.y <= whole.min.y + std::max(height * 0.02f, tol);
    for (size_t a = 0; a < res.pieces.size(); ++a)
        for (size_t b = a + 1; b < res.pieces.size(); ++b) {
            const Piece &pa = res.pieces[a], &pb = res.pieces[b];
            const Vector3 lo = Vector3Max(pa.min, pb.min), hi = Vector3Min(pa.max, pb.max);
            if (lo.x > hi.x + tol || lo.y > hi.y + tol || lo.z > hi.z + tol) continue;
            float area = 0.0f;
            for (const CapPlane& ca : pieceCaps[a])
                for (const CapPlane& cb : pieceCaps[b])
                    if (Vector3DotProduct(ca.plane.n, cb.plane.n) < -0.999f && std::fabs(ca.plane.d + cb.plane.d) < tol)
                        area = std::max(area, std::min(ca.area, cb.area));
            if (area <= 0.0f) continue;
            // Overlap across the plane, not just at an edge: the box overlap is thin only along the normal.
            const Vector3 ext = Vector3Subtract(hi, lo);
            const float e[3] = {ext.x, ext.y, ext.z};
            int thin = 0;
            for (float x : e) thin += x <= tol;
            if (thin > 1) continue;
            res.bonds.push_back({static_cast<uint16_t>(a), static_cast<uint16_t>(b), area, Vector3Scale(Vector3Add(lo, hi), 0.5f)});
        }
    return res;
}

MeshData fromModel(const Model& model) {
    MeshData out;
    const Matrix t = model.transform;
    Matrix rot = t;
    rot.m12 = rot.m13 = rot.m14 = 0.0f;
    for (int k = 0; k < model.meshCount; ++k) {
        const Mesh& m = model.meshes[k];
        if (!m.vertices) continue;
        const auto base = static_cast<uint32_t>(out.vertices.size());
        for (int i = 0; i < m.vertexCount; ++i) {
            Vertex v;
            v.p = Vector3Transform({m.vertices[i * 3], m.vertices[i * 3 + 1], m.vertices[i * 3 + 2]}, t);
            if (m.normals) v.n = Vector3Normalize(Vector3Transform({m.normals[i * 3], m.normals[i * 3 + 1], m.normals[i * 3 + 2]}, rot));
            if (m.texcoords) v.uv = {m.texcoords[i * 2], m.texcoords[i * 2 + 1]};
            out.vertices.push_back(v);
        }
        if (m.indices)
            for (int i = 0; i < m.triangleCount * 3; ++i) out.indices.push_back(base + m.indices[i]);
        else
            for (int i = 0; i < m.vertexCount; ++i) out.indices.push_back(base + static_cast<uint32_t>(i));
    }
    return out;
}

namespace {
Mesh toMeshData(const MeshData& d, Color inside) {
    Mesh m{};
    m.vertexCount = static_cast<int>(d.vertices.size());
    m.triangleCount = static_cast<int>(d.indices.size() / 3);
    m.vertices = static_cast<float*>(MemAlloc(static_cast<unsigned>(m.vertexCount * 3 * sizeof(float))));
    m.normals = static_cast<float*>(MemAlloc(static_cast<unsigned>(m.vertexCount * 3 * sizeof(float))));
    m.texcoords = static_cast<float*>(MemAlloc(static_cast<unsigned>(m.vertexCount * 2 * sizeof(float))));
    m.colors = static_cast<unsigned char*>(MemAlloc(static_cast<unsigned>(m.vertexCount * 4)));
    m.indices = static_cast<unsigned short*>(MemAlloc(static_cast<unsigned>(d.indices.size() * sizeof(unsigned short))));
    for (int i = 0; i < m.vertexCount; ++i) {
        const Vertex& v = d.vertices[static_cast<size_t>(i)];
        std::copy_n(&v.p.x, 3, m.vertices + i * 3);
        std::copy_n(&v.n.x, 3, m.normals + i * 3);
        std::copy_n(&v.uv.x, 2, m.texcoords + i * 2);
        const Color c = v.inside ? inside : WHITE;
        m.colors[i * 4] = c.r, m.colors[i * 4 + 1] = c.g, m.colors[i * 4 + 2] = c.b, m.colors[i * 4 + 3] = c.a;
    }
    for (size_t i = 0; i < d.indices.size(); ++i) m.indices[i] = static_cast<unsigned short>(d.indices[i]);
    return m;
}
} // namespace

Mesh toPiecesMesh(std::span<const Piece> pieces, Color inside) {
    size_t vertices = 0, indices = 0;
    for (const Piece& p : pieces) vertices += p.mesh.vertices.size(), indices += p.mesh.indices.size();
    if (pieces.size() > 256 || vertices > 65535) return {};
    MeshData all;
    all.vertices.reserve(vertices), all.indices.reserve(indices);
    std::vector<unsigned char> bones;
    bones.reserve(vertices);
    for (size_t k = 0; k < pieces.size(); ++k) {
        const MeshData& d = pieces[k].mesh;
        const auto base = static_cast<uint32_t>(all.vertices.size());
        all.vertices.insert(all.vertices.end(), d.vertices.begin(), d.vertices.end());
        for (const auto i : d.indices) all.indices.push_back(base + i);
        bones.insert(bones.end(), d.vertices.size(), static_cast<unsigned char>(k));
    }
    Mesh m = toMeshData(all, inside);
    m.boneIds = static_cast<unsigned char*>(MemAlloc(static_cast<unsigned>(m.vertexCount * 4)));
    for (int i = 0; i < m.vertexCount; ++i) std::fill_n(m.boneIds + i * 4, 4, static_cast<unsigned char>(0)), m.boneIds[i * 4] = bones[static_cast<size_t>(i)];
    if (IsWindowReady()) UploadMesh(&m, false); // with the piece ids (location 7)
    return m;
}

Mesh toMesh(const MeshData& d, Color inside) {
    Mesh m = toMeshData(d, inside);
    if (IsWindowReady()) UploadMesh(&m, false);
    return m;
}


} // namespace eng::fracture
