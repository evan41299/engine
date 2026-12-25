#include "engine/render/Weather.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <raymath.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/core/Profiler.hpp"
#include "engine/gfx/Gfx.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/render/MaterialParams.hpp"
#include "engine/render/PostChain.hpp"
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

// m/s: a raindrop's terminal speed (~9) times World Settings > Weather > Gravity.
float fallSpeed(const WeatherSettings& w) { return 9.0f * std::max(w.gravity, 0.05f); }

template <class T> void uniform(const Shader& s, const char* name, const T& v, gfx::Uniform type) {
    gfx::setUniform(s, gfx::uniformLocation(s, name), &v, type);
}
void uniformInt(const Shader& s, const char* name, int v) { gfx::setUniform(s, gfx::uniformLocation(s, name), &v, gfx::Uniform::Int); }
Vector3 linear(Color c, float k) {
    return {material::toLinear(c.r / 255.0f) * k, material::toLinear(c.g / 255.0f) * k, material::toLinear(c.b / 255.0f) * k};
}

} // namespace

WeatherRenderer::~WeatherRenderer() { release(); }

void WeatherRenderer::release() {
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
    f.rainDir = Vector3Normalize({w.slant.x, -fallSpeed(w), w.slant.y});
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
    // Raining CloudBanks rain with the world's rain at 0: the mask knows (it's 1 at full rain there).
    if (!w.enabled || (rain <= 0.0f && !clouds.rainMask) || !ready()) return;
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
    const bool shelterOn = shelter_.id && shelterMap_.id;
    gfx::bindTexture(kShelterUnit, shelterOn ? shelterMap_.texture.id : 0);
    uniformInt(s, "shelterMap", kShelterUnit);
    uniform(s, "shelterArea", shelterOn ? shelterArea_ : Vector4{}, gfx::Uniform::Vec4);
    gfx::bindTexture(kMaskUnit, clouds.rainMask ? clouds.texture : 0);
    uniformInt(s, "rainMask", kMaskUnit);
    uniform(s, "rainMaskArea", clouds.rainMask ? clouds.area : Vector4{}, gfx::Uniform::Vec4);
    gfx::bindVertexArray(emptyVao_);
    const float size = std::max(w.dropSize, 0.1f), fall = fallSpeed(w);
    for (size_t i = 0; i < kLayers.size(); ++i) { // every drop drawn; each lives only where it rains enough (rain.vs)
        const Layer& l = kLayers[i];
        const int count = l.drops;
        uniformInt(s, "mode", 0);
        uniform(s, "box", Vector4{l.box, l.length * size, l.width * size, fall}, gfx::Uniform::Vec4);
        uniform(s, "look", Vector4{l.opacity, rain, static_cast<float>(i), 0.0f}, gfx::Uniform::Vec4);
        gfx::drawArrays(0, 6, count);
        instances_ += count;
    }
    if (shelterOn) { // splashes need to know where the ground is
        uniformInt(s, "mode", 1);
        uniform(s, "box", Vector4{16.0f, 0.0f, 0.06f * size, fall}, gfx::Uniform::Vec4);
        uniform(s, "look", Vector4{0.45f, rain, 7.0f, 0.0f}, gfx::Uniform::Vec4);
        gfx::drawArrays(0, 6, kSplashes);
        instances_ += kSplashes;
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
