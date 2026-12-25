#include "engine/render/SnowCaps.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

#include <raymath.h>

namespace eng {

namespace {

/// A point to the millimetre: shared corners of neighbouring faces match exactly (edges, jitter).
struct Key {
    int32_t x, y, z;
    bool operator==(const Key&) const = default;
};
Key keyOf(Vector3 p) { // floor(v + 0.5), as snowcaps.comp does: the same rounding on both sides
    return {static_cast<int32_t>(std::floor(p.x * 1000.0f + 0.5f)), static_cast<int32_t>(std::floor(p.y * 1000.0f + 0.5f)),
            static_cast<int32_t>(std::floor(p.z * 1000.0f + 0.5f))};
}
/// 32-bit, so the compute shader computes the very same (snowcaps.comp: hash3).
uint32_t hash3(const Key& k) {
    uint32_t h = static_cast<uint32_t>(k.x) * 0x8da6b343u ^ static_cast<uint32_t>(k.y) * 0xd8163841u ^ static_cast<uint32_t>(k.z) * 0xcb1ab31fu;
    h ^= h >> 16, h *= 0x7feb352du, h ^= h >> 15, h *= 0x846ca68bu, h ^= h >> 16;
    return h;
}

struct EdgeKey {
    Key a, b;
    bool operator==(const EdgeKey&) const = default;
};
struct EdgeHash {
    size_t operator()(const EdgeKey& e) const noexcept { return static_cast<size_t>(hash3(e.a)) * 31u ^ hash3(e.b); }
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

Vector3 corner(const std::vector<float>& v, size_t i) { return {v[i * 4], v[i * 4 + 1], v[i * 4 + 2]}; }

} // namespace

float snowCapNoise(float x, float y, float z) noexcept { return static_cast<float>(hash3(keyOf({x, y, z})) & 0xFFFFFFu) / 16777215.0f; }

SnowCapInput prepareSnowCap(const Mesh& mesh, const Matrix& world, const SnowCapOptions& o) {
    SnowCapInput in;
    in.depth = o.depth, in.rim = o.rim;
    if (!mesh.vertices || mesh.triangleCount <= 0 || static_cast<size_t>(mesh.triangleCount) > o.maxTriangles || o.depth <= 0.0f) return in;
    const bool mirrored = MatrixDeterminant(world) < 0.0f; // a negative scale turns the winding inside out
    const auto vertex = [&](int i) {
        return Vector3Transform({mesh.vertices[i * 3], mesh.vertices[i * 3 + 1], mesh.vertices[i * 3 + 2]}, world);
    };
    std::vector<std::array<Vector3, 3>> faces;
    std::unordered_map<EdgeKey, int, EdgeHash> edgeUse;
    float longest = 0.0f;
    for (int t = 0; t < mesh.triangleCount; ++t) {
        std::array<int, 3> id{t * 3, t * 3 + 1, t * 3 + 2};
        if (mesh.indices) id = {mesh.indices[t * 3], mesh.indices[t * 3 + 1], mesh.indices[t * 3 + 2]};
        std::array<Vector3, 3> f{vertex(id[0]), vertex(id[1]), vertex(id[2])};
        if (mirrored) std::swap(f[1], f[2]);
        const Vector3 n = Vector3Normalize(Vector3CrossProduct(Vector3Subtract(f[1], f[0]), Vector3Subtract(f[2], f[0])));
        if (n.y < o.minUp) continue;
        faces.push_back(f);
        for (int e = 0; e < 3; ++e) {
            ++edgeUse[edgeOf(f[e], f[(e + 1) % 3])];
            longest = std::max(longest, Vector3Distance(f[e], f[(e + 1) % 3]));
        }
    }
    if (faces.empty()) return in;
    // One grid size for the whole mesh, so faces sharing an edge split it alike (no cracks between them).
    in.divisions = std::clamp(static_cast<int>(std::ceil(longest / std::max(o.spacing, 0.05f))), 1, std::max(o.maxDivisions, 1));
    Vector3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (const auto& f : faces) {
        uint32_t outerBits = 0;
        for (int e = 0; e < 3; ++e) {
            in.faces.insert(in.faces.end(), {f[e].x, f[e].y, f[e].z, 0.0f});
            lo = Vector3Min(lo, f[e]), hi = Vector3Max(hi, f[e]);
            if (edgeUse[edgeOf(f[e], f[(e + 1) % 3])] == 1) {
                outerBits |= 1u << e;
                const Vector3 b = f[(e + 1) % 3];
                in.outer.insert(in.outer.end(), {f[e].x, f[e].y, f[e].z, 0.0f, b.x, b.y, b.z, 0.0f});
            }
        }
        in.faceOuter.push_back(outerBits);
    }
    in.bounds = {lo, {hi.x, hi.y + o.depth * 1.2f, hi.z}}; // the most it stands: depth x 1.18 (the jitter)
    return in;
}

SnowCap buildSnowCap(const SnowCapInput& in) {
    SnowCap cap;
    if (in.faceCount() == 0 || in.depth <= 0.0f) return cap;
    const int L = in.divisions;
    const size_t outerCount = in.outer.size() / 8;
    const auto height = [&](Vector3 p) {
        float d = 1e9f;
        for (size_t s = 0; s < outerCount; ++s) d = std::min(d, distToSegment(p, corner(in.outer, s * 2), corner(in.outer, s * 2 + 1)));
        const float t = std::clamp(d / std::max(in.rim, 1e-3f), 0.0f, 1.0f);
        const float round = 0.55f + 0.45f * t * t * (3.0f - 2.0f * t);
        return in.depth * round * (0.82f + 0.36f * snowCapNoise(p.x, p.y, p.z)); // the jitter: facets once it's flat shaded
    };
    cap.positions.reserve(in.vertexCount() * 3);
    const auto tri = [&](Vector3 a, Vector3 b, Vector3 c, Vector3 outward) { // wound to face `outward`
        if (Vector3DotProduct(Vector3CrossProduct(Vector3Subtract(b, a), Vector3Subtract(c, a)), outward) < 0.0f) std::swap(b, c);
        for (const Vector3 p : {a, b, c}) cap.positions.insert(cap.positions.end(), {p.x, p.y, p.z});
    };
    std::vector<Vector3> grid(static_cast<size_t>((L + 1) * (L + 1)));
    const auto at = [&](int i, int j) -> Vector3& { return grid[static_cast<size_t>(i * (L + 1) + j)]; };
    for (size_t fi = 0; fi < in.faceCount(); ++fi) {
        const Vector3 f0 = corner(in.faces, fi * 3), f1 = corner(in.faces, fi * 3 + 1), f2 = corner(in.faces, fi * 3 + 2);
        const Vector3 ab = Vector3Subtract(f1, f0), ac = Vector3Subtract(f2, f0);
        const auto base = [&](int i, int j) {
            return Vector3Add(f0, Vector3Add(Vector3Scale(ab, static_cast<float>(i) / static_cast<float>(L)), Vector3Scale(ac, static_cast<float>(j) / static_cast<float>(L))));
        };
        for (int i = 0; i <= L; ++i)
            for (int j = 0; i + j <= L; ++j) {
                const Vector3 p = base(i, j);
                at(i, j) = {p.x, p.y + height(p), p.z};
            }
        const Vector3 up{0, 1, 0};
        for (int i = 0; i < L; ++i)
            for (int j = 0; i + j < L; ++j) {
                tri(at(i, j), at(i + 1, j), at(i, j + 1), up);
                if (i + j < L - 1) tri(at(i + 1, j), at(i + 1, j + 1), at(i, j + 1), up);
            }
        // Skirts down to the surface along the outer edges: the snow's side, where it ends.
        const Vector3 mid = Vector3Scale(Vector3Add(Vector3Add(f0, f1), f2), 1.0f / 3.0f);
        for (int e = 0; e < 3; ++e) {
            if (!(in.faceOuter[fi] & (1u << e))) continue;
            const auto onEdge = [&](int k) -> std::pair<int, int> { // grid point k of L along edge e
                return e == 0 ? std::pair{k, 0} : e == 1 ? std::pair{L - k, k} : std::pair{0, L - k};
            };
            for (int k = 0; k < L; ++k) {
                const auto [i0, j0] = onEdge(k);
                const auto [i1, j1] = onEdge(k + 1);
                const Vector3 t0 = at(i0, j0), t1 = at(i1, j1), b0 = base(i0, j0), b1 = base(i1, j1);
                const Vector3 out = Vector3Subtract(Vector3Scale(Vector3Add(b0, b1), 0.5f), mid);
                tri(b0, b1, t1, out), tri(b0, t1, t0, out);
            }
        }
    }
    cap.bounds = in.bounds;
    return cap;
}

} // namespace eng
