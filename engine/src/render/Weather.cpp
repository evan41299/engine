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

void WeatherRenderer::releaseSnow() {
    for (Model& m : snowModels_) UnloadModel(m);
    snowModels_.clear(), snowDraws_.clear();
    snowKey_ = 0;
}

namespace {
/// A drawable mesh of `vertexCount` vertices: `positions` uploaded, or (null) a vertex buffer allocated with nothing
/// copied in, for a compute shader to fill (mesh.vboId[0]). Positions only: the Snow material shades each facet flat
/// from the surface's slope, facing the camera. No CPU copy kept: nothing reads it (the draw has its own bounds).
Model snowModel(int vertexCount, const float* positions) {
    Mesh mesh{};
    mesh.vertexCount = vertexCount, mesh.triangleCount = vertexCount / 3;
    mesh.vertices = const_cast<float*>(positions); // UploadMesh only reads it (null: an uninitialised buffer)
    UploadMesh(&mesh, false);
    mesh.vertices = nullptr;
    return LoadModelFromMesh(mesh);
}
} // namespace

void WeatherRenderer::setSnowBuilder(SnowBuilder b) noexcept {
    if (b != snowBuilder_) snowBuilder_ = b, snowKey_ = 0; // rebuilt the next prepare()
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

bool WeatherRenderer::buildOnGpu(const SnowCapInput& in, Model& out) {
    if (!computeReady()) return false;
    out = snowModel(static_cast<int>(in.vertexCount()), nullptr);
    const unsigned faces = gfx::createStorageBuffer(in.faces.data(), in.faces.size() * sizeof(float));
    const unsigned outerBits = gfx::createStorageBuffer(in.faceOuter.data(), in.faceOuter.size() * sizeof(uint32_t));
    const unsigned outer = gfx::createStorageBuffer(in.outer.data(), in.outer.size() * sizeof(float));
    const unsigned p = snowCompute_;
    gfx::setUniformInt(p, gfx::uniformLocation(p, "faceCount"), static_cast<int>(in.faceCount()));
    gfx::setUniformInt(p, gfx::uniformLocation(p, "outerCount"), static_cast<int>(in.outer.size() / 8));
    gfx::setUniformInt(p, gfx::uniformLocation(p, "divisions"), in.divisions);
    gfx::setUniformFloat(p, gfx::uniformLocation(p, "depth"), in.depth);
    gfx::setUniformFloat(p, gfx::uniformLocation(p, "rim"), in.rim);
    gfx::bindStorageBuffer(0, faces), gfx::bindStorageBuffer(1, outerBits), gfx::bindStorageBuffer(2, outer);
    gfx::bindStorageBuffer(3, out.meshes[0].vboId[0]); // straight into what's drawn
    gfx::useProgram(p);
    const size_t triangles = in.faceCount() * in.slotsPerFace();
    gfx::dispatchCompute(static_cast<unsigned>((triangles + 63) / 64));
    gfx::useProgram(0);
    for (int b = 0; b < 4; ++b) gfx::bindStorageBuffer(b, 0);
    gfx::memoryBarrier(gfx::Barrier::VertexAttributes); // drawn as vertices next
    for (const unsigned b : {faces, outerBits, outer}) gfx::destroyBuffer(b); // freed once the dispatch is done with them
    return true;
}

std::vector<float> WeatherRenderer::readSnowVertices(size_t cap) const {
    if (cap >= snowModels_.size()) return {};
    const Mesh& m = snowModels_[cap].meshes[0];
    std::vector<float> v(static_cast<size_t>(m.vertexCount) * 3);
    gfx::memoryBarrier(gfx::Barrier::BufferUpdate);
    gfx::readStorageBuffer(m.vboId[0], v.data(), v.size() * sizeof(float));
    return v;
}

void WeatherRenderer::updateSnow(const Scene& scene, float height) {
    if (height < 0.005f) return releaseSnow();
    // What it stands on: every static mesh that casts a shadow (what doesn't, doesn't hold snow either), where it is.
    const auto& reg = scene.registry();
    uint64_t key = std::hash<int>{}(static_cast<int>(std::lround(height * 1000.0f)));
    const auto fold = [&key](uint64_t v) { key = (key ^ v) * 0x100000001b3ull; };
    std::vector<std::pair<const Model*, Matrix>> sources;
    for (auto [e, mr, t] : reg.view<const MeshRenderer, const TransformComponent>(entt::exclude<Inactive, Hidden>).each()) {
        if (!mr.isStatic || !mr.castShadow) continue;
        const Model* model = scene.assets().get(mr.model);
        if (!model) continue;
        const Matrix m = meshMatrix(*model, mr, hierarchy::worldMatrix(reg, e));
        fold(reinterpret_cast<uintptr_t>(model));
        for (const float f : {m.m0, m.m1, m.m2, m.m4, m.m5, m.m6, m.m8, m.m9, m.m10, m.m12, m.m13, m.m14}) fold(std::hash<float>{}(f));
        sources.emplace_back(model, m);
    }
    if (key == snowKey_ && !snowModels_.empty()) return;
    ENG_PROFILE("Snow Caps");
    releaseSnow();
    snowKey_ = key, ++snowRevision_;
    snowRenderer_.material = "engine:materials/Snow.material.glsl";
    snowRenderer_.tint = WHITE, snowRenderer_.castShadow = true, snowRenderer_.isStatic = true;
    SnowCapOptions options;
    options.depth = height;
    const bool gpu = snowBuilder_ != SnowBuilder::Cpu && computeReady();
    const auto start = std::chrono::steady_clock::now();
    SnowBuild build{gpu};
    for (const auto& [model, m] : sources)
        for (int i = 0; i < model->meshCount; ++i) {
            const auto t0 = std::chrono::steady_clock::now();
            const SnowCapInput input = prepareSnowCap(model->meshes[i], m, options);
            build.prepareMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (input.faceCount() == 0) continue;
            Model built{};
            if (!gpu || !buildOnGpu(input, built)) {
                const SnowCap cap = buildSnowCap(input);
                if (cap.empty()) continue;
                built = snowModel(static_cast<int>(cap.positions.size() / 3), cap.positions.data());
            }
            snowModels_.push_back(built);
            build.meshes += 1, build.triangles += static_cast<size_t>(built.meshes[0].triangleCount);
            const Vector3 c = Vector3Scale(Vector3Add(input.bounds.min, input.bounds.max), 0.5f), x = Vector3Scale(Vector3Subtract(input.bounds.max, input.bounds.min), 0.5f);
            snowDraws_.push_back({&snowRenderer_, nullptr, MatrixIdentity(), c, x, snowRevision_});
        }
    for (size_t i = 0; i < snowDraws_.size(); ++i) snowDraws_[i].model = &snowModels_[i]; // after the vector stopped growing
    if (gpu) gfx::finish(); // honest timing (a rebuild is rare: only when the static meshes or the snow's height change)
    build.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    build.buildMs = build.ms - build.prepareMs;
    lastSnowBuild_ = build;
    TraceLog(LOG_INFO, "WEATHER: snow caps on %d meshes (%zu triangles) built on the %s in %.2f ms (%.2f ms picking faces, %.2f ms building)",
             build.meshes, build.triangles, gpu ? "GPU" : "CPU", build.ms, build.prepareMs, build.buildMs);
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
    // Caps rebuilt in 1 cm steps of height as the cover piles up, not every frame of it.
    updateSnow(scene, std::round(std::clamp(w.snowCover, 0.0f, 1.0f) * std::max(w.snowDepth, 0.0f) * 100.0f) / 100.0f);
    f.snow = std::clamp(w.snow, 0.0f, 1.0f), f.snowCover = std::clamp(w.snowCover, 0.0f, 1.0f), f.snowDepth = std::max(w.snowDepth, 0.0f);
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
                             float time, const CloudShadowFrame& clouds) {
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
        for (size_t i = 0; i < kFlakes.size(); ++i) {
            const FlakeLayer& l = kFlakes[i];
            uniform(s, "box", Vector4{l.box, 0.0f, std::max(std::round(l.pixels * size), 1.0f), snowFall}, gfx::Uniform::Vec4);
            uniform(s, "look", Vector4{0.95f, snow, static_cast<float>(i) + 11.0f, 0.0f}, gfx::Uniform::Vec4);
            gfx::drawArrays(0, 6, l.flakes);
            instances_ += l.flakes;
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
