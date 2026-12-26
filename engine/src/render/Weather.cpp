#include "engine/render/Weather.hpp"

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
#include "engine/render/SnowCaps.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

namespace {

constexpr int kShelterRes = 512;
constexpr float kShelterSize = 96.0f;   // m: the square around the camera roofs are known in
constexpr float kShelterAbove = 200.0f; // m above the camera the map looks down from (and as far below)
constexpr int kShelterUnit = 8, kMaskUnit = 9;

// The rain's density layers: a box of drops repeating around the camera, finer and denser near.
struct Layer {
    float box, length, width, opacity;
    int drops; // at full rain
};
constexpr std::array<Layer, 3> kLayers{{{8.0f, 0.4f, 0.005f, 0.4f, 3500}, {24.0f, 1.0f, 0.012f, 0.26f, 3500}, {70.0f, 2.4f, 0.04f, 0.14f, 3000}}};
constexpr int kSplashes = 900;
// Snowflakes: the same three boxes, fewer, a size in pixels each (dense small near ones read as big flakes close by).
struct FlakeLayer { float box, pixels; int flakes; };
constexpr int kStreaks = 700; // wind streak slots (the live share: Wind Streaks x snowfall x wind)
constexpr std::array<FlakeLayer, 3> kFlakes{{{8.0f, 3.0f, 1500}, {24.0f, 2.0f, 3000}, {60.0f, 1.0f, 4000}}};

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

void WeatherRenderer::releaseChunkModels() {
    for (auto& [key, src] : snowSources_)
        for (auto& c : src.chunks)
            if (c->built) UnloadModel(c->model), c->model = {}, c->built = 0;
    snowDraws_.clear();
}

void WeatherRenderer::releaseSnow() {
    releaseChunkModels();
    snowSources_.clear(), snowChunks_.clear();
    drift_ = {};
    if (driftBuffer_) gfx::destroyBuffer(driftBuffer_), driftBuffer_ = 0;
    snowKey_ = 0, snowPending_ = snowTriangles_ = 0;
}

namespace {
/// A drawable mesh of `vertexCount` vertices: `positions` and `normals` uploaded, or (null) buffers allocated with
/// nothing copied in, for a compute shader to fill (mesh.vboId[0], [2]). No CPU copy kept: nothing reads it (the draw
/// has its own bounds).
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
} // namespace

void WeatherRenderer::setSnowBuilder(SnowBuilder b) noexcept {
    if (b != snowBuilder_) snowBuilder_ = b, snowKey_ = 0; // rebuilt the next prepare()
}

void WeatherRenderer::setSnowDetail(const SnowDetail& d) noexcept {
    if (d.spacing != snowDetail_.spacing) snowKey_ = 0; // every chunk built again at the new spacing
    snowDetail_ = d;                                    // levels re-picked next frame
}

bool WeatherRenderer::computeReady() {
    if (snowComputeTried_) return snowCompute_ != 0;
    snowComputeTried_ = true;
    if (!gfx::caps().compute) return false;
    const shader::Reader read = [this](const std::string& key) { return materials_.read(key); };
    const auto cs = shader::preprocess("engine:shaders/snowcaps.comp", read, shader::Dialect::Compute);
    if (cs.problems.empty()) snowCompute_ = gfx::loadComputeProgram(cs.code.c_str());
    if (!snowCompute_) TraceLog(LOG_WARNING, "WEATHER: snowcaps.comp didn't build: snow caps on the CPU");
    return snowCompute_ != 0;
}

Model WeatherRenderer::buildChunk(const SnowChunk& c, float spacing, bool gpu) {
    const SnowChunk::Layout layout = c.layout(spacing);
    if (!gpu) {
        const SnowCap cap = buildSnowCap(c, layout, snowShape_, drift_);
        return snowModel(static_cast<int>(cap.positions.size() / 3), cap.positions.data(), cap.normals.data(), cap.colors.data());
    }
    Model out = snowModel(static_cast<int>(layout.triangles * 3), nullptr, nullptr, nullptr);
    const unsigned faces = gfx::createStorageBuffer(c.faces.data(), c.faces.size() * sizeof(float));
    const unsigned outerBits = gfx::createStorageBuffer(layout.faces.data(), layout.faces.size() * sizeof(uint32_t)); // per face: start, L, skirts
    const unsigned outer = gfx::createStorageBuffer(c.outer.data(), c.outer.size() * sizeof(float));
    const unsigned p = snowCompute_;
    const auto i = [p](const char* n, int v) { gfx::setUniformInt(p, gfx::uniformLocation(p, n), v); };
    const auto f = [p](const char* n, float v) { gfx::setUniformFloat(p, gfx::uniformLocation(p, n), v); };
    i("faceCount", static_cast<int>(c.faceCount())), i("outerCount", static_cast<int>(c.outer.size() / 8)), i("slots", static_cast<int>(layout.triangles));
    f("depth", snowShape_.depth), f("rim", snowShape_.rim), f("lumpScale", snowShape_.lumpScale), f("lumps", snowShape_.lumps), f("drifts", snowShape_.drifts);
    f("windX", snowShape_.wind.x), f("windZ", snowShape_.wind.y), f("slopeX", snowShape_.slope.x), f("slopeZ", snowShape_.slope.y);
    f("driftX", drift_.originX), f("driftZ", drift_.originZ), f("driftCell", drift_.cell), i("driftNx", drift_.nx), i("driftNz", drift_.nz);
    gfx::bindStorageBuffer(0, faces), gfx::bindStorageBuffer(1, outerBits), gfx::bindStorageBuffer(2, outer), gfx::bindStorageBuffer(4, driftBuffer_);
    gfx::bindStorageBuffer(3, out.meshes[0].vboId[0]), gfx::bindStorageBuffer(5, out.meshes[0].vboId[2]), gfx::bindStorageBuffer(6, out.meshes[0].vboId[3]); // straight into what's drawn
    gfx::useProgram(p);
    gfx::dispatchCompute(static_cast<unsigned>((layout.triangles + 63) / 64));
    gfx::useProgram(0);
    for (int b = 0; b < 7; ++b) gfx::bindStorageBuffer(b, 0);
    snowScratch_.insert(snowScratch_.end(), {faces, outerBits, outer}); // freed after the frame's dispatches: deleting one in use stalls
    return out;
}

std::vector<float> WeatherRenderer::readSnowVertices(size_t draw, bool normals) const {
    if (draw >= snowDraws_.size()) return {};
    const Mesh& m = snowDraws_[draw].model->meshes[0];
    std::vector<float> v(static_cast<size_t>(m.vertexCount) * 3);
    gfx::memoryBarrier(gfx::Barrier::BufferUpdate);
    gfx::readStorageBuffer(m.vboId[normals ? 2 : 0], v.data(), v.size() * sizeof(float));
    return v;
}

void WeatherRenderer::updateSnow(const Scene& scene, const Camera3D& camera, const SnowShape& shape) {
    if (shape.depth < 0.005f) return releaseSnow();
    // What builds it and what it's cut from (the builder, Snow Min Size, the edge's rim): any change, all prepared again.
    // Its shape alone (depth as it piles up, lumps, drifts, wind): the same chunks rebuilt in place, nearest first a
    // few ms a frame, the old snow drawn until each is done (dragging Snow Depth never stalls or blanks it).
    uint64_t key = 1469598103934665603ull, look = key;
    const auto fold = [](uint64_t& k, uint64_t v) { k = (k ^ v) * 0x100000001b3ull; };
    fold(key, static_cast<uint64_t>(snowBuilder_)), fold(key, std::hash<float>{}(snowDetail_.minSize)), fold(key, std::hash<float>{}(shape.rim));
    for (const float v : {shape.depth, shape.lumpScale, shape.lumps, shape.drifts, std::round(shape.wind.x * 4.0f), std::round(shape.wind.y * 4.0f), std::round(shape.slope.x * 50.0f), std::round(shape.slope.y * 50.0f)}) fold(look, std::hash<float>{}(v));
    if (key == snowKey_ && look != snowLook_) {
        const float grow = shape.maxHeight() - snowShape_.maxHeight();
        snowShape_ = shape, snowLook_ = look;
        for (auto& [k, src] : snowSources_)
            for (auto& c : src.chunks) {
                c->chunk.bounds.max.y += grow;
                if (c->built > 0) c->built = -c->built; // marked: rebuilt, still drawn until then
            }
        if (lastSnowBuild_.done) lastSnowBuild_ = {snowGpu_};
    }
    if (key != snowKey_) { // what builds it changed: everything prepared again
        releaseSnow();
        snowKey_ = key, snowLook_ = look, snowShape_ = shape;
        snowRenderer_.material = "engine:materials/Snow.material.glsl";
        snowRenderer_.tint = WHITE, snowRenderer_.castShadow = true;
        snowRenderer_.isStatic = false; // its levels of detail change as the camera moves: not for the cached far shadow map
        snowGpu_ = snowBuilder_ != SnowBuilder::Cpu && computeReady();
        lastSnowBuild_ = {snowGpu_};
    }
    // What it stands on: every static mesh that casts a shadow (what doesn't, doesn't hold snow either), each kept by
    // its model and where it is. Something new, moved or gone (an edit, a partition cell loading or put away): that one
    // alone prepared again, and only the chunks within reach of its drifts and shelter rebuilt.
    const auto& reg = scene.registry();
    for (auto& [k, src] : snowSources_) src.seen = false;
    struct Fresh { uint64_t key; const Model* model; Matrix m; BoundingBox world; };
    std::vector<Fresh> fresh;
    for (auto [e, mr, t] : reg.view<const MeshRenderer, const TransformComponent>(entt::exclude<Inactive, Hidden>).each()) {
        if (!mr.isStatic || !mr.castShadow) continue;
        const Model* model = scene.assets().get(mr.model);
        if (!model) continue;
        const Matrix m = meshMatrix(*model, mr, hierarchy::worldMatrix(reg, e));
        uint64_t k = 1469598103934665603ull;
        const auto mix = [&k](uint64_t v) { k = (k ^ v) * 0x100000001b3ull; };
        mix(reinterpret_cast<uintptr_t>(model));
        for (const float f : {m.m0, m.m1, m.m2, m.m4, m.m5, m.m6, m.m8, m.m9, m.m10, m.m12, m.m13, m.m14}) mix(std::hash<float>{}(f));
        if (const auto it = snowSources_.find(k); it != snowSources_.end()) { it->second.seen = true; continue; }
        const BoundingBox b = meshBounds(*model);
        BoundingBox w{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        for (int c = 0; c < 8; ++c) {
            const Vector3 p = Vector3Transform({c & 1 ? b.max.x : b.min.x, c & 2 ? b.max.y : b.min.y, c & 4 ? b.max.z : b.min.z}, m);
            w = {Vector3Min(w.min, p), Vector3Max(w.max, p)};
        }
        fresh.push_back({k, model, m, w});
    }
    std::vector<BoundingBox> changed; // where things appeared or went: the drifts and shelter around them change
    for (auto it = snowSources_.begin(); it != snowSources_.end();) {
        if (it->second.seen) { ++it; continue; }
        changed.push_back(it->second.world);
        for (auto& c : it->second.chunks) if (c->built) UnloadModel(c->model);
        it = snowSources_.erase(it);
    }
    if (!fresh.empty() || !changed.empty()) {
        ENG_PROFILE("Snow Prepare");
        const auto start = std::chrono::steady_clock::now();
        for (const Fresh& f : fresh) {
            SourceState& src = snowSources_[f.key];
            src.world = f.world, src.seen = true;
            changed.push_back(f.world);
            // Too small to stand raised snow (a crate, a barrel, a bin): the painted snow alone covers it, densely.
            if (std::max(f.world.max.x - f.world.min.x, f.world.max.z - f.world.min.z) < snowDetail_.minSize) continue;
            for (int i = 0; i < f.model->meshCount; ++i)
                for (SnowChunk& c : prepareSnowChunks(f.model->meshes[i], f.m, shape)) {
                    auto st = std::make_unique<ChunkState>();
                    st->chunk = std::move(c);
                    src.chunks.push_back(std::move(st));
                }
        }
        std::vector<BoundingBox> obstacles; // the drift field: what stands where, from the meshes' boxes in the world
        obstacles.reserve(snowSources_.size());
        for (const auto& [k, src] : snowSources_) obstacles.push_back(src.world);
        drift_ = buildDriftField(obstacles); // drifts and the shelter the caps taper away in
        if (driftBuffer_) gfx::destroyBuffer(driftBuffer_), driftBuffer_ = 0;
        if (snowGpu_ && !drift_.top.empty()) driftBuffer_ = gfx::createStorageBuffer(drift_.top.data(), drift_.top.size() * sizeof(float));
        // Chunks within reach of a change (drifts reach ~4 m downwind, shelter as far): built again at their level.
        const float reach = 4.5f;
        for (auto& [k, src] : snowSources_)
            for (auto& c : src.chunks) {
                if (!c->built) continue;
                const BoundingBox& b = c->chunk.bounds;
                for (const BoundingBox& x : changed)
                    if (b.max.x > x.min.x - reach && b.min.x < x.max.x + reach && b.max.z > x.min.z - reach && b.min.z < x.max.z + reach) {
                        c->built = -c->built; // marked: rebuilt below (negative: still drawn until then)
                        break;
                    }
            }
        if (lastSnowBuild_.done) lastSnowBuild_ = {snowGpu_}; // a new round of building to time
        lastSnowBuild_.prepareMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
    snowChunks_.clear();
    for (auto& [k, src] : snowSources_)
        for (auto& c : src.chunks) snowChunks_.push_back(c.get());

    // Levels of detail: level 0 out to lodDistance, each next out to twice as far, past level 4 none (the snow painted
    // on the surfaces is still there). Over the triangle budget: everything a level coarser, until it fits.
    const auto distance = [&](const BoundingBox& b) {
        const Vector3 c = Vector3Clamp(camera.position, b.min, b.max);
        return Vector3Distance(camera.position, c);
    };
    for (ChunkState* c : snowChunks_) // each level's triangles, once per spacing
        if (c->trianglesAt != snowDetail_.spacing) {
            for (int l = 0; l < 5; ++l) c->triangles[static_cast<size_t>(l)] = c->chunk.triangles(snowDetail_.spacing * static_cast<float>(1 << l));
            c->trianglesAt = snowDetail_.spacing;
        }
    std::vector<int> want(snowChunks_.size()); // level + 1 (0: none)
    for (int bias = 0; bias <= 5; ++bias) {
        size_t total = 0;
        for (size_t i = 0; i < snowChunks_.size(); ++i) {
            const float d = distance(snowChunks_[i]->chunk.bounds);
            int lod = (d <= snowDetail_.lodDistance ? 0 : static_cast<int>(std::floor(std::log2(d / snowDetail_.lodDistance))) + 1) + bias;
            want[i] = lod > 4 ? 0 : lod + 1;
            if (want[i]) total += snowChunks_[i]->triangles[static_cast<size_t>(lod)];
        }
        if (total <= static_cast<size_t>(std::max(snowDetail_.budget, 1000))) break;
    }
    // Rebuild the ones whose detail changed, nearest first, for at most a few ms a frame (one at least).
    std::vector<size_t> todo;
    for (size_t i = 0; i < snowChunks_.size(); ++i) {
        ChunkState& c = *snowChunks_[i];
        if (want[i] == c.built) continue;
        if (!want[i]) { if (c.built) UnloadModel(c.model), c.model = {}, c.built = 0; } // out of range: dropped at once
        else todo.push_back(i); // a new level, or marked (negative) near a change
    }
    std::sort(todo.begin(), todo.end(), [&](size_t a, size_t b) { return distance(snowChunks_[a]->chunk.bounds) < distance(snowChunks_[b]->chunk.bounds); });
    const auto start = std::chrono::steady_clock::now();
    const auto elapsed = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(); };
    size_t done = 0;
    for (const size_t i : todo) {
        if (done && elapsed() > snowDetail_.sliceMs) break;
        ChunkState& c = *snowChunks_[i];
        if (c.built) UnloadModel(c.model);
        c.model = buildChunk(c.chunk, snowDetail_.spacing * static_cast<float>(1 << (want[i] - 1)), snowGpu_), c.built = want[i], c.revision = ++snowRevision_;
        lastSnowBuild_.meshes += 1, lastSnowBuild_.triangles += static_cast<size_t>(c.model.meshes[0].triangleCount);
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
            TraceLog(LOG_INFO, "WEATHER: snow: %d chunks (%zu triangles) built on the %s in %.2f ms (%.2f ms preparing, %.2f ms building)",
                     lastSnowBuild_.meshes, lastSnowBuild_.triangles, snowGpu_ ? "GPU" : "CPU", lastSnowBuild_.ms, lastSnowBuild_.prepareMs,
                     lastSnowBuild_.buildMs);
        }
    }
    snowDraws_.clear();
    snowTriangles_ = 0;
    for (const ChunkState* c : snowChunks_) {
        if (!c->built) continue;
        const BoundingBox& b = c->chunk.bounds;
        snowDraws_.push_back({&snowRenderer_, &c->model, MatrixIdentity(), Vector3Scale(Vector3Add(b.min, b.max), 0.5f),
                              Vector3Scale(Vector3Subtract(b.max, b.min), 0.5f), c->revision});
        snowTriangles_ += static_cast<size_t>(c->model.meshes[0].triangleCount);
    }
}

void WeatherRenderer::release() {
    releaseSnow();
    gfx::unloadComputeProgram(snowCompute_), snowCompute_ = 0, snowComputeTried_ = false;
    freeTarget(shelterMap_, true);
    gfx::unloadProgram(shelter_), gfx::unloadProgram(rain_);
    shelter_ = rain_ = {};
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
    shelter_ = load("engine:shaders/shelter.vs", "engine:shaders/shelter.fs");
    rain_ = load("engine:shaders/rain.vs", "engine:shaders/rain.fs");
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
    f.snowSides = std::clamp(w.snowSides, 0.0f, 2.0f), f.windSpeed = Vector2Length(w.slant);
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
    ENG_PROFILE_GPU("Rain");
    const Matrix viewProj = MatrixMultiply(MatrixLookAt(camera.position, camera.target, camera.up),
                                           MatrixPerspective(camera.fovy * DEG2RAD, aspect, gfx::clipNear(), gfx::clipFar()));
    BeginTextureMode(target);
    gfx::flush();
    gfx::setDepthTest(true);
    gfx::setDepthWrite(false);
    gfx::setCulling(false); // the quads face the camera either way round
    gfx::setBlend(gfx::Blend::Alpha);
    gfx::useProgram(rain_.id);
    const Shader& s = rain_;
    gfx::setUniform(s, gfx::uniformLocation(s, "viewProj"), viewProj);
    uniform(s, "cameraPos", camera.position, gfx::Uniform::Vec3);
    uniform(s, "time", time, gfx::Uniform::Float);
    uniform(s, "slant", w.slant, gfx::Uniform::Vec2);
    uniform(s, "exposure", env.exposure, gfx::Uniform::Float);
    uniformInt(s, "hdrOutput", hdr ? 1 : 0);
    // Water lit by the sky mostly (it refracts what's behind it), a touch of sun.
    const Vector3 color = Vector3Add(Vector3Scale(linear(env.ambientSky, env.ambientIntensity), 1.1f), Vector3Scale(linear(env.lightColor, env.lightIntensity), 0.08f));
    uniform(s, "rainColor", color, gfx::Uniform::Vec3);
    const Vector3 snowColor = Vector3Add(linear(env.ambientSky, env.ambientIntensity), Vector3Scale(linear(env.lightColor, env.lightIntensity), 0.35f));
    uniform(s, "snowColor", snowColor, gfx::Uniform::Vec3);
    { // the lamps nearest the camera: pos + range, color (linear) + cos outer, spot direction + cos inner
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
    }
    uniform(s, "resolution", Vector2{static_cast<float>(target.texture.width), static_cast<float>(target.texture.height)}, gfx::Uniform::Vec2);
    const bool shelterOn = shelter_.id && shelterMap_.id;
    gfx::bindTexture(kShelterUnit, shelterOn ? shelterMap_.texture.id : 0);
    uniformInt(s, "shelterMap", kShelterUnit);
    uniform(s, "shelterArea", shelterOn ? shelterArea_ : Vector4{}, gfx::Uniform::Vec4);
    uniform(s, "shelterSlope", shelterSlope_, gfx::Uniform::Vec2); // the slant the map was drawn at (snow's is capped)
    gfx::bindTexture(kMaskUnit, clouds.rainMask ? clouds.texture : 0);
    uniformInt(s, "rainMask", kMaskUnit);
    uniform(s, "rainMaskArea", clouds.rainMask ? clouds.area : Vector4{}, gfx::Uniform::Vec4);
    gfx::bindVertexArray(emptyVao_);
    const float size = std::max(w.dropSize, 0.1f), fall = fallSpeed(w);
    for (size_t i = 0; i < kLayers.size() && raining; ++i) { // every drop drawn; each lives only where it rains enough (rain.vs)
        const Layer& l = kLayers[i];
        const int count = l.drops;
        uniformInt(s, "mode", 0);
        uniform(s, "box", Vector4{l.box, l.length * size, l.width * size, fall}, gfx::Uniform::Vec4);
        uniform(s, "look", Vector4{l.opacity, rain, static_cast<float>(i), 0.0f}, gfx::Uniform::Vec4);
        gfx::drawArrays(0, 6, count);
        instances_ += count;
    }
    if (shelterOn && raining) { // splashes need to know where the ground is
        uniformInt(s, "mode", 1);
        uniform(s, "box", Vector4{16.0f, 0.0f, 0.06f * size, fall}, gfx::Uniform::Vec4);
        uniform(s, "look", Vector4{0.45f, rain, 7.0f, 0.0f}, gfx::Uniform::Vec4);
        gfx::drawArrays(0, 6, kSplashes);
        instances_ += kSplashes;
    }
    if (snow > 0.0f) { // flakes: everywhere it snows (not only under thick cloud), sheltered like the rain
        uniform(s, "rainMaskArea", Vector4{}, gfx::Uniform::Vec4);
        uniformInt(s, "mode", 2);
        const float snowFall = snowFallSpeed(w);
        const float density = std::clamp(w.flakeDensity, 0.25f, 4.0f);
        for (size_t i = 0; i < kFlakes.size(); ++i) {
            const FlakeLayer& l = kFlakes[i];
            const int count = static_cast<int>(static_cast<float>(l.flakes) * density);
            uniform(s, "box", Vector4{l.box, 0.0f, std::max(std::round(l.pixels * size), 1.0f), snowFall}, gfx::Uniform::Vec4);
            uniform(s, "look", Vector4{0.95f, snow, static_cast<float>(i) + 11.0f, std::clamp(w.flakeSizeVariation, 0.0f, 1.0f)}, gfx::Uniform::Vec4);
            gfx::drawArrays(0, 6, count);
            instances_ += count;
        }
        // Wind streaks: thin lines of blown snow racing along the wind near the ground, more the harder it blows.
        const float wind = Vector2Length(w.slant), streaks = std::clamp(w.windStreaks, 0.0f, 1.0f) * snow * std::clamp((wind - 0.5f) / 5.0f, 0.0f, 1.0f);
        if (streaks > 0.0f && shelterOn) { // they need to know where the ground is
            uniformInt(s, "mode", 3);
            uniform(s, "box", Vector4{24.0f, 0.6f + wind * 0.15f, 1.0f, wind}, gfx::Uniform::Vec4);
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
