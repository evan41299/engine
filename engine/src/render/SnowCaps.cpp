#include "engine/render/SnowCaps.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <unordered_map>

#include <raymath.h>

namespace eng {

namespace {

// Everything here is mirrored by content/shaders/snowcaps.comp, operation for operation (mixes written out as
// a + (b - a) t, divisions as products where the shader has them), so both builders give the same snow.

/// A point to the millimetre: shared corners of neighbouring faces match exactly (edges).
struct Key {
    int32_t x, y, z;
    bool operator==(const Key&) const = default;
};
Key keyOf(Vector3 p) {
    return {static_cast<int32_t>(std::floor(p.x * 1000.0f + 0.5f)), static_cast<int32_t>(std::floor(p.y * 1000.0f + 0.5f)),
            static_cast<int32_t>(std::floor(p.z * 1000.0f + 0.5f))};
}
uint32_t hash3(int32_t x, int32_t y, int32_t z) {
    uint32_t h = static_cast<uint32_t>(x) * 0x8da6b343u ^ static_cast<uint32_t>(y) * 0xd8163841u ^ static_cast<uint32_t>(z) * 0xcb1ab31fu;
    h ^= h >> 16, h *= 0x7feb352du, h ^= h >> 15, h *= 0x846ca68bu, h ^= h >> 16;
    return h;
}
float hash01(int32_t x, int32_t y, int32_t z) { return static_cast<float>(hash3(x, y, z) & 0xFFFFFFu) / 16777215.0f; }
float lerp(float a, float b, float t) { return a + (b - a) * t; }

struct EdgeKey {
    Key a, b;
    bool operator==(const EdgeKey&) const = default;
};
struct EdgeHash {
    size_t operator()(const EdgeKey& e) const noexcept { return static_cast<size_t>(hash3(e.a.x, e.a.y, e.a.z)) * 31u ^ hash3(e.b.x, e.b.y, e.b.z); }
};
EdgeKey edgeOf(Vector3 p, Vector3 q) {
    Key a = keyOf(p), b = keyOf(q);
    if (std::tie(b.x, b.y, b.z) < std::tie(a.x, a.y, a.z)) std::swap(a, b);
    return {a, b};
}

float distToSegment(Vector3 p, Vector3 a, Vector3 b) {
    const Vector3 ab = Vector3Subtract(b, a);
    const float t = std::clamp(Vector3DotProduct(Vector3Subtract(p, a), ab) / std::max(Vector3DotProduct(ab, ab), 1e-12f), 0.0f, 1.0f);
    return Vector3Distance(p, Vector3Add(a, Vector3Scale(ab, t)));
}

float smooth01(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

Vector3 corner(const std::vector<float>& v, size_t i) { return {v[i * 4], v[i * 4 + 1], v[i * 4 + 2]}; }

float driftAt(Vector3 p, const SnowShape& s, const DriftField& f) {
    if (s.drifts <= 0.0f || f.empty()) return 0.0f;
    const float wl = std::sqrt(s.wind.x * s.wind.x + s.wind.y * s.wind.y);
    if (wl < 0.1f) return 0.0f;
    const float wx = s.wind.x / wl, wz = s.wind.y / wl;
    float lee = 0.0f, pile = 0.0f;
    for (int k = 1; k <= 6; ++k) { // in the lee of what stands upwind: deepest close behind it, more behind taller things
        const float d = 0.6f * static_cast<float>(k);
        const float o = f.at(p.x - wx * d, p.z - wz * d) - p.y;
        if (o > 0.25f) lee = std::max(lee, std::min(o * 0.5f, 1.0f) * (1.0f - static_cast<float>(k) / 7.0f));
    }
    for (int k = 1; k <= 2; ++k) { // banked up against what stands just downwind
        const float o = f.at(p.x + wx * 0.45f * static_cast<float>(k), p.z + wz * 0.45f * static_cast<float>(k)) - p.y;
        if (o > 0.25f) pile = std::max(pile, 0.6f * (1.0f - static_cast<float>(k) / 3.0f));
    }
    return s.drifts * (lee + pile);
}

// 0 open .. 1 kept off by what stands upwind along the falling snow (the painted snow's shelter, from the obstacles'
// boxes): the cap tapers to nothing there, closed, rather than being cut off by the shelter map where it's drawn.
float shelterAt(Vector3 p, const SnowShape& s, const DriftField& f) {
    if (f.empty()) return 0.0f;
    float roof = 0.0f; // straight overhead, over four points a quarter cell apart (soft at the roof's edge)
    for (int k = 0; k < 4; ++k) {
        const float r = f.roofAt(p.x + (k & 1 ? 0.25f : -0.25f), p.z + (k & 2 ? 0.25f : -0.25f)); // 1e9: none
        roof += r < 1e8f && r - p.y > 0.6f ? 0.25f : 0.0f;
    }
    const float sl = std::sqrt(s.slope.x * s.slope.x + s.slope.y * s.slope.y);
    if (sl < 0.02f) return roof;
    const float dx = s.slope.x / sl, dz = s.slope.y / sl;
    float cover = roof;
    for (int k = 1; k <= 8; ++k) {
        const float d = 0.25f * static_cast<float>(k);
        const float rise = f.at(p.x - dx * d, p.z - dz * d) - p.y;
        if (rise > 0.6f) cover = std::max(cover, smooth01((rise - 0.6f) / 0.4f) * std::clamp((sl * rise - d) / 0.25f, 0.0f, 1.0f));
    }
    return cover;
}

} // namespace

float DriftField::roofAt(float x, float z) const noexcept {
    const int ix = static_cast<int>(std::floor((x - originX) / cell)), iz = static_cast<int>(std::floor((z - originZ) / cell));
    if (ix < 0 || iz < 0 || ix >= nx || iz >= nz) return 1e9f;
    return top[static_cast<size_t>(nx) * static_cast<size_t>(nz) + static_cast<size_t>(iz) * static_cast<size_t>(nx) + static_cast<size_t>(ix)];
}

float DriftField::at(float x, float z) const noexcept {
    const int ix = static_cast<int>(std::floor((x - originX) / cell)), iz = static_cast<int>(std::floor((z - originZ) / cell));
    if (ix < 0 || iz < 0 || ix >= nx || iz >= nz) return -1e9f;
    return top[static_cast<size_t>(iz) * static_cast<size_t>(nx) + static_cast<size_t>(ix)];
}

DriftField buildDriftField(const std::vector<BoundingBox>& obstacles, float cell, int maxCells) {
    DriftField f;
    if (obstacles.empty()) return f;
    float x0 = 1e30f, z0 = 1e30f, x1 = -1e30f, z1 = -1e30f;
    for (const BoundingBox& b : obstacles) x0 = std::min(x0, b.min.x), z0 = std::min(z0, b.min.z), x1 = std::max(x1, b.max.x), z1 = std::max(z1, b.max.z);
    x0 -= 4.0f, z0 -= 4.0f, x1 += 4.0f, z1 += 4.0f; // drifts reach a few metres past the last wall
    f.cell = std::max({cell, (x1 - x0) / static_cast<float>(maxCells), (z1 - z0) / static_cast<float>(maxCells)});
    f.originX = x0, f.originZ = z0;
    f.nx = std::max(1, static_cast<int>(std::ceil((x1 - x0) / f.cell))), f.nz = std::max(1, static_cast<int>(std::ceil((z1 - z0) / f.cell)));
    const size_t n = static_cast<size_t>(f.nx) * static_cast<size_t>(f.nz);
    f.top.assign(n * 2, -1e9f);
    std::fill(f.top.begin() + static_cast<std::ptrdiff_t>(n), f.top.end(), 1e9f);
    std::vector<float> ground(n, 1e9f);
    const auto each = [&](const BoundingBox& b, auto&& fn) {
        const int ix0 = std::clamp(static_cast<int>(std::floor((b.min.x - x0) / f.cell)), 0, f.nx - 1), ix1 = std::clamp(static_cast<int>(std::floor((b.max.x - x0) / f.cell)), 0, f.nx - 1);
        const int iz0 = std::clamp(static_cast<int>(std::floor((b.min.z - z0) / f.cell)), 0, f.nz - 1), iz1 = std::clamp(static_cast<int>(std::floor((b.max.z - z0) / f.cell)), 0, f.nz - 1);
        for (int iz = iz0; iz <= iz1; ++iz)
            for (int ix = ix0; ix <= ix1; ++ix) fn(static_cast<size_t>(iz) * static_cast<size_t>(f.nx) + static_cast<size_t>(ix));
    };
    for (const BoundingBox& b : obstacles) each(b, [&](size_t i) { f.top[i] = std::max(f.top[i], b.max.y), ground[i] = std::min(ground[i], b.min.y); });
    for (const BoundingBox& b : obstacles)
        each(b, [&](size_t i) { if (b.min.y > ground[i] + 1.0f) f.top[n + i] = std::min(f.top[n + i], b.min.y); });
    return f;
}

float snowValueNoise(Vector3 p) noexcept {
    const float fx = std::floor(p.x), fy = std::floor(p.y), fz = std::floor(p.z);
    const auto ix = static_cast<int32_t>(fx), iy = static_cast<int32_t>(fy), iz = static_cast<int32_t>(fz);
    const float tx = p.x - fx, ty = p.y - fy, tz = p.z - fz;
    const float ux = tx * tx * (3.0f - 2.0f * tx), uy = ty * ty * (3.0f - 2.0f * ty), uz = tz * tz * (3.0f - 2.0f * tz);
    const auto row = [&](int32_t y, int32_t z) { return lerp(hash01(ix, y, z), hash01(ix + 1, y, z), ux); };
    return lerp(lerp(row(iy, iz), row(iy + 1, iz), uy), lerp(row(iy, iz + 1), row(iy + 1, iz + 1), uy), uz);
}

float snowHeight(Vector3 p, const float* outer, size_t outerCount, const SnowShape& s, const DriftField& f) {
    float d = 1e9f;
    for (size_t i = 0; i < outerCount; ++i)
        d = std::min(d, distToSegment(p, {outer[i * 8], outer[i * 8 + 1], outer[i * 8 + 2]}, {outer[i * 8 + 4], outer[i * 8 + 5], outer[i * 8 + 6]}));
    const float t = std::clamp(d / std::max(s.rim, 1e-3f), 0.0f, 1.0f);
    const float u = 1.0f - t; // a dome: steep at the edge, flat on top (where two edges' roundings meet, no peak)
    const float round = 0.35f + 0.65f * (1.0f - u * u * u);
    const float lump = 1.0f + s.lumps * (snowValueNoise(Vector3Scale(p, s.lumpScale)) - 0.5f) * 1.2f;
    return s.depth * round * lump * (1.0f + driftAt(p, s, f)) * (1.0f - shelterAt(p, s, f));
}

unsigned char snowFadeByte(Vector3 p, const SnowShape& s, const DriftField& f) {
    return static_cast<unsigned char>((1.0f - shelterAt(p, s, f)) * 255.0f + 0.5f);
}

int SnowChunk::divisionsFor(float longest, float spacing) noexcept {
    const float s = std::max(spacing, 0.02f);
    const int least = spacing <= 0.75f ? 2 : 1; // up close a small face still rounds over, not to a point
    return std::clamp(static_cast<int>(std::ceil(longest / s - 1e-4f)), least, 32);
}

SnowChunk::Layout SnowChunk::layout(float spacing) const {
    Layout out;
    const size_t n = faceCount();
    out.faces.resize(n * 4);
    for (size_t f = 0; f < n; ++f) out.faces[f * 4 + 1] = static_cast<uint32_t>(divisionsFor(faceLongest[f], spacing));
    uint32_t start = 0;
    for (size_t f = 0; f < n; ++f) {
        const uint32_t L = out.faces[f * 4 + 1];
        uint32_t bits = (faceOuter[f] | (faceOuter[f] >> 3)) & 7u; // outer edges and seams
        for (int e = 0; e < 3; ++e) {
            const int32_t o = neighbor[f * 3 + static_cast<size_t>(e)];
            if (o >= 0 && out.faces[static_cast<size_t>(o) * 4 + 1] != L) bits |= 1u << e; // a T-junction: covered
        }
        out.faces[f * 4] = start, out.faces[f * 4 + 2] = bits;
        start += L * L + 6 * L;
    }
    out.triangles = start;
    return out;
}

std::vector<SnowChunk> prepareSnowChunks(const Mesh& mesh, const Matrix& world, const SnowShape& shape, const SnowCapOptions& o) {
    std::vector<SnowChunk> chunks;
    if (!mesh.vertices || mesh.triangleCount <= 0 || static_cast<size_t>(mesh.triangleCount) > o.maxTriangles || shape.depth <= 0.0f) return chunks;
    const bool mirrored = MatrixDeterminant(world) < 0.0f; // a negative scale turns the winding inside out
    const auto vertex = [&](int i) {
        return Vector3Transform({mesh.vertices[i * 3], mesh.vertices[i * 3 + 1], mesh.vertices[i * 3 + 2]}, world);
    };
    std::vector<std::array<Vector3, 3>> faces;
    float longest = 0.0f;
    for (int t = 0; t < mesh.triangleCount; ++t) {
        std::array<int, 3> id{t * 3, t * 3 + 1, t * 3 + 2};
        if (mesh.indices) id = {mesh.indices[t * 3], mesh.indices[t * 3 + 1], mesh.indices[t * 3 + 2]};
        std::array<Vector3, 3> f{vertex(id[0]), vertex(id[1]), vertex(id[2])};
        if (mirrored) std::swap(f[1], f[2]);
        const Vector3 n = Vector3Normalize(Vector3CrossProduct(Vector3Subtract(f[1], f[0]), Vector3Subtract(f[2], f[0])));
        if (n.y < o.minUp) continue;
        faces.push_back(f);
        for (int e = 0; e < 3; ++e) longest = std::max(longest, Vector3Distance(f[e], f[(e + 1) % 3]));
    }
    if (faces.empty()) return chunks;
    // Split every face alike (into 4, by its edges' midpoints) until no edge is too long: neighbours still share
    // their edges exactly, so the grids built on them meet without cracks.
    while (longest > o.maxEdge && faces.size() * 4 <= o.maxFaces) {
        std::vector<std::array<Vector3, 3>> split;
        split.reserve(faces.size() * 4);
        for (const auto& f : faces) {
            const Vector3 ab = Vector3Lerp(f[0], f[1], 0.5f), bc = Vector3Lerp(f[1], f[2], 0.5f), ca = Vector3Lerp(f[2], f[0], 0.5f);
            split.push_back({f[0], ab, ca}), split.push_back({ab, f[1], bc}), split.push_back({ca, bc, f[2]}), split.push_back({ab, bc, ca});
        }
        faces = std::move(split), longest *= 0.5f;
    }
    // Which chunk each face goes in (by where its middle falls), and the edges between chunks: those get skirts too,
    // so where two chunks meet at different levels of detail there's no crack between them.
    std::map<std::pair<int, int>, size_t> index;
    std::vector<size_t> chunkOf(faces.size());
    for (size_t i = 0; i < faces.size(); ++i) {
        const auto& f = faces[i];
        const Vector3 mid = Vector3Scale(Vector3Add(Vector3Add(f[0], f[1]), f[2]), 1.0f / 3.0f);
        const std::pair key{static_cast<int>(std::floor(mid.x / o.chunk)), static_cast<int>(std::floor(mid.z / o.chunk))};
        chunkOf[i] = index.try_emplace(key, index.size()).first->second;
    }
    std::unordered_map<EdgeKey, std::array<int64_t, 2>, EdgeHash> edgeFaces; // the (up to) two faces on each edge
    for (size_t i = 0; i < faces.size(); ++i)
        for (int e = 0; e < 3; ++e) {
            auto [it, fresh] = edgeFaces.try_emplace(edgeOf(faces[i][e], faces[i][(e + 1) % 3]), std::array<int64_t, 2>{static_cast<int64_t>(i), -1});
            if (!fresh) it->second[1] = static_cast<int64_t>(i);
        }
    std::vector<int32_t> localOf(faces.size());
    std::unordered_map<EdgeKey, std::pair<size_t, bool>, EdgeHash> edgeChunk; // first chunk on it; another one too?
    for (size_t i = 0; i < faces.size(); ++i)
        for (int e = 0; e < 3; ++e) {
            auto [it, fresh] = edgeChunk.try_emplace(edgeOf(faces[i][e], faces[i][(e + 1) % 3]), chunkOf[i], false);
            if (!fresh && it->second.first != chunkOf[i]) it->second.second = true;
        }
    std::unordered_map<EdgeKey, int, EdgeHash> edgeUse;
    for (const auto& f : faces)
        for (int e = 0; e < 3; ++e) ++edgeUse[edgeOf(f[e], f[(e + 1) % 3])];
    std::vector<std::array<Vector3, 2>> outer;
    for (const auto& f : faces)
        for (int e = 0; e < 3; ++e)
            if (edgeUse[edgeOf(f[e], f[(e + 1) % 3])] == 1) outer.push_back({f[e], f[(e + 1) % 3]});

    const float top = shape.maxHeight();
    chunks.resize(index.size());
    for (SnowChunk& c : chunks) c.bounds = {{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    for (size_t i = 0; i < faces.size(); ++i) {
        const auto& f = faces[i];
        SnowChunk& c = chunks[chunkOf[i]];
        uint32_t bits = 0;
        float faceLongest = 0.0f;
        localOf[i] = static_cast<int32_t>(c.faceOuter.size());
        for (int e = 0; e < 3; ++e) {
            c.faces.insert(c.faces.end(), {f[e].x, f[e].y, f[e].z, 0.0f});
            c.bounds.min = Vector3Min(c.bounds.min, f[e]), c.bounds.max = Vector3Max(c.bounds.max, f[e]);
            faceLongest = std::max(faceLongest, Vector3Distance(f[e], f[(e + 1) % 3]));
            const EdgeKey key = edgeOf(f[e], f[(e + 1) % 3]);
            if (edgeUse[key] == 1) bits |= 1u << e;
            else if (edgeChunk[key].second) bits |= 8u << e; // a seam between chunks: a skirt, no rounding
        }
        c.faceOuter.push_back(bits);
        c.faceLongest.push_back(faceLongest);
    }
    for (size_t i = 0; i < faces.size(); ++i) { // the neighbour across each edge, when it's in the same chunk
        SnowChunk& c = chunks[chunkOf[i]];
        for (int e = 0; e < 3; ++e) {
            const auto& two = edgeFaces[edgeOf(faces[i][e], faces[i][(e + 1) % 3])];
            const int64_t other = two[0] == static_cast<int64_t>(i) ? two[1] : two[0];
            c.neighbor.push_back(other >= 0 && chunkOf[static_cast<size_t>(other)] == chunkOf[i] ? localOf[static_cast<size_t>(other)] : -1);
        }
    }
    for (SnowChunk& c : chunks) { // the outer edges within reach of its rounding, then its bounds raised by the snow
        const float r = shape.rim + 0.01f;
        for (const auto& s : outer) {
            const Vector3 lo = Vector3Min(s[0], s[1]), hi = Vector3Max(s[0], s[1]);
            if (hi.x < c.bounds.min.x - r || lo.x > c.bounds.max.x + r || hi.z < c.bounds.min.z - r || lo.z > c.bounds.max.z + r ||
                hi.y < c.bounds.min.y - r || lo.y > c.bounds.max.y + r)
                continue;
            c.outer.insert(c.outer.end(), {s[0].x, s[0].y, s[0].z, 0.0f, s[1].x, s[1].y, s[1].z, 0.0f});
        }
        c.bounds.max.y += top;
    }
    return chunks;
}

SnowCap buildSnowCap(const SnowChunk& c, const SnowChunk::Layout& layout, const SnowShape& shape, const DriftField& drift) {
    SnowCap cap;
    if (c.faceCount() == 0 || shape.depth <= 0.0f || layout.faces.size() != c.faceCount() * 4) return cap;
    const size_t outerCount = c.outer.size() / 8;
    const auto raise = [&](Vector3 p) { return Vector3{p.x, p.y + snowHeight(p, c.outer.data(), outerCount, shape, drift), p.z}; };
    cap.positions.reserve(layout.triangles * 9), cap.normals.reserve(layout.triangles * 9), cap.colors.reserve(layout.triangles * 12);
    const auto tri = [&](std::array<Vector3, 3> p, std::array<Vector3, 3> n, std::array<unsigned char, 3> a, Vector3 outward) { // wound to face `outward`
        if (Vector3DotProduct(Vector3CrossProduct(Vector3Subtract(p[1], p[0]), Vector3Subtract(p[2], p[0])), outward) < 0.0f)
            std::swap(p[1], p[2]), std::swap(n[1], n[2]), std::swap(a[1], a[2]);
        for (int k = 0; k < 3; ++k) {
            cap.positions.insert(cap.positions.end(), {p[k].x, p[k].y, p[k].z});
            cap.normals.insert(cap.normals.end(), {n[k].x, n[k].y, n[k].z});
            cap.colors.insert(cap.colors.end(), {255, 255, 255, a[k]});
        }
    };
    std::vector<Vector3> grid, normal;
    std::vector<unsigned char> fade;
    for (size_t fi = 0; fi < c.faceCount(); ++fi) {
        const int L = static_cast<int>(layout.faces[fi * 4 + 1]);
        const uint32_t skirts = layout.faces[fi * 4 + 2];
        const size_t side = static_cast<size_t>(L + 1);
        grid.resize(side * side), normal.resize(side * side), fade.resize(side * side);
        const Vector3 f0 = corner(c.faces, fi * 3), f1 = corner(c.faces, fi * 3 + 1), f2 = corner(c.faces, fi * 3 + 2);
        const Vector3 ab = Vector3Subtract(f1, f0), ac = Vector3Subtract(f2, f0);
        const Vector3 fn = Vector3Normalize(Vector3CrossProduct(ab, ac)), ta = Vector3Normalize(ab), tb = Vector3Normalize(Vector3CrossProduct(fn, ta));
        const auto base = [&](int i, int j) {
            return Vector3Add(f0, Vector3Add(Vector3Scale(ab, static_cast<float>(i) / static_cast<float>(L)), Vector3Scale(ac, static_cast<float>(j) / static_cast<float>(L))));
        };
        for (int i = 0; i <= L; ++i)
            for (int j = 0; i + j <= L; ++j) {
                const Vector3 p = base(i, j), r = raise(p);
                // Its normal from the snow's slope here: the raised surface a step along each way of the face.
                Vector3 n = Vector3Normalize(Vector3CrossProduct(Vector3Subtract(raise(Vector3Add(p, Vector3Scale(ta, 0.05f))), r),
                                                                 Vector3Subtract(raise(Vector3Add(p, Vector3Scale(tb, 0.05f))), r)));
                if (n.y < 0.0f) n = Vector3Negate(n);
                grid[static_cast<size_t>(i) * side + static_cast<size_t>(j)] = r, normal[static_cast<size_t>(i) * side + static_cast<size_t>(j)] = n;
                fade[static_cast<size_t>(i) * side + static_cast<size_t>(j)] = snowFadeByte(p, shape, drift);
            }
        const auto at = [&](int i, int j) { return grid[static_cast<size_t>(i) * side + static_cast<size_t>(j)]; };
        const auto nat = [&](int i, int j) { return normal[static_cast<size_t>(i) * side + static_cast<size_t>(j)]; };
        const auto fat = [&](int i, int j) { return fade[static_cast<size_t>(i) * side + static_cast<size_t>(j)]; };
        const Vector3 up{0, 1, 0};
        for (int i = 0; i < L; ++i)
            for (int j = 0; i + j < L; ++j) {
                tri({at(i, j), at(i + 1, j), at(i, j + 1)}, {nat(i, j), nat(i + 1, j), nat(i, j + 1)}, {fat(i, j), fat(i + 1, j), fat(i, j + 1)}, up);
                if (i + j < L - 1)
                    tri({at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)}, {nat(i + 1, j), nat(i + 1, j + 1), nat(i, j + 1)}, {fat(i + 1, j), fat(i + 1, j + 1), fat(i, j + 1)}, up);
            }
        // Skirts down to the surface along the outer edges (the snow's side, where it ends, facing out) and the seams
        // between chunks (hiding cracks where they're at different levels of detail).
        const Vector3 mid = Vector3Scale(Vector3Add(Vector3Add(f0, f1), f2), 1.0f / 3.0f);
        for (int e = 0; e < 3; ++e) {
            if (!(skirts & (1u << e))) continue;
            const auto onEdge = [&](int k) -> std::pair<int, int> { // grid point k of L along edge e
                return e == 0 ? std::pair{k, 0} : e == 1 ? std::pair{L - k, k} : std::pair{0, L - k};
            };
            for (int k = 0; k < L; ++k) {
                const auto [i0, j0] = onEdge(k);
                const auto [i1, j1] = onEdge(k + 1);
                const Vector3 t0 = at(i0, j0), t1 = at(i1, j1), b0 = base(i0, j0), b1 = base(i1, j1);
                const Vector3 away = Vector3Subtract(Vector3Scale(Vector3Add(b0, b1), 0.5f), mid);
                const float al = std::sqrt(away.x * away.x + away.z * away.z);
                const Vector3 n = al > 1e-6f ? Vector3{away.x / al, 0.0f, away.z / al} : up;
                const unsigned char a0 = fat(i0, j0), a1 = fat(i1, j1);
                tri({b0, b1, t1}, {n, n, n}, {a0, a1, a1}, away), tri({b0, t1, t0}, {n, n, n}, {a0, a1, a0}, away);
            }
        }
    }
    return cap;
}

} // namespace eng
