#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "engine/scene/TerrainSettings.hpp"

namespace eng {

namespace {

// ---- noise ------------------------------------------------------------------------------------
// Gradient noise with analytic derivatives (Quilez), from an integer hash: no tables to keep in sync,
// the same numbers everywhere. All math is float and step by step, so every machine agrees.

struct N3 {
    float v, dx, dz; // value (about -1..1) and its slope
};

uint32_t hash(int32_t x, int32_t z, uint32_t seed) {
    uint32_t h = seed * 0x9E3779B1u ^ static_cast<uint32_t>(x) * 0x85EBCA77u ^ static_cast<uint32_t>(z) * 0xC2B2AE3Du;
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

// 16 unit gradients spread around the circle.
constexpr std::array<float, 32> kGrad = [] {
    std::array<float, 32> g{};
    constexpr float c[16] = {1.0f, 0.92388f, 0.70711f, 0.38268f, 0.0f, -0.38268f, -0.70711f, -0.92388f,
                             -1.0f, -0.92388f, -0.70711f, -0.38268f, 0.0f, 0.38268f, 0.70711f, 0.92388f};
    for (int i = 0; i < 16; ++i) g[static_cast<size_t>(i) * 2] = c[i], g[static_cast<size_t>(i) * 2 + 1] = c[(i + 4) % 16];
    return g;
}();

N3 noise(float x, float z, uint32_t seed) {
    const float fx0 = std::floor(x), fz0 = std::floor(z);
    const auto ix = static_cast<int32_t>(fx0), iz = static_cast<int32_t>(fz0);
    const float fx = x - fx0, fz = z - fz0;
    const float ux = fx * fx * fx * (fx * (fx * 6.0f - 15.0f) + 10.0f), uz = fz * fz * fz * (fz * (fz * 6.0f - 15.0f) + 10.0f);
    const float dux = 30.0f * fx * fx * (fx * (fx - 2.0f) + 1.0f), duz = 30.0f * fz * fz * (fz * (fz - 2.0f) + 1.0f);
    const auto g = [&](int32_t ox, int32_t oz, float& gx, float& gz) {
        const size_t k = (hash(ix + ox, iz + oz, seed) & 15u) * 2;
        gx = kGrad[k], gz = kGrad[k + 1];
    };
    float ax, az, bx, bz, cx, cz, dx, dz;
    g(0, 0, ax, az), g(1, 0, bx, bz), g(0, 1, cx, cz), g(1, 1, dx, dz);
    const float va = ax * fx + az * fz, vb = bx * (fx - 1.0f) + bz * fz, vc = cx * fx + cz * (fz - 1.0f), vd = dx * (fx - 1.0f) + dz * (fz - 1.0f);
    const float k = va - vb - vc + vd;
    N3 n;
    n.v = va + ux * (vb - va) + uz * (vc - va) + ux * uz * k;
    n.dx = ax + ux * (bx - ax) + uz * (cx - ax) + ux * uz * (ax - bx - cx + dx) + dux * (uz * k + vb - va);
    n.dz = az + ux * (bz - az) + uz * (cz - az) + ux * uz * (az - bz - cz + dz) + duz * (ux * k + vc - va);
    n.v *= 1.41f, n.dx *= 1.41f, n.dz *= 1.41f; // about -1..1
    return n;
}

/// Plain fBm (no derivatives used): warping, canyon paths, coastlines.
float fbm(float x, float z, int octaves, uint32_t seed) {
    float sum = 0.0f, amp = 0.5f, norm = 0.0f;
    for (int i = 0; i < octaves; ++i) {
        sum += amp * noise(x, z, seed + static_cast<uint32_t>(i) * 7919u).v;
        norm += amp;
        const float rx = 1.6f * x - 1.2f * z, rz = 1.2f * x + 1.6f * z; // x2 and turned, so octaves don't line up
        x = rx + 17.3f, z = rz - 9.1f;
        amp *= 0.5f;
    }
    return sum / norm;
}

float smoothstep(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float offset(uint32_t seed, uint32_t i) { return static_cast<float>(hash(static_cast<int32_t>(i), 77, seed) & 0xFFFFu) * 0.0153f; } // 0..1000

} // namespace

float terrainHeight(const TerrainGenerator& g, float x, float z, float halfX, float halfZ) {
    const auto seed = static_cast<uint32_t>(g.seed);
    const float scale = std::max(g.scale, 1.0f);
    float px = x / scale + offset(seed, 1), pz = z / scale + offset(seed, 2);

    if (g.warp > 0.0f) { // domain warp: shapes twist instead of sitting on a grid
        const float qx = fbm(px * 0.5f + offset(seed, 3), pz * 0.5f, 3, seed + 101u);
        const float qz = fbm(px * 0.5f, pz * 0.5f + offset(seed, 4), 3, seed + 202u);
        px += g.warp * 1.5f * qx, pz += g.warp * 1.5f * qz;
    }

    // Detail layers. Erosion: the steeper the layers so far, the less the next ones add, so slopes
    // come out worn and valleys smooth while ridges keep their detail.
    float h = 0.0f, amp = 0.5f, norm = 0.0f, gx = 0.0f, gz = 0.0f;
    float ox = px, oz = pz;
    const int octaves = std::clamp(g.octaves, 1, 12);
    for (int i = 0; i < octaves; ++i) {
        N3 n = noise(ox, oz, seed + static_cast<uint32_t>(i) * 1013u);
        if (g.ridges > 0.0f) { // folded: sharp crests where the noise crosses zero
            const float r = 1.0f - std::abs(n.v);
            n.v += (r * r * 2.0f - 1.0f - n.v) * g.ridges;
            // The slope erosion reads stays the unfolded noise's: the folded one flips sign at every
            // crest, which would make erosion (and so the height) jump there.
        }
        gx += n.dx * amp, gz += n.dz * amp;
        h += amp * n.v / (1.0f + g.erosion * 4.0f * (gx * gx + gz * gz));
        norm += amp;
        amp *= std::clamp(g.roughness, 0.05f, 0.95f);
        const float rx = 1.6f * ox - 1.2f * oz, rz = 1.2f * ox + 1.6f * oz;
        ox = rx + 31.7f, oz = rz + 11.3f;
    }
    h = std::clamp(h / norm * 1.6f, -1.0f, 1.0f); // about -1..1

    if (g.valleys > 0.0f) { // canyons: winding lines where a second noise crosses zero, cut down to a floor
        const float c = std::abs(fbm(px * 0.6f + offset(seed, 5), pz * 0.6f + offset(seed, 6), 4, seed + 303u));
        const float w = std::max(g.valleyWidth, 0.005f);
        const float carve = 1.0f - smoothstep(w * 0.35f, w, c);
        h -= g.valleys * carve * (h + 1.0f) * 0.85f;
    }
    if (g.plateau > 0.0f) { // mesas: everything above a level is pressed flat, then stretched back up to 1
        const float top = 1.0f - 1.5f * std::clamp(g.plateau, 0.0f, 1.0f);
        if (h > top) h = top + (h - top) * (1.0f - g.plateau) * 0.15f;
        const float peak = top + (1.0f - top) * (1.0f - g.plateau) * 0.15f;
        h = -1.0f + (h + 1.0f) * 2.0f / std::max(peak + 1.0f, 0.05f);
    }
    if (g.terraces > 0.0f && g.terraceSteps > 0) { // flat steps with steep risers
        const float steps = static_cast<float>(g.terraceSteps);
        const float t = (h * 0.5f + 0.5f) * steps, k = std::floor(t);
        const float stepped = (k + smoothstep(0.7f, 1.0f, t - k)) / steps * 2.0f - 1.0f;
        h += (stepped - h) * g.terraces;
    }
    if (g.dunes > 0.0f) { // long ridges across the wind: a gentle windward rise, a steep slip face
        const float a = g.duneDirection * 0.0174533f, size = std::max(g.duneSize, 1.0f);
        const float u = (x * std::cos(a) + z * std::sin(a)) / size + 0.8f * fbm(x / (size * 5.0f), z / (size * 5.0f), 3, seed + 404u);
        const float f = u - std::floor(u);
        const float profile = f < 0.78f ? smoothstep(0.0f, 0.78f, f) : 1.0f - smoothstep(0.78f, 1.0f, f);
        const float strength = 0.6f + 0.4f * fbm(x / (size * 9.0f) + 3.1f, z / (size * 9.0f), 2, seed + 505u);
        h += (profile * 2.0f - 1.0f - h) * g.dunes * strength;
    }

    float height = g.baseHeight + h * g.height * 0.5f;
    if (g.island > 0.0f && halfX > 0.0f && halfZ > 0.0f) { // the edges sink below the sea, along a wobbly coast
        const float ex = x / halfX, ez = z / halfZ;
        const float e = std::sqrt(ex * ex + ez * ez) + 0.18f * fbm(x / 400.0f + offset(seed, 7), z / 400.0f, 4, seed + 606u);
        const float fall = smoothstep(0.45f, 0.95f, e) * std::clamp(g.island, 0.0f, 1.0f);
        height += (g.seaLevel - 0.25f * g.height - height) * fall;
    }
    return height;
}

std::span<const TerrainPreset> terrainPresets() {
    static const std::array<TerrainPreset, 8> kPresets = [] {
        std::array<TerrainPreset, 8> p{};
        TerrainGenerator g;
        TerrainLayers desert;
        desert.ground = TerrainLayers::Ground::Sand, desert.snowLine = 2.0f, desert.rockSlope = 42.0f;
        g.preset = "Hills";
        p[0] = {"Hills", "Rolling green hills", g, {}};

        g = {};
        g.preset = "Mountains", g.height = 600, g.baseHeight = 150, g.scale = 1500, g.octaves = 8, g.roughness = 0.52f;
        g.ridges = 0.75f, g.warp = 0.45f, g.erosion = 0.7f, g.seaLevel = -400;
        p[1] = {"Mountains", "Sharp ridges and worn slopes", g, {.snowLine = 0.68f}};

        g = {};
        g.preset = "Canyons", g.height = 160, g.scale = 1200, g.roughness = 0.45f, g.ridges = 0.0f, g.warp = 0.35f;
        g.erosion = 0.35f, g.valleys = 1.0f, g.valleyWidth = 0.08f, g.plateau = 0.55f, g.terraces = 0.45f, g.terraceSteps = 7;
        g.seaLevel = -500;
        p[2] = {"Canyons", "Flat tops cut by winding canyons", g, desert};

        g = {};
        g.preset = "Mesas", g.height = 140, g.scale = 900, g.roughness = 0.45f, g.ridges = 0.0f, g.warp = 0.5f, g.erosion = 0.3f;
        g.plateau = 0.85f, g.terraces = 0.7f, g.terraceSteps = 4, g.valleys = 0.35f, g.valleyWidth = 0.2f;
        g.seaLevel = -500;
        p[3] = {"Mesas", "Stepped table mountains", g, desert};

        g = {};
        g.preset = "Plains", g.height = 18, g.scale = 1200, g.octaves = 5, g.roughness = 0.42f, g.ridges = 0.0f, g.warp = 0.2f, g.erosion = 0.4f;
        g.seaLevel = -30;
        p[4] = {"Plains", "Almost flat, gently waving", g, {.snowLine = 2.0f}};

        g = {};
        g.preset = "Islands", g.height = 220, g.baseHeight = 40, g.scale = 700, g.ridges = 0.35f, g.warp = 0.4f, g.erosion = 0.55f;
        g.island = 1.0f, g.seaLevel = 0.0f;
        p[5] = {"Islands", "Land in the middle, sea at the edges", g, {.snowLine = 2.0f, .sandLine = 4.0f}};

        g = {};
        g.preset = "Dunes", g.height = 30, g.baseHeight = 5, g.scale = 1500, g.octaves = 4, g.roughness = 0.4f, g.ridges = 0.0f;
        g.warp = 0.3f, g.erosion = 0.2f, g.dunes = 1.0f, g.duneSize = 70;
        g.seaLevel = -500;
        TerrainLayers dunes = desert;
        dunes.rockSlope = 60.0f; // slip faces stay sand
        p[6] = {"Dunes", "Desert sand ridges", g, dunes};

        g = {};
        g.preset = "Alpine Valleys", g.height = 700, g.baseHeight = 250, g.scale = 2000, g.octaves = 8, g.roughness = 0.5f;
        g.ridges = 0.55f, g.warp = 0.4f, g.erosion = 0.8f, g.valleys = 0.7f, g.valleyWidth = 0.3f;
        g.seaLevel = -300;
        p[7] = {"Alpine Valleys", "High peaks with broad valleys between", g, {.snowLine = 0.62f}};
        return p;
    }();
    return kPresets;
}

bool applyTerrainPreset(TerrainGenerator& current, std::string_view preset) {
    for (const TerrainPreset& p : terrainPresets()) {
        if (p.name != preset) continue;
        const int seed = current.seed;
        current = p.generator;
        current.seed = seed;
        return true;
    }
    return false;
}

bool applyTerrainPreset(TerrainSettings& current, std::string_view preset) {
    if (!applyTerrainPreset(current.generator, preset)) return false;
    for (const TerrainPreset& p : terrainPresets())
        if (p.name == preset) current.layers = p.layers;
    return true;
}

} // namespace eng
