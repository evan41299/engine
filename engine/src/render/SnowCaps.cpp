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
    int64_t x, y, z;
    bool operator==(const Key&) const = default;
};
Key keyOf(Vector3 p) { return {std::llround(p.x * 1000.0), std::llround(p.y * 1000.0), std::llround(p.z * 1000.0)}; }
uint64_t mix(uint64_t h) {
    h ^= h >> 33, h *= 0xff51afd7ed558ccdull, h ^= h >> 33, h *= 0xc4ceb9fe1a85ec53ull;
    return h ^ (h >> 33);
}
uint64_t hashOf(const Key& k) { return mix(static_cast<uint64_t>(k.x) * 73856093u ^ mix(static_cast<uint64_t>(k.y) * 19349663u ^ static_cast<uint64_t>(k.z))); }
float noise01(Vector3 p) { return static_cast<float>(hashOf(keyOf(p)) & 0xFFFFFF) / 16777215.0f; }

struct EdgeKey {
    Key a, b;
    bool operator==(const EdgeKey&) const = default;
};
struct EdgeHash {
    size_t operator()(const EdgeKey& e) const noexcept { return static_cast<size_t>(hashOf(e.a) * 31 ^ hashOf(e.b)); }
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

} // namespace

SnowCap buildSnowCap(const Mesh& mesh, const Matrix& world, const SnowCapOptions& o) {
    SnowCap cap;
    if (!mesh.vertices || mesh.triangleCount <= 0 || static_cast<size_t>(mesh.triangleCount) > o.maxTriangles || o.depth <= 0.0f) return cap;
    const bool mirrored = MatrixDeterminant(world) < 0.0f; // a negative scale turns the winding inside out
    const auto vertex = [&](int i) {
        return Vector3Transform({mesh.vertices[i * 3], mesh.vertices[i * 3 + 1], mesh.vertices[i * 3 + 2]}, world);
    };

    // The faces that hold snow, and which of their edges are outer ones (not shared with another such face).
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
    if (faces.empty()) return cap;
    std::vector<std::array<Vector3, 2>> outer;
    for (const auto& f : faces)
        for (int e = 0; e < 3; ++e)
            if (edgeUse[edgeOf(f[e], f[(e + 1) % 3])] == 1) outer.push_back({f[e], f[(e + 1) % 3]});

    // One grid size for the whole mesh, so faces sharing an edge split it alike (no cracks between them).
    const int L = std::clamp(static_cast<int>(std::ceil(longest / std::max(o.spacing, 0.05f))), 1, std::max(o.maxDivisions, 1));
    const auto height = [&](Vector3 p) {
        float d = 1e9f;
        for (const auto& s : outer) d = std::min(d, distToSegment(p, s[0], s[1]));
        const float t = std::clamp(d / std::max(o.rim, 1e-3f), 0.0f, 1.0f);
        const float round = 0.55f + 0.45f * t * t * (3.0f - 2.0f * t);
        return o.depth * round * (0.82f + 0.36f * noise01(p)); // the jitter: facets once it's flat shaded
    };
    Vector3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    const auto emit = [&](Vector3 p) {
        cap.positions.insert(cap.positions.end(), {p.x, p.y, p.z});
        lo = Vector3Min(lo, p), hi = Vector3Max(hi, p);
    };
    const auto tri = [&](Vector3 a, Vector3 b, Vector3 c, Vector3 outward) { // wound to face `outward`
        if (Vector3DotProduct(Vector3CrossProduct(Vector3Subtract(b, a), Vector3Subtract(c, a)), outward) < 0.0f) std::swap(b, c);
        emit(a), emit(b), emit(c);
    };

    std::vector<Vector3> grid(static_cast<size_t>((L + 1) * (L + 1)));
    const auto at = [&](int i, int j) -> Vector3& { return grid[static_cast<size_t>(i * (L + 1) + j)]; };
    for (const auto& f : faces) {
        const Vector3 ab = Vector3Subtract(f[1], f[0]), ac = Vector3Subtract(f[2], f[0]);
        const auto base = [&](int i, int j) { return Vector3Add(f[0], Vector3Add(Vector3Scale(ab, static_cast<float>(i) / L), Vector3Scale(ac, static_cast<float>(j) / L))); };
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
        const Vector3 mid = Vector3Scale(Vector3Add(Vector3Add(f[0], f[1]), f[2]), 1.0f / 3.0f);
        for (int e = 0; e < 3; ++e) {
            if (edgeUse[edgeOf(f[e], f[(e + 1) % 3])] != 1) continue;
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
    cap.bounds = {lo, hi};
    return cap;
}

} // namespace eng
