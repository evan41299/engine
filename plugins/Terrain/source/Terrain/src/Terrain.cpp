#include "terrain/Terrain.hpp"
#include "engine/gfx/Gfx.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

#include <raymath.h>

#include "engine/core/Jobs.hpp"
#include "engine/core/Profiler.hpp"

namespace eng {

namespace {

Jobs* gJobs = nullptr;

using Clock = std::chrono::steady_clock;

constexpr int kChunkSamples = 64; // a near chunk: 64 x 64 cells at its finest
constexpr int kLevels = 4;        // near chunks: every 1st, 2nd, 4th or 8th sample
constexpr int kFarCells = 32;     // the far mesh of a tile: 32 x 32 cells
constexpr const char* kDefaultMaterial = "plugin:Terrain/materials/Terrain.material.glsl";

/// Runs f(i) for i in [0, n) on the workers (or here).
template <class F> void parallel(size_t n, F&& f) {
    if (n == 0) return;
    Jobs* jobs = gJobs ? gJobs : Jobs::shared();
    if (!jobs || !jobs->running() || n == 1) {
        for (size_t i = 0; i < n; ++i) f(i);
        return;
    }
    jobs->scheduler().parallel_for(0, static_cast<uint32_t>(n), 1, [&](uint32_t a, uint32_t b, quilt::TaskContext&) {
        for (uint32_t i = a; i < b; ++i) f(static_cast<size_t>(i));
    });
}

uint64_t mix(uint64_t h, uint64_t v) { return (h ^ v) * 0x100000001B3ull; }
template <class T> uint64_t mixValue(uint64_t h, const T& v) {
    uint64_t bits = 0;
    std::memcpy(&bits, &v, std::min(sizeof v, sizeof bits));
    return mix(h, bits);
}

float smooth(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

/// A mesh on the CPU, made on a worker; uploaded on the render thread.
struct GridMesh {
    std::vector<float> positions, normals, texcoords;
    std::vector<unsigned char> colors;
    std::vector<unsigned short> indices;
    Vector3 lo{}, hi{}; // local bounds (without skirts)
};

/// The raylib model of a GridMesh (GL: render thread). The CPU copies of the vertices go once
/// they're on the GPU (indices stay: the instancing path checks them).
Model upload(GridMesh&& g) {
    Mesh m{};
    m.vertexCount = static_cast<int>(g.positions.size() / 3);
    m.triangleCount = static_cast<int>(g.indices.size() / 3);
    const auto copy = [](const auto& v) {
        using T = typename std::decay_t<decltype(v)>::value_type;
        auto* p = static_cast<T*>(MemAlloc(static_cast<unsigned>(v.size() * sizeof(T))));
        std::memcpy(p, v.data(), v.size() * sizeof(T));
        return p;
    };
    m.vertices = copy(g.positions);
    m.normals = copy(g.normals);
    m.texcoords = copy(g.texcoords);
    m.colors = copy(g.colors);
    m.indices = copy(g.indices);
    gfx::uploadMesh(m, false);
    for (float** p : {&m.vertices, &m.normals, &m.texcoords}) MemFree(*p), *p = nullptr;
    MemFree(m.colors), m.colors = nullptr;
    return LoadModelFromMesh(m);
}

void unload(Model& m) {
    if (m.meshCount > 0) UnloadModel(m);
    m = Model{};
}

} // namespace

struct Terrain::Chunk {
    Model model{};
    int level = -1; // built at; -1 none
    uint64_t revision = 0;
    Vector3 center{}, extent{};
};

struct Terrain::Tile {
    TileKey key;
    std::vector<float> samples; // (res + 1)^2, row by row along z; empty until something needs them
    std::vector<Chunk> chunks;  // near meshes
    Model far{};
    bool farBuilt = false;
    uint64_t farRevision = 0;
    Vector3 center{}, extent{}; // world bounds (heights refined once a mesh is built)
    mutable Clock::time_point used{};
};

void Terrain::setDefaultJobs(Jobs* jobs) noexcept { gJobs = jobs; }

Terrain::Terrain() {
    renderer_.material = kDefaultMaterial;
    renderer_.isStatic = true;
    renderer_.castShadow = true;
}

Terrain::~Terrain() { releaseMeshes(); }

void Terrain::releaseMeshes() {
    if (!IsWindowReady()) { // no GL (tools, tests): nothing was uploaded
        for (auto& t : tiles_) t->chunks.assign(t->chunks.size(), Chunk{}), t->far = {}, t->farBuilt = false;
        return;
    }
    for (auto& t : tiles_) {
        for (Chunk& c : t->chunks) unload(c.model), c.level = -1;
        unload(t->far);
        t->farBuilt = false;
    }
}

void Terrain::configure(const TerrainSettings& s, float cellSize) {
    renderer_.material = s.material.empty() ? std::string(kDefaultMaterial) : s.material;
    const TerrainGenerator& g = s.generator;
    uint64_t shape = 0xcbf29ce484222325ull;
    for (const float v : {g.height, g.baseHeight, g.scale, g.roughness, g.ridges, g.warp, g.erosion, g.valleys, g.valleyWidth, g.plateau,
                          g.terraces, g.island, g.seaLevel, g.dunes, g.duneSize, g.duneDirection, cellSize})
        shape = mixValue(shape, v);
    for (const int v : {g.seed, g.octaves, g.terraceSteps, s.tilesX, s.tilesZ, s.resolution, s.enabled ? 1 : 0}) shape = mixValue(shape, v);
    const TerrainLayers& l = s.layers;
    uint64_t look = shape;
    for (const float v : {l.rockSlope, l.snowLine, l.sandLine, l.blend, static_cast<float>(l.ground)}) look = mixValue(look, v);
    const uint64_t oldLook = [&] {
        uint64_t h = shapeHash_;
        const TerrainLayers& o = settings_.layers;
        for (const float v : {o.rockSlope, o.snowLine, o.sandLine, o.blend, static_cast<float>(o.ground)}) h = mixValue(h, v);
        return h;
    }();
    const bool shapeChanged = shape != shapeHash_;
    const bool lookChanged = look != oldLook;
    settings_ = s;
    if (!shapeChanged && !lookChanged) return;
    releaseMeshes(); // colors or shape changed: every mesh is rebuilt from here
    if (!shapeChanged) return;

    shapeHash_ = shape;
    ++version_;
    cell_ = std::max(cellSize, 1.0f);
    res_ = std::clamp(std::bit_ceil(static_cast<unsigned>(std::max(s.resolution, 8))), 8u, 1024u);
    tilesX_ = s.enabled ? std::clamp(s.tilesX, 1, 64) : 0;
    tilesZ_ = s.enabled ? std::clamp(s.tilesZ, 1, 64) : 0;
    halfX_ = tilesX_ * cell_ * 0.5f;
    halfZ_ = tilesZ_ * cell_ * 0.5f;
    // What the samples can hold: generous, and the same for every tile (Box3D quantizes to it).
    minH_ = std::min(g.baseHeight - g.height, g.seaLevel - g.height * 0.5f) - 50.0f;
    maxH_ = g.baseHeight + g.height + 50.0f;
    tiles_.clear();
    tiles_.reserve(static_cast<size_t>(tilesX_ * tilesZ_));
    const int perSide = std::max(res_ / kChunkSamples, 1);
    for (int z = 0; z < tilesZ_; ++z)
        for (int x = 0; x < tilesX_; ++x) {
            auto t = std::make_unique<Tile>();
            t->key = {x, z};
            t->chunks.resize(static_cast<size_t>(perSide * perSide));
            const Vector2 o = origin(t->key);
            t->center = {o.x + cell_ * 0.5f, (minH_ + maxH_) * 0.5f, o.y + cell_ * 0.5f};
            t->extent = {cell_ * 0.5f, (maxH_ - minH_) * 0.5f, cell_ * 0.5f};
            tiles_.push_back(std::move(t));
        }
}

// ---- the shape -------------------------------------------------------------------------------

Vector2 Terrain::origin(TileKey t) const noexcept {
    // Aligned to the partition grid: tile x covers [(x - tilesX/2) * cell, ...).
    return {static_cast<float>(t.x - tilesX_ / 2) * cell_, static_cast<float>(t.z - tilesZ_ / 2) * cell_};
}

Terrain::TileKey Terrain::tileAt(float x, float z) const noexcept {
    return {static_cast<int>(std::floor(x / cell_)) + tilesX_ / 2, static_cast<int>(std::floor(z / cell_)) + tilesZ_ / 2};
}

bool Terrain::covers(float x, float z) const noexcept {
    if (!enabled()) return false;
    const Vector2 lo = origin({0, 0});
    return x >= lo.x && z >= lo.y && x <= lo.x + tilesX_ * cell_ && z <= lo.y + tilesZ_ * cell_;
}

Terrain::Tile& Terrain::tile(TileKey t) const { return *tiles_[static_cast<size_t>(t.z * tilesX_ + t.x)]; }

void Terrain::touch(Tile& t) const { t.used = Clock::now(); }

void Terrain::fill(Tile& t) const {
    const int n = res_ + 1;
    std::vector<float> s(static_cast<size_t>(n * n));
    const Vector2 o = origin(t.key);
    const float sp = spacing();
    // The generator is centred on the terrain (the island edge), not on the origin.
    const float cx = origin({0, 0}).x + halfX_, cz = origin({0, 0}).y + halfZ_;
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i)
            s[static_cast<size_t>(j * n + i)] = terrainHeight(settings_.generator, o.x + i * sp - cx, o.y + j * sp - cz, halfX_, halfZ_);
    t.samples = std::move(s);
}

const std::vector<float>& Terrain::heights(TileKey key) const {
    Tile& t = tile(key);
    if (t.samples.empty()) fill(t);
    touch(t);
    return t.samples;
}

void Terrain::generate(const std::vector<TileKey>& keys) const {
    std::vector<Tile*> todo;
    for (const TileKey k : keys)
        if (contains(k) && tile(k).samples.empty()) todo.push_back(&tile(k));
    ENG_PROFILE("Terrain Tiles");
    parallel(todo.size(), [&](size_t i) { fill(*todo[i]); });
    for (Tile* t : todo) touch(*t);
}

void Terrain::evict(float idleSeconds) const {
    const auto cutoff = Clock::now() - std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(idleSeconds));
    for (auto& t : tiles_)
        if (!t->samples.empty() && t->used < cutoff) std::vector<float>().swap(t->samples);
}

size_t Terrain::tilesInMemory() const noexcept {
    return static_cast<size_t>(std::ranges::count_if(tiles_, [](const auto& t) { return !t->samples.empty(); }));
}

float Terrain::sample(int gx, int gz) const {
    const int tx = std::clamp(gx / res_, 0, tilesX_ - 1), tz = std::clamp(gz / res_, 0, tilesZ_ - 1);
    const int i = gx - tx * res_, j = gz - tz * res_;
    if (i >= 0 && j >= 0 && i <= res_ && j <= res_) {
        const Tile& t = tile({tx, tz});
        if (!t.samples.empty()) return t.samples[static_cast<size_t>(j * (res_ + 1) + i)];
    }
    const float sp = spacing(); // generator coordinates are centred on the terrain (as in fill())
    return terrainHeight(settings_.generator, gx * sp - halfX_, gz * sp - halfZ_, halfX_, halfZ_);
}

float Terrain::height(float x, float z) const {
    if (!covers(x, z)) return 0.0f;
    const Vector2 lo = origin({0, 0});
    const float u = (x - lo.x) / spacing(), v = (z - lo.y) / spacing();
    const int total = res_ * tilesX_, totalZ = res_ * tilesZ_;
    const int gi = std::clamp(static_cast<int>(std::floor(u)), 0, total - 1), gj = std::clamp(static_cast<int>(std::floor(v)), 0, totalZ - 1);
    const float fu = std::clamp(u - static_cast<float>(gi), 0.0f, 1.0f), fv = std::clamp(v - static_cast<float>(gj), 0.0f, 1.0f);
    const TileKey k{std::min(gi / res_, tilesX_ - 1), std::min(gj / res_, tilesZ_ - 1)};
    const std::vector<float>& s = heights(k);
    const int i = gi - k.x * res_, j = gj - k.z * res_, n = res_ + 1;
    const float h11 = s[static_cast<size_t>(j * n + i)], h12 = s[static_cast<size_t>(j * n + i + 1)];
    const float h21 = s[static_cast<size_t>((j + 1) * n + i)], h22 = s[static_cast<size_t>((j + 1) * n + i + 1)];
    // Box3D's triangles: (11, 21, 12) below the diagonal, (22, 12, 21) above it
    if (fu + fv <= 1.0f) return h11 + fu * (h12 - h11) + fv * (h21 - h11);
    return h22 + (1.0f - fu) * (h21 - h22) + (1.0f - fv) * (h12 - h22);
}

Vector3 Terrain::normal(float x, float z) const {
    const float d = spacing() * 0.5f;
    const float hx = height(x + d, z) - height(x - d, z), hz = height(x, z + d) - height(x, z - d);
    return Vector3Normalize({-hx, 2.0f * d, -hz});
}

std::optional<Vector3> Terrain::raycast(Vector3 from, Vector3 direction, float maxDistance) const {
    if (!enabled()) return std::nullopt;
    const Vector3 d = Vector3Normalize(direction);
    // Clip to the terrain's box, then march at half a sample and refine the crossing by bisection.
    const Vector2 lo = origin({0, 0});
    const Vector3 bmin{lo.x, minH_, lo.y}, bmax{lo.x + tilesX_ * cell_, maxH_, lo.y + tilesZ_ * cell_};
    float t0 = 0.0f, t1 = maxDistance;
    for (int a = 0; a < 3; ++a) {
        const float o = (&from.x)[a], v = (&d.x)[a], mn = (&bmin.x)[a], mx = (&bmax.x)[a];
        if (std::abs(v) < 1e-8f) {
            if (o < mn || o > mx) return std::nullopt;
            continue;
        }
        float n = (mn - o) / v, f = (mx - o) / v;
        if (n > f) std::swap(n, f);
        t0 = std::max(t0, n), t1 = std::min(t1, f);
        if (t0 > t1) return std::nullopt;
    }
    const auto above = [&](float t) {
        const Vector3 p = Vector3Add(from, Vector3Scale(d, t));
        return p.y - height(p.x, p.z);
    };
    const float step = spacing() * 0.5f;
    float prev = t0, prevH = above(t0);
    if (prevH < 0.0f) return Vector3Add(from, Vector3Scale(d, t0)); // starts underground
    for (float t = t0 + step; t <= t1 + step; t += step) {
        const float tt = std::min(t, t1), h = above(tt);
        if (h <= 0.0f) {
            float a = prev, b = tt;
            for (int i = 0; i < 20; ++i) {
                const float m = (a + b) * 0.5f;
                (above(m) > 0.0f ? a : b) = m;
            }
            return Vector3Add(from, Vector3Scale(d, b));
        }
        prev = tt, prevH = h;
        if (tt >= t1) break;
    }
    return std::nullopt;
}

Color Terrain::layerWeights(float h, Vector3 n) const {
    const TerrainLayers& l = settings_.layers;
    const TerrainGenerator& g = settings_.generator;
    const float b = std::clamp(l.blend, 0.0f, 1.0f);
    const float slope = std::acos(std::clamp(n.y, -1.0f, 1.0f)) * RAD2DEG;
    const float rock = smooth(l.rockSlope - 1.0f - 8.0f * b, l.rockSlope + 1.0f + 8.0f * b, slope);
    const float relief = std::max(g.height, 1.0f);
    const float r = (h - (g.baseHeight - relief * 0.5f)) / relief;
    const float snow = smooth(l.snowLine - 0.005f - 0.06f * b, l.snowLine + 0.005f + 0.06f * b, r) * (1.0f - smooth(l.rockSlope * 0.6f, l.rockSlope, slope));
    const float sand = 1.0f - smooth(l.sandLine - 0.3f - 2.0f * b, l.sandLine + 0.3f + 2.0f * b, h - g.seaLevel);
    const float left = 1.0f - rock;
    float sn = snow * left, sa = sand * (left - sn), gr = std::max(left - sn - sa, 0.0f);
    if (l.ground == TerrainLayers::Ground::Sand) sa += gr, gr = 0.0f;
    const auto byte = [](float v) { return static_cast<unsigned char>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return {byte(gr), byte(rock), byte(sn), byte(sa)};
}

// ---- meshes ----------------------------------------------------------------------------------

namespace {

/// A (count x count) vertex grid with `step` samples between vertices, from height(i, j) (vertex
/// coordinates; i, j may go one outside for normals), plus skirts. Positions relative to the grid's
/// corner; `cell` meters between vertices.
template <class Height, class Weights>
GridMesh gridMesh(int count, float cell, float skirt, Vector2 worldCorner, Height&& height, Weights&& weights) {
    const int b = count + 2; // with a ring around it, for normals at the edges
    std::vector<float> h(static_cast<size_t>(b * b));
    for (int j = -1; j <= count; ++j)
        for (int i = -1; i <= count; ++i) h[static_cast<size_t>((j + 1) * b + (i + 1))] = height(i, j);
    const auto H = [&](int i, int j) { return h[static_cast<size_t>((j + 1) * b + (i + 1))]; };

    GridMesh g;
    const size_t verts = static_cast<size_t>(count * count + 4 * count);
    g.positions.reserve(verts * 3), g.normals.reserve(verts * 3), g.texcoords.reserve(verts * 2), g.colors.reserve(verts * 4);
    g.lo = {0.0f, 1e30f, 0.0f};
    g.hi = {cell * (count - 1), -1e30f, cell * (count - 1)};
    const auto vertex = [&](float x, float y, float z, Vector3 n, Color c) {
        g.positions.insert(g.positions.end(), {x, y, z});
        g.normals.insert(g.normals.end(), {n.x, n.y, n.z});
        g.texcoords.insert(g.texcoords.end(), {(worldCorner.x + x) * 0.125f, (worldCorner.y + z) * 0.125f});
        g.colors.insert(g.colors.end(), {c.r, c.g, c.b, c.a});
    };
    std::vector<Vector3> normals(static_cast<size_t>(count * count));
    for (int j = 0; j < count; ++j)
        for (int i = 0; i < count; ++i) {
            const float y = H(i, j);
            const Vector3 n = Vector3Normalize({H(i - 1, j) - H(i + 1, j), 2.0f * cell, H(i, j - 1) - H(i, j + 1)});
            normals[static_cast<size_t>(j * count + i)] = n;
            vertex(cell * i, y, cell * j, n, weights(y, n));
            g.lo.y = std::min(g.lo.y, y), g.hi.y = std::max(g.hi.y, y);
        }
    const auto at = [&](int i, int j) { return static_cast<unsigned short>(j * count + i); };
    for (int j = 0; j + 1 < count; ++j)
        for (int i = 0; i + 1 < count; ++i) // Box3D's split: (11, 21, 12) and (22, 12, 21)
            g.indices.insert(g.indices.end(), {at(i, j), at(i, j + 1), at(i + 1, j), at(i + 1, j + 1), at(i + 1, j), at(i, j + 1)});

    // Skirts: each edge's vertices again, lowered, joined to the edge by quads facing both ways.
    const auto edge = [&](auto&& index) {
        const auto first = static_cast<unsigned short>(g.positions.size() / 3);
        for (int k = 0; k < count; ++k) {
            const unsigned short v = index(k);
            const float* p = &g.positions[v * 3u];
            vertex(p[0], p[1] - skirt, p[2], normals[v], {g.colors[v * 4u], g.colors[v * 4u + 1], g.colors[v * 4u + 2], g.colors[v * 4u + 3]});
        }
        for (int k = 0; k + 1 < count; ++k) {
            const unsigned short a = index(k), c = index(k + 1);
            const auto a2 = static_cast<unsigned short>(first + k), c2 = static_cast<unsigned short>(first + k + 1);
            g.indices.insert(g.indices.end(), {a, c, a2, c, c2, a2, a, a2, c, c, a2, c2});
        }
    };
    edge([&](int k) { return at(k, 0); });
    edge([&](int k) { return at(k, count - 1); });
    edge([&](int k) { return at(0, k); });
    edge([&](int k) { return at(count - 1, k); });
    return g;
}

} // namespace

float Terrain::distanceTo(Vector3 center, Vector3 extent) const {
    float best = 1e30f;
    for (const Viewer& v : viewers_) {
        const float dx = std::max(std::abs(v.position.x - center.x) - extent.x, 0.0f);
        const float dy = std::max(std::abs(v.position.y - center.y) - extent.y, 0.0f);
        const float dz = std::max(std::abs(v.position.z - center.z) - extent.z, 0.0f);
        best = std::min(best, std::sqrt(dx * dx + dy * dy + dz * dz));
    }
    return best;
}

int Terrain::wantedLevel(const Tile& t, int cx, int cz) const {
    const Chunk& c = t.chunks[static_cast<size_t>(cz * std::max(res_ / kChunkSamples, 1) + cx)];
    const float d = distanceTo(c.level >= 0 ? c.center : t.center, c.level >= 0 ? c.extent : t.extent);
    const float detail = std::max(settings_.detailDistance, 50.0f);
    int want = kLevels - 1;
    for (int l = 0; l < kLevels - 1; ++l) {
        float edge = detail / static_cast<float>(1 << (kLevels - 1 - l)); // detail/8, /4, /2
        if (c.level >= 0 && c.level <= l) edge *= 1.15f; // keep the finer level a little longer: no flicker at the border
        if (d < edge) {
            want = l;
            break;
        }
    }
    return want;
}

void Terrain::prepareView(Vector3 viewer) {
    if (!enabled()) return;
    ENG_PROFILE("Terrain");
    // Viewers of the last moments: every view this frame (and a few frames back) counts.
    const auto now = Clock::now();
    std::erase_if(viewers_, [&](const Viewer& v) { return now - v.seen > std::chrono::milliseconds(300); });
    auto near = std::ranges::find_if(viewers_, [&](const Viewer& v) { return Vector3Distance(v.position, viewer) < 1.0f; });
    if (near != viewers_.end()) *near = {viewer, now};
    else viewers_.push_back({viewer, now});

    const float detail = std::max(settings_.detailDistance, 50.0f);
    const int perSide = std::max(res_ / kChunkSamples, 1);
    const int chunkSamples = res_ / perSide;
    const float sp = spacing();

    // Near tiles need their samples (generated together, on the workers).
    std::vector<TileKey> need;
    for (auto& t : tiles_)
        if (distanceTo(t->center, t->extent) < detail) need.push_back(t->key);
    generate(need);
    for (const TileKey k : need) touch(tile(k));

    // What to build this frame: the nearest few (CPU on the workers, uploads here).
    struct Job {
        Tile* tile;
        int cx = -1, cz = -1, level = 0; // cx < 0: the far mesh
        float distance = 0.0f;
        GridMesh mesh;
    };
    std::vector<Job> jobs;
    for (auto& tp : tiles_) {
        Tile& t = *tp;
        const float d = distanceTo(t.center, t.extent);
        if (d > settings_.viewDistance) continue;
        if (!t.farBuilt) jobs.push_back({&t, -1, -1, 0, d, {}});
        if (d >= detail) continue;
        for (int cz = 0; cz < perSide; ++cz)
            for (int cx = 0; cx < perSide; ++cx) {
                const int want = wantedLevel(t, cx, cz);
                if (t.chunks[static_cast<size_t>(cz * perSide + cx)].level != want) jobs.push_back({&t, cx, cz, want, d, {}});
            }
    }
    std::ranges::sort(jobs, {}, &Job::distance);
    if (jobs.size() > 48) jobs.resize(48); // a frame's worth: the rest follow next frames
    if (jobs.empty()) return evict(10.0f);

    const auto weights = [this](float y, Vector3 n) { return layerWeights(y, n); };
    parallel(jobs.size(), [&](size_t k) {
        Job& j = jobs[k];
        const TileKey key = j.tile->key;
        if (j.cx < 0) { // the far mesh: every (res / 32)th sample of the whole tile
            const int cells = std::min(kFarCells, res_), step = res_ / cells;
            const int gx0 = key.x * res_, gz0 = key.z * res_;
            j.mesh = gridMesh(cells + 1, sp * step, sp * step * 2.0f, origin(key),
                              [&](int i, int jj) { return sample(gx0 + i * step, gz0 + jj * step); }, weights);
        } else {
            const int step = 1 << j.level, count = chunkSamples / step + 1;
            const int gx0 = key.x * res_ + j.cx * chunkSamples, gz0 = key.z * res_ + j.cz * chunkSamples;
            const Vector2 o = origin(key);
            j.mesh = gridMesh(count, sp * step, sp * step * 1.5f + 0.5f, {o.x + j.cx * chunkSamples * sp, o.y + j.cz * chunkSamples * sp},
                              [&](int i, int jj) { return sample(gx0 + i * step, gz0 + jj * step); }, weights);
        }
    });
    ENG_PROFILE("Terrain Mesh Uploads");
    for (Job& j : jobs) {
        Tile& t = *j.tile;
        const Vector2 o = origin(t.key);
        if (j.cx < 0) {
            unload(t.far);
            const Vector3 lo = j.mesh.lo, hi = j.mesh.hi;
            t.far = upload(std::move(j.mesh));
            t.farBuilt = true;
            t.farRevision = ++builds_;
            t.center = {o.x + (lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, o.y + (lo.z + hi.z) * 0.5f}; // its real heights now
            t.extent = {(hi.x - lo.x) * 0.5f, std::max((hi.y - lo.y) * 0.5f, 0.5f), (hi.z - lo.z) * 0.5f};
        } else {
            Chunk& c = t.chunks[static_cast<size_t>(j.cz * perSide + j.cx)];
            unload(c.model);
            const Vector3 lo = j.mesh.lo, hi = j.mesh.hi;
            const float ox = o.x + j.cx * chunkSamples * sp, oz = o.y + j.cz * chunkSamples * sp;
            c.model = upload(std::move(j.mesh));
            c.level = j.level;
            c.revision = ++builds_;
            c.center = {ox + (lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, oz + (lo.z + hi.z) * 0.5f};
            c.extent = {(hi.x - lo.x) * 0.5f, std::max((hi.y - lo.y) * 0.5f, 0.5f), (hi.z - lo.z) * 0.5f};
        }
    }
    evict(10.0f);
}

void Terrain::draws(std::vector<ChunkDraw>& out) const {
    if (!enabled()) return;
    const float detail = std::max(settings_.detailDistance, 50.0f);
    const int perSide = std::max(res_ / kChunkSamples, 1);
    const int chunkSamples = res_ / perSide;
    const float sp = spacing();
    for (const auto& tp : tiles_) {
        const Tile& t = *tp;
        const float d = viewers_.empty() ? 0.0f : distanceTo(t.center, t.extent);
        if (d > settings_.viewDistance) continue;
        const Vector2 o = origin(t.key);
        const bool nearReady = d < detail && std::ranges::all_of(t.chunks, [](const Chunk& c) { return c.level >= 0; });
        if (nearReady) {
            for (int cz = 0; cz < perSide; ++cz)
                for (int cx = 0; cx < perSide; ++cx) {
                    const Chunk& c = t.chunks[static_cast<size_t>(cz * perSide + cx)];
                    out.push_back({&c.model, MatrixTranslate(o.x + cx * chunkSamples * sp, 0.0f, o.y + cz * chunkSamples * sp), c.center, c.extent, c.level, c.revision});
                }
        } else if (t.farBuilt) {
            out.push_back({&t.far, MatrixTranslate(o.x, 0.0f, o.y), t.center, t.extent, kLevels, t.farRevision});
        }
    }
}

void Terrain::appendTriangles(std::vector<Vector3>& vertices, std::vector<uint32_t>& indices, int maxTriangles) const {
    if (!enabled()) return;
    const int tiles = tilesX_ * tilesZ_;
    int cells = std::min(32, res_);
    while (cells > 2 && tiles * cells * cells * 2 > maxTriangles) cells /= 2;
    const int step = res_ / cells;
    const float sp = spacing();
    for (const auto& tp : tiles_) {
        const TileKey k = tp->key;
        const Vector2 o = origin(k);
        const auto first = static_cast<uint32_t>(vertices.size());
        for (int j = 0; j <= cells; ++j)
            for (int i = 0; i <= cells; ++i)
                vertices.push_back({o.x + i * step * sp, sample(k.x * res_ + i * step, k.z * res_ + j * step), o.y + j * step * sp});
        const auto at = [&](int i, int j) { return first + static_cast<uint32_t>(j * (cells + 1) + i); };
        for (int j = 0; j < cells; ++j)
            for (int i = 0; i < cells; ++i)
                indices.insert(indices.end(), {at(i, j), at(i, j + 1), at(i + 1, j), at(i + 1, j + 1), at(i + 1, j), at(i, j + 1)});
    }
}

} // namespace eng
