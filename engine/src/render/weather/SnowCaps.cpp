#include "engine/render/weather/SnowCaps.hpp"

#include <algorithm>
#include <cmath>

#include <raymath.h>

namespace eng {

namespace {

// Everything here is mirrored by content/weather/shaders/snowtile.comp, operation for operation (mixes written out as
// a + (b - a) t), so both builders give the same snow from the same grid.

uint32_t hash3(int32_t x, int32_t y, int32_t z) {
    uint32_t h = static_cast<uint32_t>(x) * 0x8da6b343u ^ static_cast<uint32_t>(y) * 0xd8163841u ^ static_cast<uint32_t>(z) * 0xcb1ab31fu;
    h ^= h >> 16, h *= 0x7feb352du, h ^= h >> 15, h *= 0x846ca68bu, h ^= h >> 16;
    return h;
}
float hash01(int32_t x, int32_t y, int32_t z) { return static_cast<float>(hash3(x, y, z) & 0xFFFFFFu) / 16777215.0f; }
float lerp(float a, float b, float t) { return a + (b - a) * t; }
float smooth01(float t) { t = std::clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }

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

// Two points on one surface: their heights differ by no more than a steep slope would over the distance between them
// (else one's a drop off the other: an edge; steeper than ~30 degrees counts, snow slides off those anyway).
float cliffOf(float cell) { return std::max(0.15f, 0.6f * cell); }
bool same(float a, float b, float dist, float cliff) { return std::abs(b - a) <= cliff + 0.6f * dist; } // up to ~30 degrees: one surface

} // namespace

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
    f.top.assign(static_cast<size_t>(f.nx) * static_cast<size_t>(f.nz), -1e9f);
    for (const BoundingBox& b : obstacles) {
        const int ix0 = std::clamp(static_cast<int>(std::floor((b.min.x - x0) / f.cell)), 0, f.nx - 1), ix1 = std::clamp(static_cast<int>(std::floor((b.max.x - x0) / f.cell)), 0, f.nx - 1);
        const int iz0 = std::clamp(static_cast<int>(std::floor((b.min.z - z0) / f.cell)), 0, f.nz - 1), iz1 = std::clamp(static_cast<int>(std::floor((b.max.z - z0) / f.cell)), 0, f.nz - 1);
        for (int iz = iz0; iz <= iz1; ++iz)
            for (int ix = ix0; ix <= ix1; ++ix) {
                float& t = f.top[static_cast<size_t>(iz) * static_cast<size_t>(f.nx) + static_cast<size_t>(ix)];
                t = std::max(t, b.max.y);
            }
    }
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

int snowTileApron(const SnowShape& shape, float cell) noexcept {
    const float reach = std::max(shape.rim, shape.minSize * 0.5f);
    return std::clamp(static_cast<int>(std::ceil(reach / std::max(cell, 0.01f))) + 1, 2, 48);
}

void rasterSnowTops(SnowTileGrid& g, const float* t, size_t count) {
    const int side = g.side();
    if (static_cast<int>(g.top.size()) != side * side) g.reset();
    const float u0 = g.x0 - static_cast<float>(g.apron) * g.cell, v0 = g.z0 - static_cast<float>(g.apron) * g.cell;
    for (size_t k = 0; k < count; ++k, t += 9) {
        float u[3], v[3], h[3];
        for (int c = 0; c < 3; ++c) h[c] = t[c * 3 + 1], u[c] = t[c * 3] + g.slope.x * h[c], v[c] = t[c * 3 + 2] + g.slope.y * h[c];
        const float area = (u[1] - u[0]) * (v[2] - v[0]) - (v[1] - v[0]) * (u[2] - u[0]);
        if (std::abs(area) < 1e-10f) continue; // edge-on (a wall seen from above): its top edge comes from its other faces
        const int i0 = std::max(0, static_cast<int>(std::ceil((std::min({u[0], u[1], u[2]}) - u0) / g.cell)));
        const int i1 = std::min(side - 1, static_cast<int>(std::floor((std::max({u[0], u[1], u[2]}) - u0) / g.cell)));
        const int j0 = std::max(0, static_cast<int>(std::ceil((std::min({v[0], v[1], v[2]}) - v0) / g.cell)));
        const int j1 = std::min(side - 1, static_cast<int>(std::floor((std::max({v[0], v[1], v[2]}) - v0) / g.cell)));
        for (int j = j0; j <= j1; ++j)
            for (int i = i0; i <= i1; ++i) {
                const float pu = u0 + static_cast<float>(i) * g.cell, pv = v0 + static_cast<float>(j) * g.cell;
                const float w0 = ((u[1] - pu) * (v[2] - pv) - (v[1] - pv) * (u[2] - pu)) / area;
                const float w1 = ((u[2] - pu) * (v[0] - pv) - (v[2] - pv) * (u[0] - pu)) / area;
                const float w2 = 1.0f - w0 - w1;
                if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;
                float& top = g.top[static_cast<size_t>(j) * static_cast<size_t>(side) + static_cast<size_t>(i)];
                top = std::max(top, w0 * h[0] + w1 * h[1] + w2 * h[2]);
            }
    }
}

SnowCap buildSnowTile(const SnowTileGrid& g, const SnowShape& s, const DriftField& drift) {
    SnowCap cap;
    const int side = g.side(), n = g.n, a = g.apron;
    if (n < 1 || static_cast<int>(g.top.size()) != side * side) return cap;
    const auto idx = [side](int i, int j) { return static_cast<size_t>(j) * static_cast<size_t>(side) + static_cast<size_t>(i); };
    const auto H = [&](int i, int j) { return g.top[idx(i, j)]; };
    const auto valid = [&](int i, int j) { return i >= 0 && j >= 0 && i < side && j < side && H(i, j) > -1e8f; };
    const float cell = g.cell, cliff = cliffOf(cell);
    const int R = a - 1;

    // 1. Each point's distance to the edge of its surface (a drop, or nothing), up to R cells.
    std::vector<float> D(static_cast<size_t>(side) * static_cast<size_t>(side), 0.0f);
    for (int j = 0; j < side; ++j)
        for (int i = 0; i < side; ++i) {
            if (!valid(i, j)) continue;
            const float h = H(i, j);
            float best = static_cast<float>(R) * cell;
            for (int dj = -R; dj <= R; ++dj)
                for (int di = -R; di <= R; ++di) {
                    if (di == 0 && dj == 0) continue;
                    const int qi = i + di, qj = j + dj;
                    if (qi < 0 || qj < 0 || qi >= side || qj >= side) continue;
                    const float dist = std::sqrt(static_cast<float>(di * di + dj * dj)) * cell;
                    if (!valid(qi, qj) || !same(h, H(qi, qj), dist, cliff)) best = std::min(best, dist - cell); // 0 on its last point: the snow meets the surface there
                }
            D[idx(i, j)] = std::max(best, 0.0f);
        }

    // 2. The snow at each point, and how much it stands.
    std::vector<float> S(D.size(), 0.0f), F(D.size(), 0.0f);
    const int rm = s.minSize > 0.0f ? std::min(static_cast<int>(std::ceil(s.minSize * 0.5f / cell)), R) : 0;
    const float need = std::min(s.minSize * 0.5f, static_cast<float>(R) * cell) - 0.5f * cell;
    for (int j = 0; j < side; ++j)
        for (int i = 0; i < side; ++i) {
            if (!valid(i, j)) continue;
            const float h = H(i, j);
            float widest = D[idx(i, j)]; // Snow Min Size: is there a wide enough patch of this surface around it?
            for (int dj = -rm; dj <= rm; ++dj)
                for (int di = -rm; di <= rm; ++di) {
                    const int qi = i + di, qj = j + dj;
                    if (!valid(qi, qj)) continue;
                    const float dist = std::sqrt(static_cast<float>(di * di + dj * dj)) * cell;
                    if (same(h, H(qi, qj), dist, cliff)) widest = std::max(widest, D[idx(qi, qj)]);
                }
            const auto side1 = [&](int qi, int qj) { return valid(qi, qj) && same(h, H(qi, qj), cell, cliff) ? H(qi, qj) : h; };
            const float gx = (side1(i + 1, j) - side1(i - 1, j)) / (2.0f * cell), gz = (side1(i, j + 1) - side1(i, j - 1)) / (2.0f * cell);
            const float steep = 1.0f - smooth01((std::sqrt(gx * gx + gz * gz) - 0.7f) / 0.6f); // slides off past ~40-50 degrees
            const Vector3 w{g.x0 + static_cast<float>(i - a) * cell - g.slope.x * h, h, g.z0 + static_cast<float>(j - a) * cell - g.slope.y * h};
            const float t = std::clamp(D[idx(i, j)] / std::max(s.rim, 1e-3f), 0.0f, 1.0f), u = 1.0f - t;
            const float round = 1.0f - u * u * u; // a dome: steep at the edge, flat on top
            const float lump = 1.0f + s.lumps * (snowValueNoise(Vector3Scale(w, s.lumpScale)) - 0.5f) * 1.2f;
            const float snow = widest >= need ? s.depth * round * lump * (1.0f + driftAt(w, s, drift)) * steep : 0.0f;
            S[idx(i, j)] = snow, F[idx(i, j)] = smooth01(snow / std::max(s.depth * 0.4f, 1e-3f));
        }

    // 3. The mesh: two triangles a cell, then skirts along the border; degenerate where there's none.
    const size_t tris = snowTileTriangles(n);
    cap.positions.assign(tris * 9, 0.0f), cap.normals.assign(tris * 9, 0.0f), cap.colors.assign(tris * 12, 0);
    const auto pos = [&](int i, int j) {
        const float h = H(i, j);
        return Vector3{g.x0 + static_cast<float>(i - a) * cell - g.slope.x * h, h + S[idx(i, j)], g.z0 + static_cast<float>(j - a) * cell - g.slope.y * h};
    };
    const auto Y = [&](int i, int j) { return H(i, j) + S[idx(i, j)]; };
    const auto normal = [&](int i, int j) {
        const float h = H(i, j), y = Y(i, j);
        const auto at = [&](int qi, int qj) { return valid(qi, qj) && same(h, H(qi, qj), cell, cliff) ? Y(qi, qj) : y; };
        return Vector3Normalize({-(at(i + 1, j) - at(i - 1, j)) / (2.0f * cell), 1.0f, -(at(i, j + 1) - at(i, j - 1)) / (2.0f * cell)});
    };
    // Colour: red the snow's thickness there (0..2 m: how far it can sink when something presses in), alpha how much it
    // stands (dithered out where it thins).
    struct Col { unsigned char thick, alpha; };
    const auto col = [&](int i, int j) {
        return Col{static_cast<unsigned char>(std::clamp(S[idx(i, j)] * 0.5f, 0.0f, 1.0f) * 255.0f + 0.5f), static_cast<unsigned char>(F[idx(i, j)] * 255.0f + 0.5f)};
    };
    const auto put = [&](size_t slot, int k, Vector3 p, Vector3 nrm, Col c) {
        const size_t v = slot * 3 + static_cast<size_t>(k);
        cap.positions[v * 3] = p.x, cap.positions[v * 3 + 1] = p.y, cap.positions[v * 3 + 2] = p.z;
        cap.normals[v * 3] = nrm.x, cap.normals[v * 3 + 1] = nrm.y, cap.normals[v * 3 + 2] = nrm.z;
        cap.colors[v * 4] = c.thick, cap.colors[v * 4 + 1] = cap.colors[v * 4 + 2] = 255, cap.colors[v * 4 + 3] = c.alpha;
    };
    const auto none = [&](size_t slot) {
        for (int k = 0; k < 3; ++k) put(slot, k, {g.x0, 0.0f, g.z0}, {0.0f, 1.0f, 0.0f}, {0, 0});
    };
    const float diag = cell * 1.41421356f;
    for (int cj = 0; cj < n; ++cj)
        for (int ci = 0; ci < n; ++ci) {
            const int i = a + ci, j = a + cj;
            const size_t slot = (static_cast<size_t>(cj) * static_cast<size_t>(n) + static_cast<size_t>(ci)) * 2;
            bool ok = valid(i, j) && valid(i + 1, j) && valid(i, j + 1) && valid(i + 1, j + 1);
            if (ok) {
                const float h00 = H(i, j), h10 = H(i + 1, j), h01 = H(i, j + 1), h11 = H(i + 1, j + 1);
                ok = same(h00, h10, cell, cliff) && same(h00, h01, cell, cliff) && same(h00, h11, diag, cliff) && same(h10, h01, diag, cliff) &&
                     std::max({S[idx(i, j)], S[idx(i + 1, j)], S[idx(i, j + 1)], S[idx(i + 1, j + 1)]}) > 0.0f;
            }
            if (!ok) { none(slot), none(slot + 1); continue; }
            const int qi[4] = {i, i + 1, i, i + 1}, qj[4] = {j, j, j + 1, j + 1}; // 00 10 01 11
            const int order[6] = {0, 3, 1, 0, 2, 3};                                // (00 11 10) (00 01 11): facing up
            for (int k = 0; k < 6; ++k) {
                const int c = order[k];
                put(slot + static_cast<size_t>(k / 3), k % 3, pos(qi[c], qj[c]), normal(qi[c], qj[c]), col(qi[c], qj[c]));
            }
        }
    const size_t skirts = static_cast<size_t>(n) * static_cast<size_t>(n) * 2;
    for (int sd = 0; sd < 4; ++sd)
        for (int m = 0; m < n; ++m) {
            const size_t slot = skirts + (static_cast<size_t>(sd) * static_cast<size_t>(n) + static_cast<size_t>(m)) * 2;
            int i0, j0, i1, j1;
            Vector3 out;
            if (sd < 2) i0 = a + m, i1 = a + m + 1, j0 = j1 = sd == 0 ? a : a + n, out = {0.0f, 0.0f, sd == 0 ? -1.0f : 1.0f};
            else j0 = a + m, j1 = a + m + 1, i0 = i1 = sd == 2 ? a : a + n, out = {sd == 2 ? -1.0f : 1.0f, 0.0f, 0.0f};
            if (!valid(i0, j0) || !valid(i1, j1) || !same(H(i0, j0), H(i1, j1), cell, cliff) || std::max(S[idx(i0, j0)], S[idx(i1, j1)]) <= 0.0f) {
                none(slot), none(slot + 1);
                continue;
            }
            const Vector3 t0 = pos(i0, j0), t1 = pos(i1, j1), b0{t0.x, H(i0, j0), t0.z}, b1{t1.x, H(i1, j1), t1.z};
            const Col c0 = col(i0, j0), c1 = col(i1, j1), g0{0, c0.alpha}, g1{0, c1.alpha}; // the skirt's foot: on the ground
            put(slot, 0, b0, out, g0), put(slot, 1, b1, out, g1), put(slot, 2, t1, out, c1);
            put(slot + 1, 0, b0, out, g0), put(slot + 1, 1, t1, out, c1), put(slot + 1, 2, t0, out, c0);
        }
    return cap;
}

} // namespace eng
