// LOD chain generation (meshoptimizer) on plain arrays: no GPU.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <set>

#include <engine/render/LodBuild.hpp>

namespace {

using namespace eng::lod;

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

/// A UV sphere like the ones modelling tools make: radius 1, a duplicated vertex column at the UV seam.
MeshData sphere(int rings, int sectors) {
    MeshData m;
    for (int r = 0; r <= rings; ++r)
        for (int s = 0; s <= sectors; ++s) {
            const float v = static_cast<float>(r) / static_cast<float>(rings), u = static_cast<float>(s) / static_cast<float>(sectors);
            const float th = v * std::numbers::pi_v<float>, ph = u * 2.0f * std::numbers::pi_v<float>;
            const float x = std::sin(th) * std::cos(ph), y = std::cos(th), z = std::sin(th) * std::sin(ph);
            m.positions.insert(m.positions.end(), {x, y, z});
            m.normals.insert(m.normals.end(), {x, y, z});
            m.texcoords.insert(m.texcoords.end(), {u, v});
            m.colors.insert(m.colors.end(), {200, 100, 50, 255});
        }
    const auto at = [&](int r, int s) { return static_cast<uint32_t>(r * (sectors + 1) + s); };
    for (int r = 0; r < rings; ++r)
        for (int s = 0; s < sectors; ++s) {
            if (r > 0) m.indices.insert(m.indices.end(), {at(r, s), at(r + 1, s), at(r, s + 1)});
            if (r < rings - 1) m.indices.insert(m.indices.end(), {at(r, s + 1), at(r + 1, s), at(r + 1, s + 1)});
        }
    return m;
}

bool wellFormed(const MeshData& m) {
    const size_t n = m.vertexCount();
    if (m.normals.size() != n * 3 || m.texcoords.size() != n * 2 || m.colors.size() != n * 4 || m.indices.size() % 3) return false;
    std::set<uint32_t> used(m.indices.begin(), m.indices.end());
    return !used.empty() && *used.rbegin() < n && used.size() == n; // in range, and no vertex left unused
}

float maxOffSphere(const MeshData& m) {
    float worst = 0;
    for (size_t v = 0; v < m.vertexCount(); ++v) {
        const float* p = &m.positions[v * 3];
        worst = std::max(worst, std::fabs(std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]) - 1.0f));
    }
    return worst;
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const MeshData lod0 = sphere(64, 96); // ~12k triangles
    const Settings settings;
    const auto t0 = std::chrono::steady_clock::now();
    const auto levels = build(lod0, settings);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("     LOD0 %zu tris", lod0.triangleCount());
    for (const Level& l : levels) std::printf(", %zu (err %.4f)", l.mesh.triangleCount(), l.error);
    std::printf("  in %.1f ms\n", ms);

    check(levels.size() == 3, "a 12k-triangle mesh gets 3 LODs");
    bool halving = true, budget = true, formed = true;
    size_t prev = lod0.triangleCount();
    float allowed = settings.error;
    for (const Level& l : levels) {
        const double ratio = static_cast<double>(l.mesh.triangleCount()) / static_cast<double>(prev);
        halving &= ratio > 0.4 && ratio < 0.65;
        budget &= l.error <= allowed * 1.001f;
        formed &= wellFormed(l.mesh);
        prev = l.mesh.triangleCount();
        allowed *= 2.0f;
    }
    check(halving, "each level has about half the triangles of the one before");
    check(budget, "each level stays within its error budget (1%, 2%, 4% of the mesh's size)");
    check(formed, "levels carry every attribute, and keep only the vertices they use");
    check(maxOffSphere(levels.back().mesh) < 0.1f, "the last level's vertices still sit on the sphere (within 10% of its radius)");

    check(build(sphere(4, 6), settings).empty(), "small meshes get no LODs");
    Settings tight = settings;
    tight.maxVertices = 1000;
    check(build(lod0, tight).size() < levels.size(), "levels stop where one wouldn't fit the vertex limit");

    // raylib's OBJ loader hands out triangle soup: index it, merging identical vertices.
    MeshData soup;
    for (const uint32_t i : lod0.indices) {
        soup.positions.insert(soup.positions.end(), &lod0.positions[i * 3], &lod0.positions[i * 3] + 3);
        soup.normals.insert(soup.normals.end(), &lod0.normals[i * 3], &lod0.normals[i * 3] + 3);
        soup.texcoords.insert(soup.texcoords.end(), &lod0.texcoords[i * 2], &lod0.texcoords[i * 2] + 2);
        soup.colors.insert(soup.colors.end(), &lod0.colors[i * 4], &lod0.colors[i * 4] + 4);
    }
    ensureIndexed(soup);
    check(soup.triangleCount() == lod0.triangleCount() && soup.vertexCount() <= lod0.vertexCount() && wellFormed(soup),
          "triangle soup gets an index buffer with shared vertices merged");

    MeshData tidy = lod0;
    optimize(tidy);
    check(tidy.triangleCount() == lod0.triangleCount() && wellFormed(tidy), "cache optimization keeps every triangle");

    std::vector<Level> back;
    const auto blob = serialize(levels);
    check(deserialize(blob, back) && back.size() == levels.size() && back[1].mesh == levels[1].mesh && back[2].error == levels[2].error,
          "a chain round-trips through the cache format");
    auto bad = blob;
    bad[0] ^= 0xFF;
    check(!deserialize(bad, back) && back.empty() && !deserialize(std::span(blob).first(blob.size() / 2), back),
          "a corrupt or truncated cache file is rejected");

    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
