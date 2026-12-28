#include "engine/render/weather/Weather.hpp"
#include "Particles.hpp"

#include <algorithm>
#include <chrono>
#include <array>
#include <cmath>

#include <raymath.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/core/Profiler.hpp"
#include "engine/gfx/Gfx.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/render/MaterialParams.hpp"
#include "engine/render/PostChain.hpp"
#include "engine/render/weather/SnowCaps.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

namespace {

constexpr int kShelterRes = 512;
constexpr float kShelterSize = 96.0f;   // m: the square around the camera roofs are known in
constexpr float kShelterAbove = 200.0f; // m above the camera the map looks down from (and as far below)
constexpr int kShelterUnit = 8, kMaskUnit = 9;
constexpr int kTrailRes = 512;          // the snow's trail map: texels a side (trail.glsl's kTrailRes)
constexpr float kTrailTexel = 0.125f;   // m a texel: 64 m around the camera

using namespace weather; // the particle tables (Particles.hpp)

// m/s: a raindrop's terminal speed (~9) times World Settings > Weather > Gravity.
float fallSpeed(const WeatherSettings& w) { return 9.0f * std::max(w.gravity, 0.05f); }
float snowFallSpeed(const WeatherSettings& w) { return 1.1f * std::max(w.gravity, 0.05f); } // a flake: ~1 m/s

template <class T> void uniform(const Shader& s, const char* name, const T& v, gfx::Uniform type) {
    gfx::setUniform(s, gfx::uniformLocation(s, name), &v, type);
}
void uniformInt(const Shader& s, const char* name, int v) { gfx::setUniform(s, gfx::uniformLocation(s, name), &v, gfx::Uniform::Int); }
Vector3 linear(Color c, float k) {
    return {material::toLinear(c.r / 255.0f) * k, material::toLinear(c.g / 255.0f) * k, material::toLinear(c.b / 255.0f) * k};
}

} // namespace

WeatherRenderer::~WeatherRenderer() { release(); }

void WeatherRenderer::releaseSnow() {
    for (auto& [k, t] : snowTiles_)
        if (t->built) UnloadModel(t->model);
    snowTiles_.clear(), snowSources_.clear(), snowDraws_.clear();
    drift_ = {};
    if (driftBuffer_) gfx::destroyBuffer(driftBuffer_), driftBuffer_ = 0;
    snowKey_ = 0, snowPending_ = snowTriangles_ = 0;
}

namespace {
constexpr float kTile = 8.0f; // m a side (fall space)
constexpr int kTopUnit = 14;  // the height grid, for the compute shader
int64_t tileKey(int ix, int iz) { return (static_cast<int64_t>(ix) << 32) ^ static_cast<int64_t>(static_cast<uint32_t>(iz)); }

/// A drawable mesh of `vertexCount` vertices: `positions`, `normals` and `colors` uploaded, or (null) buffers allocated
/// with nothing copied in, for a compute shader to fill (mesh.vboId[0], [2], [3]). No CPU copy kept: nothing reads it
/// (the draw has its own bounds).
Model snowModel(int vertexCount, const float* positions, const float* normals, const unsigned char* colors) {
    Mesh mesh{};
    mesh.vertexCount = vertexCount, mesh.triangleCount = vertexCount / 3;
    mesh.vertices = const_cast<float*>(positions), mesh.normals = const_cast<float*>(normals); // UploadMesh only reads them
    mesh.colors = const_cast<unsigned char*>(colors);
    UploadMesh(&mesh, false);
    if (!normals) gfx::addNormalStream(mesh), gfx::addColorStream(mesh);
    mesh.vertices = mesh.normals = nullptr, mesh.colors = nullptr;
    return LoadModelFromMesh(mesh);
}

/// A box in the world seen along the falling snow (fall space: x + slope.x y, z + slope.y y).
Rectangle footprint(const BoundingBox& b, Vector2 slope) {
    const float u0 = b.min.x + std::min(slope.x * b.min.y, slope.x * b.max.y), u1 = b.max.x + std::max(slope.x * b.min.y, slope.x * b.max.y);
    const float v0 = b.min.z + std::min(slope.y * b.min.y, slope.y * b.max.y), v1 = b.max.z + std::max(slope.y * b.min.y, slope.y * b.max.y);
    return {u0, v0, u1 - u0, v1 - v0};
}
bool overlaps(const Rectangle& a, const Rectangle& b) { return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height; }
} // namespace

void WeatherRenderer::setSnowBuilder(SnowBuilder b) noexcept {
    if (b != snowBuilder_) snowBuilder_ = b, snowKey_ = 0; // rebuilt the next prepare()
}

void WeatherRenderer::setSnowDetail(const SnowDetail& d) noexcept {
    if (d.spacing != snowDetail_.spacing || d.minSize != snowDetail_.minSize) snowKey_ = 0; // every tile built again
    snowDetail_ = d;                                                                         // levels re-picked next frame
}

bool WeatherRenderer::computeReady() {
    if (snowComputeTried_) return snowCompute_ != 0;
    snowComputeTried_ = true;
    if (!gfx::caps().compute) return false;
    const shader::Reader read = [this](const std::string& key) { return materials_.read(key); };
    const auto cs = shader::preprocess("engine:weather/shaders/snowtile.comp", read, shader::Dialect::Compute);
    if (cs.problems.empty()) snowCompute_ = gfx::loadComputeProgram(cs.code.c_str());
    if (!snowCompute_) TraceLog(LOG_WARNING, "WEATHER: snowtile.comp didn't build: raised snow on the CPU");
    return snowCompute_ != 0;
}

SnowTileGrid WeatherRenderer::tileGrid(const TileState& t, int lod) const {
    SnowTileGrid g;
    const float want = std::max(snowDetail_.spacing, 0.05f) * static_cast<float>(1 << lod);
    g.n = std::clamp(static_cast<int>(std::lround(kTile / want)), 1, 128);
    g.cell = kTile / static_cast<float>(g.n);
    g.x0 = static_cast<float>(t.ix) * kTile, g.z0 = static_cast<float>(t.iz) * kTile;
    g.apron = snowTileApron(snowShape_, g.cell), g.slope = snowShape_.slope;
    return g;
}

unsigned WeatherRenderer::topTarget(int side) {
    RenderTexture2D& target = topTargets_[side];
    if (!target.id) target = makeTarget(side, side, PIXELFORMAT_UNCOMPRESSED_R32, true); // read with texelFetch only
    return target.id;
}

void WeatherRenderer::tileTops(const TileState& t, SnowTileGrid& g, bool gpu) {
    const int side = g.side();
    const float u0 = g.x0 - static_cast<float>(g.apron) * g.cell, v0 = g.z0 - static_cast<float>(g.apron) * g.cell;
    if (!gpu) { // the CPU: the triangles of every static mesh over the tile, rasterized
        g.reset();
        std::vector<float> tris;
        for (const uint64_t key : t.sources) {
            const auto it = snowSources_.find(key);
            if (it == snowSources_.end()) continue;
            const SourceState& s = it->second;
            for (int m = 0; m < s.model->meshCount; ++m) {
                const Mesh& mesh = s.model->meshes[m];
                if (!mesh.vertices) continue;
                const int count = mesh.indices ? mesh.triangleCount * 3 : mesh.vertexCount;
                tris.clear();
                for (int v = 0; v < count; ++v) {
                    const int k = mesh.indices ? mesh.indices[v] : v;
                    const Vector3 p = Vector3Transform({mesh.vertices[k * 3], mesh.vertices[k * 3 + 1], mesh.vertices[k * 3 + 2]}, s.matrix);
                    tris.insert(tris.end(), {p.x, p.y, p.z});
                }
                rasterSnowTops(g, tris.data(), tris.size() / 9);
            }
        }
        return;
    }
    // The GPU: the meshes drawn from above along the falling snow (like the shelter map), each texel the height of the
    // first surface on its path; texel centres on the grid's points.
    topTarget(side);
    BeginTextureMode(topTargets_[side]);
    gfx::clearFloat(-1e9f);
    gfx::flush();
    const float top = t.high + 1.0f;
    const Matrix view{1, g.slope.x, 0, 0, 0, g.slope.y, 1, 0, 0, 1, 0, -top, 0, 0, 0, 1};
    const float half = g.cell * 0.5f, size = static_cast<float>(side) * g.cell;
    gfx::setProjectionMatrix(MatrixOrtho(u0 - half, u0 - half + size, v0 - half, v0 - half + size, 0.0, std::max(t.high - t.low, 1.0f) + 2.0f));
    gfx::setViewMatrix(view);
    gfx::setBlending(false);
    gfx::setCulling(false);
    gfx::setDepthTest(true);
    static std::array<MaterialMap, 12> maps{};
    Material mat{snowTop_, maps.data(), {}};
    for (const uint64_t key : t.sources)
        if (const auto it = snowSources_.find(key); it != snowSources_.end())
            for (int m = 0; m < it->second.model->meshCount; ++m) gfx::drawMesh(it->second.model->meshes[m], mat, it->second.matrix);
    gfx::setCulling(true);
    gfx::setDepthTest(false);
    gfx::setBlending(true);
    EndTextureMode();
}

Model WeatherRenderer::runTileCompute(const SnowTileGrid& g, unsigned topTexture, const SnowShape& s) {
    const size_t tris = snowTileTriangles(g.n), points = static_cast<size_t>(g.side()) * static_cast<size_t>(g.side());
    Model out = snowModel(static_cast<int>(tris * 3), nullptr, nullptr, nullptr);
    const unsigned dist = gfx::createStorageBuffer(nullptr, points * sizeof(float)), snow = gfx::createStorageBuffer(nullptr, points * 2 * sizeof(float));
    const unsigned p = snowCompute_;
    const auto i = [p](const char* name, int v) { gfx::setUniformInt(p, gfx::uniformLocation(p, name), v); };
    const auto f = [p](const char* name, float v) { gfx::setUniformFloat(p, gfx::uniformLocation(p, name), v); };
    i("n", g.n), i("apron", g.apron), f("cell", g.cell), f("x0", g.x0), f("z0", g.z0), f("slopeX", g.slope.x), f("slopeZ", g.slope.y);
    f("depth", s.depth), f("rim", s.rim), f("lumps", s.lumps), f("lumpScale", s.lumpScale), f("drifts", s.drifts), f("windX", s.wind.x), f("windZ", s.wind.y);
    f("minSize", s.minSize);
    f("driftX", drift_.originX), f("driftZ", drift_.originZ), f("driftCell", drift_.cell), i("driftNx", drift_.nx), i("driftNz", drift_.nz);
    gfx::bindTexture(kTopUnit, topTexture);
    i("topTex", kTopUnit);
    gfx::bindStorageBuffer(1, dist), gfx::bindStorageBuffer(2, snow), gfx::bindStorageBuffer(4, driftBuffer_);
    gfx::bindStorageBuffer(3, out.meshes[0].vboId[0]), gfx::bindStorageBuffer(5, out.meshes[0].vboId[2]), gfx::bindStorageBuffer(6, out.meshes[0].vboId[3]);
    gfx::useProgram(p);
    for (int pass = 0; pass < 3; ++pass) {
        i("pass", pass);
        gfx::dispatchCompute(static_cast<unsigned>(((pass < 2 ? points : tris) + 63) / 64));
        gfx::memoryBarrier(gfx::Barrier::Storage); // each pass reads the last's
    }
    gfx::useProgram(0);
    for (int b = 1; b < 7; ++b) gfx::bindStorageBuffer(b, 0);
    gfx::bindTexture(kTopUnit, 0);
    snowScratch_.insert(snowScratch_.end(), {dist, snow}); // freed after the frame's dispatches
    return out;
}

Model WeatherRenderer::buildTile(const TileState& t, int lod, bool gpu) {
    SnowTileGrid g = tileGrid(t, lod);
    tileTops(t, g, gpu);
    if (gpu) return runTileCompute(g, topTargets_[g.side()].texture.id, snowShape_);
    const SnowCap cap = buildSnowTile(g, snowShape_, drift_);
    return snowModel(static_cast<int>(cap.positions.size() / 3), cap.positions.data(), cap.normals.data(), cap.colors.data());
}

SnowCap WeatherRenderer::buildTileForTest(const SnowTileGrid& g, const SnowShape& s, const DriftField& d, bool gpu) {
    if (!gpu || !computeReady()) return buildSnowTile(g, s, d);
    const DriftField keep = drift_;
    drift_ = d;
    const unsigned field = d.top.empty() ? 0 : gfx::createStorageBuffer(d.top.data(), d.top.size() * sizeof(float));
    const unsigned saved = driftBuffer_;
    driftBuffer_ = field;
    const Image grid{const_cast<float*>(g.top.data()), g.side(), g.side(), 1, PIXELFORMAT_UNCOMPRESSED_R32};
    Texture2D tex = LoadTextureFromImage(grid);
    Model m = runTileCompute(g, tex.id, s);
    gfx::memoryBarrier(gfx::Barrier::BufferUpdate);
    SnowCap cap;
    const size_t verts = static_cast<size_t>(m.meshes[0].vertexCount);
    cap.positions.resize(verts * 3), cap.normals.resize(verts * 3), cap.colors.resize(verts * 4);
    gfx::readStorageBuffer(m.meshes[0].vboId[0], cap.positions.data(), cap.positions.size() * sizeof(float));
    gfx::readStorageBuffer(m.meshes[0].vboId[2], cap.normals.data(), cap.normals.size() * sizeof(float));
    gfx::readStorageBuffer(m.meshes[0].vboId[3], cap.colors.data(), cap.colors.size());
    UnloadModel(m), UnloadTexture(tex);
    for (const unsigned b : snowScratch_) gfx::destroyBuffer(b);
    snowScratch_.clear();
    if (field) gfx::destroyBuffer(field);
    driftBuffer_ = saved, drift_ = keep;
    return cap;
}

SnowTileGrid WeatherRenderer::tileTopsForTest(int ix, int iz, int lod, bool gpu) {
    const auto it = snowTiles_.find(tileKey(ix, iz));
    if (it == snowTiles_.end()) return {};
    SnowTileGrid g = tileGrid(*it->second, lod);
    tileTops(*it->second, g, gpu);
    if (gpu) {
        Image img = LoadImageFromTexture(topTargets_[g.side()].texture);
        g.top.assign(static_cast<const float*>(img.data), static_cast<const float*>(img.data) + static_cast<size_t>(g.side()) * static_cast<size_t>(g.side()));
        UnloadImage(img);
    }
    return g;
}

std::vector<float> WeatherRenderer::readSnowVertices(size_t draw, bool normals) const {
    if (draw >= snowDraws_.size()) return {};
    const Mesh& m = snowDraws_[draw].model->meshes[0];
    std::vector<float> v(static_cast<size_t>(m.vertexCount) * 3);
    gfx::memoryBarrier(gfx::Barrier::BufferUpdate);
    gfx::readStorageBuffer(m.vboId[normals ? 2 : 0], v.data(), v.size() * sizeof(float));
    return v;
}

void WeatherRenderer::updateSnow(const Scene& scene, const Camera3D& camera, const SnowShape& shapeIn) {
    if (shapeIn.depth < 0.005f) return releaseSnow();
    SnowShape shape = shapeIn;
    shape.minSize = snowDetail_.minSize;
    // What builds it (the builder, its spacing, Snow Min Size, the slant it's seen along, the edge's rim): any change,
    // all tiles rebuilt from scratch. Its shape alone (depth as it piles up, lumps, drifts, wind): the same tiles
    // rebuilt in place, nearest first a few ms a frame, the old snow drawn until each is done (never stalls or blanks).
    uint64_t key = 1469598103934665603ull, look = key;
    const auto fold = [](uint64_t& k, uint64_t v) { k = (k ^ v) * 0x100000001b3ull; };
    fold(key, static_cast<uint64_t>(snowBuilder_));
    for (const float v : {shape.minSize, shape.rim, std::round(shape.slope.x * 50.0f), std::round(shape.slope.y * 50.0f)}) fold(key, std::hash<float>{}(v));
    for (const float v : {shape.depth, shape.lumpScale, shape.lumps, shape.drifts, std::round(shape.wind.x * 4.0f), std::round(shape.wind.y * 4.0f)}) fold(look, std::hash<float>{}(v));
    if (key == snowKey_ && look != snowLook_) {
        snowShape_ = shape, snowLook_ = look;
        for (auto& [k, t] : snowTiles_)
            if (t->built > 0) t->built = -t->built; // marked: rebuilt, still drawn until then
        if (lastSnowBuild_.done) lastSnowBuild_ = {snowGpu_};
    }
    if (key != snowKey_) {
        releaseSnow();
        snowKey_ = key, snowLook_ = look, snowShape_ = shape;
        snowRenderer_.material = "engine:weather/materials/Snow.material.glsl";
        snowRenderer_.tint = WHITE, snowRenderer_.castShadow = true;
        snowRenderer_.isStatic = false; // its levels of detail change as the camera moves: not for the cached far shadow map
        snowGpu_ = snowBuilder_ != SnowBuilder::Cpu && computeReady() && snowTop_.id;
        lastSnowBuild_ = {snowGpu_};
    }

    // What it stands on: every static mesh that casts a shadow (what doesn't, doesn't hold snow either), kept by its
    // model and where it is. Something new, moved or gone (an edit, a partition cell loading or put away): only the
    // tiles within reach of it (its rounding, Snow Min Size, its drifts) rebuilt.
    const auto& reg = scene.registry();
    for (auto& [k, s] : snowSources_) s.seen = false;
    std::vector<BoundingBox> changed;
    for (auto [e, mr, tr] : reg.view<const MeshRenderer, const TransformComponent>(entt::exclude<Inactive, Hidden>).each()) {
        if (!mr.isStatic || !mr.castShadow) continue;
        if (const auto* body = reg.try_get<RigidBody>(e); body && body->type != BodyType::Static) continue; // pushed around: not baked in
        const Model* model = scene.assets().get(mr.model);
        if (!model) continue;
        const Matrix m = meshMatrix(*model, mr, hierarchy::worldMatrix(reg, e));
        uint64_t k = 1469598103934665603ull;
        fold(k, reinterpret_cast<uintptr_t>(model));
        for (const float v : {m.m0, m.m1, m.m2, m.m4, m.m5, m.m6, m.m8, m.m9, m.m10, m.m12, m.m13, m.m14}) fold(k, std::hash<float>{}(v));
        auto [it, fresh] = snowSources_.try_emplace(k);
        it->second.seen = true;
        if (!fresh) continue;
        const BoundingBox b = meshBounds(*model);
        BoundingBox w{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        for (int c = 0; c < 8; ++c) {
            const Vector3 p = Vector3Transform({c & 1 ? b.max.x : b.min.x, c & 2 ? b.max.y : b.min.y, c & 4 ? b.max.z : b.min.z}, m);
            w = {Vector3Min(w.min, p), Vector3Max(w.max, p)};
        }
        it->second.model = model, it->second.matrix = m, it->second.world = w;
        changed.push_back(w);
    }
    for (auto it = snowSources_.begin(); it != snowSources_.end();)
        if (!it->second.seen) changed.push_back(it->second.world), it = snowSources_.erase(it);
        else ++it;
    if (!changed.empty()) {
        ENG_PROFILE("Snow Tiles");
        const auto start = std::chrono::steady_clock::now();
        std::vector<BoundingBox> obstacles;
        obstacles.reserve(snowSources_.size());
        for (const auto& [k, s] : snowSources_) obstacles.push_back(s.world);
        drift_ = buildDriftField(obstacles);
        if (driftBuffer_) gfx::destroyBuffer(driftBuffer_), driftBuffer_ = 0;
        if (snowGpu_ && !drift_.top.empty()) driftBuffer_ = gfx::createStorageBuffer(drift_.top.data(), drift_.top.size() * sizeof(float));
        // Which tiles there are, and what's over each (and its apron, at the finest cells: the widest it gets).
        const float apron = static_cast<float>(snowTileApron(shape, std::max(snowDetail_.spacing, 0.05f))) * std::max(snowDetail_.spacing, 0.05f) + 0.5f;
        for (auto& [k, t] : snowTiles_) t->seen = false, t->sources.clear(), t->low = 1e30f, t->high = -1e30f;
        for (const auto& [k, s] : snowSources_) {
            const Rectangle f = footprint(s.world, shape.slope);
            for (int iz = static_cast<int>(std::floor((f.y - apron) / kTile)); iz <= static_cast<int>(std::floor((f.y + f.height + apron) / kTile)); ++iz)
                for (int ix = static_cast<int>(std::floor((f.x - apron) / kTile)); ix <= static_cast<int>(std::floor((f.x + f.width + apron) / kTile)); ++ix) {
                    auto& slot = snowTiles_[tileKey(ix, iz)];
                    if (!slot) slot = std::make_unique<TileState>(), slot->ix = ix, slot->iz = iz;
                    TileState& t = *slot;
                    t.seen = true, t.sources.push_back(k), t.low = std::min(t.low, s.world.min.y), t.high = std::max(t.high, s.world.max.y);
                }
        }
        // Tiles near a change: built again (drifts reach ~4 m downwind of what changed).
        const float reach = apron + 4.5f;
        for (auto it = snowTiles_.begin(); it != snowTiles_.end();) {
            TileState& t = *it->second;
            if (!t.seen) { // nothing over it any more
                if (t.built) UnloadModel(t.model);
                it = snowTiles_.erase(it);
                continue;
            }
            const Rectangle r{static_cast<float>(t.ix) * kTile - reach, static_cast<float>(t.iz) * kTile - reach, kTile + 2.0f * reach, kTile + 2.0f * reach};
            if (t.built > 0)
                for (const BoundingBox& b : changed)
                    if (overlaps(r, footprint(b, shape.slope))) { t.built = -t.built; break; }
            ++it;
        }
        if (lastSnowBuild_.done) lastSnowBuild_ = {snowGpu_};
        lastSnowBuild_.prepareMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }

    // Levels of detail: level 0 out to lodDistance, each next out to twice as far, past level 4 none (the painted snow is
    // still there). Over the triangle budget: everything a level coarser, until it fits.
    std::vector<TileState*> tiles;
    tiles.reserve(snowTiles_.size());
    for (auto& [k, t] : snowTiles_) tiles.push_back(t.get());
    const float lift = shape.maxHeight();
    const auto bounds = [&](const TileState& t) { // in the world: the tile's square shifted back along the slant
        const float u = static_cast<float>(t.ix) * kTile, v = static_cast<float>(t.iz) * kTile, lo = t.low, hi = t.high + lift;
        const float x0 = u - std::max(shape.slope.x * lo, shape.slope.x * hi), x1 = u + kTile - std::min(shape.slope.x * lo, shape.slope.x * hi);
        const float z0 = v - std::max(shape.slope.y * lo, shape.slope.y * hi), z1 = v + kTile - std::min(shape.slope.y * lo, shape.slope.y * hi);
        return BoundingBox{{x0, lo, z0}, {x1, hi, z1}};
    };
    const auto distance = [&](const TileState& t) {
        const BoundingBox b = bounds(t);
        return Vector3Distance(camera.position, Vector3Clamp(camera.position, b.min, b.max));
    };
    std::array<size_t, 5> perLevel{};
    for (int l = 0; l < 5; ++l) {
        TileState probe;
        perLevel[static_cast<size_t>(l)] = snowTileTriangles(tileGrid(probe, l).n);
    }
    std::vector<int> want(tiles.size()); // level + 1 (0: none)
    for (int bias = 0; bias <= 5; ++bias) {
        size_t total = 0;
        for (size_t i = 0; i < tiles.size(); ++i) {
            const float d = distance(*tiles[i]);
            const int lod = (d <= snowDetail_.lodDistance ? 0 : static_cast<int>(std::floor(std::log2(d / snowDetail_.lodDistance))) + 1) + bias;
            want[i] = lod > 4 ? 0 : lod + 1;
            if (want[i]) total += perLevel[static_cast<size_t>(lod)];
        }
        if (total <= static_cast<size_t>(std::max(snowDetail_.budget, 1000))) break;
    }
    // Rebuild the ones whose detail changed (or marked near a change), nearest first, a few ms a frame (one at least).
    std::vector<size_t> todo;
    for (size_t i = 0; i < tiles.size(); ++i) {
        TileState& t = *tiles[i];
        if (want[i] == t.built) continue;
        if (!want[i]) { if (t.built) UnloadModel(t.model), t.model = {}, t.built = 0; }
        else todo.push_back(i);
    }
    std::sort(todo.begin(), todo.end(), [&](size_t a, size_t b) { return distance(*tiles[a]) < distance(*tiles[b]); });
    const auto start = std::chrono::steady_clock::now();
    const auto elapsed = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); };
    size_t done = 0;
    for (const size_t i : todo) {
        if (done && elapsed() > snowDetail_.sliceMs) break;
        TileState& t = *tiles[i];
        Model fresh = buildTile(t, want[i] - 1, snowGpu_);
        if (t.built) UnloadModel(t.model);
        t.model = fresh, t.built = want[i], t.revision = ++snowRevision_;
        lastSnowBuild_.meshes += 1, lastSnowBuild_.triangles += static_cast<size_t>(t.model.meshes[0].triangleCount);
        ++done;
    }
    snowPending_ = todo.size() - done;
    for (const unsigned b : snowScratch_) gfx::destroyBuffer(b);
    snowScratch_.clear();
    if (done) {
        if (snowGpu_) gfx::memoryBarrier(gfx::Barrier::VertexAttributes); // drawn as vertices next
        if (!snowPending_ && snowGpu_) gfx::finish();                     // the last of them: wait, so the time is honest
        lastSnowBuild_.buildMs += elapsed();
        lastSnowBuild_.ms = lastSnowBuild_.prepareMs + lastSnowBuild_.buildMs;
        if (!snowPending_ && !lastSnowBuild_.done) {
            lastSnowBuild_.done = true;
            TraceLog(LOG_INFO, "WEATHER: snow: %d tiles (%zu triangles) built on the %s in %.2f ms (%.2f ms finding what's where, %.2f ms building)",
                     lastSnowBuild_.meshes, lastSnowBuild_.triangles, snowGpu_ ? "GPU" : "CPU", lastSnowBuild_.ms, lastSnowBuild_.prepareMs,
                     lastSnowBuild_.buildMs);
        }
    }
    snowDraws_.clear();
    snowTriangles_ = 0;
    for (const TileState* t : tiles) {
        if (!t->built) continue;
        const BoundingBox b = bounds(*t);
        snowDraws_.push_back({&snowRenderer_, &t->model, MatrixIdentity(), Vector3Scale(Vector3Add(b.min, b.max), 0.5f),
                              Vector3Scale(Vector3Subtract(b.max, b.min), 0.5f), t->revision});
        snowTriangles_ += static_cast<size_t>(t->model.meshes[0].triangleCount);
    }
}

void WeatherRenderer::release() {
    releaseSnow();
    gfx::unloadComputeProgram(snowCompute_), snowCompute_ = 0, snowComputeTried_ = false;
    freeTarget(shelterMap_, true);
    for (auto& [side, target] : topTargets_) freeTarget(target, true);
    topTargets_.clear();
    gfx::unloadProgram(shelter_), gfx::unloadProgram(rain_), gfx::unloadProgram(snow_), gfx::unloadProgram(snowTop_), gfx::unloadProgram(trailShader_);
    shelter_ = rain_ = snow_ = snowTop_ = trailShader_ = {};
    if (trail_.id) freeTarget(trail_), trail_ = {};
    trailX_ = std::numeric_limits<int>::min(), trailTime_ = -1.0;
    if (emptyVao_) gfx::destroyVertexArray(emptyVao_), emptyVao_ = 0;
    tried_ = false;
    shelterTime_ = -1.0;
    instances_ = 0;
}

bool WeatherRenderer::ready() {
    if (tried_) return rain_.id != 0;
    tried_ = true;
    const shader::Reader read = [this](const std::string& key) { return materials_.read(key); };
    const auto load = [&](const char* vsKey, const char* fsKey) {
        const auto vs = shader::preprocess(vsKey, read, shader::native()), fs = shader::preprocess(fsKey, read, shader::native());
        if (!vs.problems.empty() || !fs.problems.empty()) return Shader{};
        const Shader s = gfx::loadProgram(vs.code.c_str(), fs.code.c_str(), shader::bindings(vs, fs));
        return gfx::isDefault(s) ? Shader{} : s;
    };
    shelter_ = load("engine:weather/shaders/shelter.vs", "engine:weather/shaders/shelter.fs");
    snowTop_ = load("engine:weather/shaders/shelter.vs", "engine:weather/shaders/snowtop.fs");
    rain_ = load("engine:weather/shaders/rain.vs", "engine:weather/shaders/rain.fs");
    snow_ = load("engine:weather/shaders/snow.vs", "engine:weather/shaders/snow.fs");
    trailShader_ = load("engine:weather/shaders/trail.vs", "engine:weather/shaders/trail.fs");
    if (!snow_.id) TraceLog(LOG_WARNING, "WEATHER: snow.vs / snow.fs didn't build (see above): no snowflakes");
    if (!rain_.id) {
        TraceLog(LOG_WARNING, "WEATHER: rain.vs / rain.fs didn't build (see above): no rain");
        return false;
    }
    emptyVao_ = gfx::createVertexArray(); // the drops come from gl_VertexID / gl_InstanceID alone
    return true;
}

void WeatherRenderer::drawShelter(const Scene& scene, Vector2 corner, float baseY, Vector2 slope) {
    ENG_PROFILE_GPU("Weather Shelter");
    if (!shelterMap_.id) {
        shelterMap_ = makeTarget(kShelterRes, kShelterRes, PIXELFORMAT_UNCOMPRESSED_R32, true);
        SetTextureFilter(shelterMap_.texture, TEXTURE_FILTER_BILINEAR);
    }
    BeginTextureMode(shelterMap_);
    ClearBackground(BLANK); // 0: nothing over this spot
    gfx::flush();
    // Looking along the rain, like a shadow map cast by it: eye x = x + slope.x y, eye y = z + slope.z y (constant along
    // a falling drop's path: everything on one path lands on one texel), eye z = y - top (higher is nearer, wins the
    // depth test). So a texel holds the first surface the rain on that path hits: a roof, or with wind a wall upwind.
    const float top = baseY + kShelterAbove;
    const Matrix view{1, slope.x, 0, 0, 0, slope.y, 1, 0, 0, 1, 0, -top, 0, 0, 0, 1}; // raylib's field order: row by row
    gfx::setProjectionMatrix(MatrixOrtho(corner.x, corner.x + kShelterSize, corner.y, corner.y + kShelterSize, 0.0, kShelterAbove * 2.0));
    gfx::setViewMatrix(view);
    gfx::setBlending(false);
    gfx::setCulling(false); // the axis swap mirrors the winding; roofs count from either side anyway
    gfx::setDepthTest(true);
    static std::array<MaterialMap, 12> maps{}; // raylib's MAX_MATERIAL_MAPS: DrawMesh reads them all (none has a texture)
    Material mat{shelter_, maps.data(), {}};
    const auto& reg = scene.registry();
    const Vector2 mid{corner.x + kShelterSize * 0.5f, corner.y + kShelterSize * 0.5f};
    for (auto [e, mr, t] : reg.view<const MeshRenderer, const TransformComponent>(entt::exclude<Inactive, Hidden>).each()) {
        if (!mr.castShadow) continue; // what casts no shadow doesn't keep the rain off either (particles, foliage cards)
        // Only what stays put: snow and wet ground under a box that's pushed or a body that rolls don't come and go with
        // it (what's lying stays lying; deformation is for what presses into it).
        if (!mr.isStatic) continue;
        if (const auto* body = reg.try_get<RigidBody>(e); body && body->type != BodyType::Static) continue;
        const Model* model = scene.assets().get(mr.model);
        if (!model) continue;
        const Matrix world = hierarchy::worldMatrix(reg, e);
        if (std::abs(world.m12 + slope.x * world.m13 - mid.x) > kShelterSize || std::abs(world.m14 + slope.y * world.m13 - mid.y) > kShelterSize)
            continue; // far outside
        const Matrix m = meshMatrix(*model, mr, world);
        for (int i = 0; i < model->meshCount; ++i) gfx::drawMesh(model->meshes[i], mat, m);
    }
    gfx::setCulling(true);
    gfx::setDepthTest(false);
    gfx::setBlending(true);
    EndTextureMode();
}

void WeatherRenderer::trailQuad(int x0, int z0, int x1, int z1) {
    // World texels -> where they sit in the wrapping map: the rect, and copies a map's width over where it wraps.
    const auto floorDiv = [](int a) { return a >= 0 ? a / kTrailRes : -((-a + kTrailRes - 1) / kTrailRes); };
    const int bx = floorDiv(x0) * kTrailRes, bz = floorDiv(z0) * kTrailRes;
    const Shader& s = trailShader_;
    uniform(s, "rect", Vector4{static_cast<float>(x0), static_cast<float>(z0), static_cast<float>(x1), static_cast<float>(z1)}, gfx::Uniform::Vec4);
    for (int sx = bx; sx < x1; sx += kTrailRes)
        for (int sz = bz; sz < z1; sz += kTrailRes) {
            uniform(s, "shift", Vector2{static_cast<float>(sx), static_cast<float>(sz)}, gfx::Uniform::Vec2);
            gfx::drawArrays(0, 6, 1);
        }
}

void WeatherRenderer::updateTrail(const Scene& scene, const Camera3D& camera) {
    // The window: 512 x 512 world texels around the camera, its corner snapped to whole texels. Newly in view: cleared
    // (what wraps round is from 64 m away).
    const int x = static_cast<int>(std::floor(camera.position.x / kTrailTexel)) - kTrailRes / 2;
    const int z = static_cast<int>(std::floor(camera.position.z / kTrailTexel)) - kTrailRes / 2;
    const bool fresh = !trail_.id;
    if (fresh) trail_ = makeTarget(kTrailRes, kTrailRes, PIXELFORMAT_UNCOMPRESSED_R32, false);
    if (!trail_.id) return;
    const double now = GetTime();
    const float dt = trailTime_ < 0.0 ? 0.0f : static_cast<float>(std::min(now - trailTime_, 0.25));
    trailTime_ = now;
    BeginTextureMode(trail_);
    gfx::flush();
    gfx::setDepthTest(false);
    gfx::setCulling(false);
    gfx::useProgram(trailShader_.id);
    gfx::bindVertexArray(emptyVao_);
    const Shader& s = trailShader_;
    uniform(s, "res", static_cast<float>(kTrailRes), gfx::Uniform::Float);
    uniform(s, "texel", kTrailTexel, gfx::Uniform::Float);
    uniformInt(s, "mode", 0);
    gfx::setBlending(false);
    uniform(s, "value", 1e9f, gfx::Uniform::Float);
    if (fresh || std::abs(x - trailX_) >= kTrailRes || std::abs(z - trailZ_) >= kTrailRes) trailQuad(x, z, x + kTrailRes, z + kTrailRes);
    else {
        if (x > trailX_) trailQuad(trailX_ + kTrailRes, z, x + kTrailRes, z + kTrailRes);
        if (x < trailX_) trailQuad(x, z, trailX_, z + kTrailRes);
        if (z > trailZ_) trailQuad(x, trailZ_ + kTrailRes, x + kTrailRes, z + kTrailRes);
        if (z < trailZ_) trailQuad(x, z, x + kTrailRes, trailZ_);
    }
    trailX_ = x, trailZ_ = z;
    gfx::setBlending(true);
    gfx::bindVertexArray(emptyVao_);
    // Snow falling fills the tracks back in: their floor rises (about 3 cm a second at full snowfall).
    const float fill = std::clamp(scene.world().weather.snow, 0.0f, 1.0f) * 0.03f * dt;
    if (fill > 0.0f) {
        gfx::setBlend(gfx::Blend::Sum);
        gfx::bindVertexArray(emptyVao_); // (a blend change flushes raylib's batch, which unbinds it)
        uniform(s, "value", fill, gfx::Uniform::Float);
        trailQuad(x, z, x + kTrailRes, z + kTrailRes);
    }
    // Bodies press in: every dynamic one's collider, its lowest point over each texel (the map keeps the lower).
    gfx::setBlend(gfx::Blend::Min);
    gfx::bindVertexArray(emptyVao_);
    uniformInt(s, "mode", 1);
    const auto& reg = scene.registry();
    const float x0 = static_cast<float>(x) * kTrailTexel, z0 = static_cast<float>(z) * kTrailTexel, span = kTrailRes * kTrailTexel;
    for (auto [e, body, collider, tr] : reg.view<const RigidBody, const Collider, const TransformComponent>(entt::exclude<Inactive>).each()) {
        if (body.type == BodyType::Static || collider.trigger) continue;
        const Matrix m = hierarchy::worldMatrix(reg, e);
        const Vector3 c{m.m12, m.m13, m.m14};
        const Vector3 ax{m.m0, m.m1, m.m2}, ay{m.m4, m.m5, m.m6}, az{m.m8, m.m9, m.m10};
        const Vector3 scale{Vector3Length(ax), Vector3Length(ay), Vector3Length(az)};
        float reach; // how far its footprint reaches from its centre (xz)
        if (collider.shape == ColliderShape::Sphere) {
            const float r = collider.radius * std::max({scale.x, scale.y, scale.z});
            uniformInt(s, "shape", 0), uniform(s, "radius", r, gfx::Uniform::Float);
            reach = r;
        } else if (collider.shape == ColliderShape::Capsule) {
            const float r = collider.radius * std::max(scale.x, scale.z), half = std::max(collider.halfExtents.y * scale.y - r, 0.001f);
            const Vector3 a = Vector3Scale(Vector3Normalize(ay), half);
            uniformInt(s, "shape", 1), uniform(s, "radius", r, gfx::Uniform::Float), uniform(s, "axis", a, gfx::Uniform::Vec3);
            reach = r + std::sqrt(a.x * a.x + a.z * a.z);
        } else { // a box (a hull: its box)
            const Vector3 h = Vector3Multiply(collider.halfExtents, scale);
            const Vector3 nx = Vector3Normalize(ax), ny = Vector3Normalize(ay), nz = Vector3Normalize(az);
            uniformInt(s, "shape", 2), uniform(s, "halfSize", h, gfx::Uniform::Vec3);
            uniform(s, "axisX", nx, gfx::Uniform::Vec3), uniform(s, "axisY", ny, gfx::Uniform::Vec3), uniform(s, "axisZ", nz, gfx::Uniform::Vec3);
            reach = Vector3Length(h);
        }
        if (c.x + reach < x0 || c.x - reach > x0 + span || c.z + reach < z0 || c.z - reach > z0 + span) continue; // off the map
        uniform(s, "center", c, gfx::Uniform::Vec3);
        const int tx0 = std::max(x, static_cast<int>(std::floor((c.x - reach) / kTrailTexel))), tx1 = std::min(x + kTrailRes, static_cast<int>(std::ceil((c.x + reach) / kTrailTexel)));
        const int tz0 = std::max(z, static_cast<int>(std::floor((c.z - reach) / kTrailTexel))), tz1 = std::min(z + kTrailRes, static_cast<int>(std::ceil((c.z + reach) / kTrailTexel)));
        if (tx0 < tx1 && tz0 < tz1) trailQuad(tx0, tz0, tx1, tz1);
    }
    gfx::setBlend(gfx::Blend::Alpha);
    gfx::bindVertexArray(0);
    gfx::useProgram(0);
    gfx::setCulling(true);
    EndTextureMode();
}

float WeatherRenderer::trailCeilingForTest(Vector3 p) const {
    if (!trail_.id) return 1e9f;
    const int tx = static_cast<int>(std::floor(p.x / kTrailTexel)), tz = static_cast<int>(std::floor(p.z / kTrailTexel));
    if (tx < trailX_ || tz < trailZ_ || tx >= trailX_ + kTrailRes || tz >= trailZ_ + kTrailRes) return 1e9f;
    Image img = LoadImageFromTexture(trail_.texture);
    const int wx = ((tx % kTrailRes) + kTrailRes) % kTrailRes, wz = ((tz % kTrailRes) + kTrailRes) % kTrailRes;
    const float v = static_cast<const float*>(img.data)[static_cast<size_t>(wz) * kTrailRes + static_cast<size_t>(wx)];
    UnloadImage(img);
    return v;
}

WeatherFrame WeatherRenderer::prepare(const Scene& scene, const Camera3D& camera) {
    const WeatherSettings& w = scene.world().weather;
    if (!w.enabled || !ready()) return {};
    WeatherFrame f{std::clamp(w.wetness, 0.0f, 1.0f), std::clamp(w.rain, 0.0f, 1.0f)};
    // The snow's shape; its height in 1 cm steps as the cover piles up (rebuilt then, not every frame of it).
    SnowShape shape;
    shape.depth = std::round(std::clamp(w.snowCover, 0.0f, 1.0f) * std::max(w.snowDepth, 0.0f) * 100.0f) / 100.0f;
    shape.lumps = std::clamp(w.snowLumps, 0.0f, 1.0f), shape.lumpScale = 1.0f / std::clamp(w.snowLumpSize, 0.25f, 20.0f),
    shape.rim = std::clamp(w.snowRim, 0.02f, 2.0f),
    shape.slope = Vector2Scale(w.slant, 1.0f / std::max({snowFallSpeed(w), Vector2Length(w.slant) / 0.35f, 1e-3f})), shape.drifts = std::clamp(w.snowDrifts, 0.0f, 2.0f), shape.wind = w.slant;
    updateSnow(scene, camera, shape);
    f.snow = std::clamp(w.snow, 0.0f, 1.0f), f.snowCover = std::clamp(w.snowCover, 0.0f, 1.0f), f.snowDepth = std::max(w.snowDepth, 0.0f);
    f.snowShading = std::clamp(w.snowShading, 0, 2), f.snowBands = std::clamp(w.snowBands, 2, 8);
    f.snowPatchScale = std::clamp(w.snowPatchScale, 0.05f, 16.0f), f.snowPatchEdge = std::clamp(w.snowPatchEdge, 0.01f, 1.0f);
    {
        const auto lin = [](unsigned char c) { return material::toLinear(static_cast<float>(c) / 255.0f); };
        f.trample = {lin(w.trampleColor.r), lin(w.trampleColor.g), lin(w.trampleColor.b), std::clamp(w.trampleEdge, 0.0f, 2.0f)};
        f.trampleDither = w.trampleDither ? 1.0f : 0.0f, f.trampleThinning = std::clamp(w.trampleThinning, 0.0f, 1.0f);
    }
    f.snowSides = std::clamp(w.snowSides, 0.0f, 2.0f), f.snowSideIntensity = std::clamp(w.snowSideIntensity, 0.0f, 1.0f), f.windSpeed = Vector2Length(w.slant);
    // The shelter map follows the heavier of the two. Snow falls ~8x slower, so wind would slant it nearly flat, but
    // flakes flutter and settle from every side: what shelters it is taken at no more than ~20 degrees off vertical.
    if (f.snow > f.rain) {
        const float drift = Vector2Length(w.slant), fall = std::max(snowFallSpeed(w), drift / 0.35f);
        f.rainDir = Vector3Normalize({w.slant.x, -fall, w.slant.y});
    } else {
        f.rainDir = Vector3Normalize({w.slant.x, -fallSpeed(w), w.slant.y});
    }
    if (shelter_.id) {
        const double now = GetTime();
        const float texel = kShelterSize / kShelterRes;
        const Vector2 slope{f.rainDir.x / -f.rainDir.y, f.rainDir.z / -f.rainDir.y}; // drift per metre fallen
        if (shelterTime_ < 0.0 || now - shelterTime_ > 0.5 || Vector3Distance(camera.position, shelterAt_) > kShelterSize / 16.0f ||
            Vector2Distance(slope, shelterSlope_) > 0.01f) {
            // Around where the camera's own rain path lands, snapped to whole texels so edges don't crawl as it moves.
            const Vector2 at{camera.position.x + slope.x * camera.position.y, camera.position.z + slope.y * camera.position.y};
            const Vector2 corner{std::floor((at.x - kShelterSize * 0.5f) / texel) * texel, std::floor((at.y - kShelterSize * 0.5f) / texel) * texel};
            drawShelter(scene, corner, camera.position.y, slope);
            shelterArea_ = {corner.x, corner.y, kShelterSize, 0.0f};
            shelterAt_ = camera.position, shelterSlope_ = slope, shelterTime_ = now;
        }
        f.shelter = shelterMap_.texture.id, f.shelterArea = shelterArea_;
    }
    if (f.snowCover > 0.0f && trailShader_.id) {
        updateTrail(scene, camera);
        f.trail = trail_.texture.id, f.trailArea = {kTrailTexel, static_cast<float>(trailX_), static_cast<float>(trailZ_), 0.0f};
    } else if (trail_.id) {
        freeTarget(trail_), trail_ = {}, trailX_ = std::numeric_limits<int>::min(); // no snow lying: no tracks to keep
    }
    return f;
}

void WeatherRenderer::render(const Scene& scene, const Environment& env, const Camera3D& camera, float aspect, RenderTexture2D& target, bool hdr,
                             float time, const CloudShadowFrame& clouds, const std::vector<PointLight>& lights) {
    instances_ = 0;
    const WeatherSettings& w = scene.world().weather;
    const float rain = std::clamp(w.rain, 0.0f, 1.0f);
    const float snow = std::clamp(w.snow, 0.0f, 1.0f);
    // Raining CloudBanks rain with the world's rain at 0: the mask knows (it's 1 at full rain there).
    const bool raining = rain > 0.0f || clouds.rainMask;
    if (!w.enabled || (!raining && snow <= 0.0f) || !ready()) return;
    ENG_PROFILE_GPU("Rain and Snow");
    const Matrix viewProj = MatrixMultiply(MatrixLookAt(camera.position, camera.target, camera.up),
                                           MatrixPerspective(camera.fovy * DEG2RAD, aspect, gfx::clipNear(), gfx::clipFar()));
    BeginTextureMode(target);
    gfx::flush();
    gfx::setDepthTest(true);
    gfx::setDepthWrite(false);
    gfx::setCulling(false); // the quads face the camera either way round
    gfx::setBlend(gfx::Blend::Alpha);
    const bool shelterOn = shelter_.id && shelterMap_.id;
    // What both programs share: the camera, the wind, the shelter map, the rain mask, the lamps.
    const auto common = [&](const Shader& s) {
        gfx::useProgram(s.id);
        gfx::setUniform(s, gfx::uniformLocation(s, "viewProj"), viewProj);
        uniform(s, "cameraPos", camera.position, gfx::Uniform::Vec3);
        uniform(s, "time", time, gfx::Uniform::Float);
        uniform(s, "slant", w.slant, gfx::Uniform::Vec2);
        uniform(s, "exposure", env.exposure, gfx::Uniform::Float);
        uniformInt(s, "hdrOutput", hdr ? 1 : 0);
        uniform(s, "resolution", Vector2{static_cast<float>(target.texture.width), static_cast<float>(target.texture.height)}, gfx::Uniform::Vec2);
        uniformInt(s, "shelterMap", kShelterUnit);
        uniform(s, "shelterArea", shelterOn ? shelterArea_ : Vector4{}, gfx::Uniform::Vec4);
        uniform(s, "shelterSlope", shelterSlope_, gfx::Uniform::Vec2); // the slant the map was drawn at (snow's is capped)
        uniformInt(s, "rainMask", kMaskUnit);
        uniform(s, "rainMaskArea", clouds.rainMask && &s == &rain_ ? clouds.area : Vector4{}, gfx::Uniform::Vec4); // snow: everywhere
        // The lamps nearest the camera: pos + range, color (linear) + cos outer, spot direction + cos inner.
        constexpr int kLamps = 8;
        std::array<Vector4, kLamps> pos{}, col{}, dir{};
        std::vector<const PointLight*> near;
        for (const PointLight& l : lights) near.push_back(&l);
        std::ranges::sort(near, {}, [&](const PointLight* l) { return Vector3DistanceSqr(l->position, camera.position); });
        const int n = std::min(static_cast<int>(near.size()), kLamps);
        for (int k = 0; k < n; ++k) {
            const PointLight& l = *near[static_cast<size_t>(k)];
            pos[static_cast<size_t>(k)] = {l.position.x, l.position.y, l.position.z, l.range};
            col[static_cast<size_t>(k)] = {l.color.x, l.color.y, l.color.z, l.cosOuter};
            dir[static_cast<size_t>(k)] = {l.direction.x, l.direction.y, l.direction.z, l.cosInner};
        }
        uniformInt(s, "lampCount", n);
        gfx::setUniform(s, gfx::uniformLocation(s, "lampPos"), pos.data(), gfx::Uniform::Vec4, kLamps);
        gfx::setUniform(s, gfx::uniformLocation(s, "lampColor"), col.data(), gfx::Uniform::Vec4, kLamps);
        gfx::setUniform(s, gfx::uniformLocation(s, "lampDir"), dir.data(), gfx::Uniform::Vec4, kLamps);
    };
    gfx::bindTexture(kShelterUnit, shelterOn ? shelterMap_.texture.id : 0);
    gfx::bindTexture(kMaskUnit, clouds.rainMask ? clouds.texture : 0);
    gfx::bindVertexArray(emptyVao_);
    const float size = std::max(w.dropSize, 0.1f);
    if (raining) { // rain.vs / rain.fs: every drop drawn; each lives only where it rains enough
        const Shader& s = rain_;
        common(s);
        // Water lit by the sky mostly (it refracts what's behind it), a touch of sun.
        uniform(s, "rainColor", Vector3Add(Vector3Scale(linear(env.ambientSky, env.ambientIntensity), 1.1f), Vector3Scale(linear(env.lightColor, env.lightIntensity), 0.08f)), gfx::Uniform::Vec3);
        const float fall = fallSpeed(w);
        uniformInt(s, "mode", 0);
        for (size_t i = 0; i < kRain.size(); ++i) {
            const RainLayer& l = kRain[i];
            uniform(s, "box", Vector4{l.box, l.length * size, l.width * size, fall}, gfx::Uniform::Vec4);
            uniform(s, "look", Vector4{l.opacity, rain, static_cast<float>(i), 0.0f}, gfx::Uniform::Vec4);
            gfx::drawArrays(0, 6, l.drops);
            instances_ += l.drops;
        }
        if (shelterOn) { // splashes need to know where the ground is
            uniformInt(s, "mode", 1);
            uniform(s, "box", Vector4{kSplashBox, 0.0f, kSplashSize * size, fall}, gfx::Uniform::Vec4);
            uniform(s, "look", Vector4{0.45f, rain, 7.0f, 0.0f}, gfx::Uniform::Vec4);
            gfx::drawArrays(0, 6, kSplashes);
            instances_ += kSplashes;
        }
    }
    if (snow > 0.0f && snow_.id) { // snow.vs / snow.fs: flakes everywhere it snows (not only under thick cloud), sheltered
        const Shader& s = snow_;
        common(s);
        uniform(s, "snowColor", Vector3Add(linear(env.ambientSky, env.ambientIntensity), Vector3Scale(linear(env.lightColor, env.lightIntensity), 0.35f)), gfx::Uniform::Vec3);
        uniformInt(s, "mode", 0);
        const float snowFall = snowFallSpeed(w), density = std::clamp(w.flakeDensity, 0.25f, 4.0f);
        for (size_t i = 0; i < kSnow.size(); ++i) {
            const SnowLayer& l = kSnow[i];
            const int count = static_cast<int>(static_cast<float>(l.flakes) * density);
            uniform(s, "box", Vector4{l.box, 0.0f, std::max(std::round(l.pixels * size), 1.0f), snowFall}, gfx::Uniform::Vec4);
            uniform(s, "look", Vector4{0.95f, snow, static_cast<float>(i) + 11.0f, std::clamp(w.flakeSizeVariation, 0.0f, 1.0f)}, gfx::Uniform::Vec4);
            gfx::drawArrays(0, 6, count);
            instances_ += count;
        }
        // Wind streaks: thin lines of blown snow racing along the wind near the ground, more the harder it blows.
        const float wind = Vector2Length(w.slant), streaks = std::clamp(w.windStreaks, 0.0f, 1.0f) * snow * std::clamp((wind - 0.5f) / 5.0f, 0.0f, 1.0f);
        if (streaks > 0.0f && shelterOn) { // they need to know where the ground is
            uniformInt(s, "mode", 1);
            uniform(s, "box", Vector4{kStreakBox, 0.6f + wind * 0.15f, 1.0f, wind}, gfx::Uniform::Vec4);
            uniform(s, "look", Vector4{0.8f, streaks, 23.0f, 0.0f}, gfx::Uniform::Vec4);
            gfx::drawArrays(0, 6, kStreaks);
            instances_ += kStreaks;
        }
    }
    gfx::bindVertexArray(0);
    gfx::useProgram(0);
    gfx::unbindTexture(kShelterUnit), gfx::unbindTexture(kMaskUnit);
    gfx::setCulling(true);
    gfx::setDepthWrite(true);
    gfx::setDepthTest(false);
    EndTextureMode();
}

} // namespace eng
