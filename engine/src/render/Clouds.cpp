#include "engine/render/Clouds.hpp"

#include <algorithm>
#include <cmath>
#include <thread>
#include <tuple>

#include <raymath.h>

#include "engine/core/Profiler.hpp"
#include "engine/gfx/Gfx.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/render/MaterialParams.hpp"
#include "engine/render/PostChain.hpp"
#include "engine/game/Registry.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"
#include "engine/scene/Spline.hpp"

namespace eng {

namespace {

// ---- tiling noise (periodic in every axis, so the 3D textures repeat seamlessly) ----
uint32_t hash(uint32_t x) {
    x ^= x >> 16, x *= 0x7feb352du, x ^= x >> 15, x *= 0x846ca68bu, x ^= x >> 16;
    return x;
}
uint32_t hash3(int x, int y, int z, uint32_t seed) {
    return hash(static_cast<uint32_t>(x) * 73856093u ^ hash(static_cast<uint32_t>(y) * 19349663u ^ hash(static_cast<uint32_t>(z) * 83492791u ^ seed)));
}
float unit(uint32_t h) { return static_cast<float>(h & 0xFFFFFFu) / 16777215.0f; }
int wrap(int i, int n) { return ((i % n) + n) % n; }

/// Cellular noise, inverted (1 at a cell's feature point, falling off): `cells` per tile.
float worley(Vector3 p, int cells, uint32_t seed) {
    const Vector3 q = Vector3Scale(p, static_cast<float>(cells));
    const int ix = static_cast<int>(std::floor(q.x)), iy = static_cast<int>(std::floor(q.y)), iz = static_cast<int>(std::floor(q.z));
    float best = 1e9f;
    for (int dz = -1; dz <= 1; ++dz)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int cx = ix + dx, cy = iy + dy, cz = iz + dz;
                const uint32_t h = hash3(wrap(cx, cells), wrap(cy, cells), wrap(cz, cells), seed);
                const Vector3 f{static_cast<float>(cx) + unit(h), static_cast<float>(cy) + unit(hash(h)), static_cast<float>(cz) + unit(hash(h ^ 0x9e3779b9u))};
                best = std::min(best, Vector3DistanceSqr(q, f));
            }
    return 1.0f - std::clamp(std::sqrt(best), 0.0f, 1.0f);
}
float worleyFbm(Vector3 p, int cells, uint32_t seed) {
    return worley(p, cells, seed) * 0.625f + worley(p, cells * 2, seed + 1) * 0.25f + worley(p, cells * 4, seed + 2) * 0.125f;
}

/// Gradient noise with period `n` (cells per tile), -1..1.
float perlin(Vector3 p, int n, uint32_t seed) {
    const Vector3 q = Vector3Scale(p, static_cast<float>(n));
    const int ix = static_cast<int>(std::floor(q.x)), iy = static_cast<int>(std::floor(q.y)), iz = static_cast<int>(std::floor(q.z));
    const float fx = q.x - static_cast<float>(ix), fy = q.y - static_cast<float>(iy), fz = q.z - static_cast<float>(iz);
    const auto fade = [](float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    const auto grad = [&](int x, int y, int z, float dx, float dy, float dz) {
        static constexpr float g[12][3] = {{1, 1, 0}, {-1, 1, 0}, {1, -1, 0}, {-1, -1, 0}, {1, 0, 1}, {-1, 0, 1},
                                           {1, 0, -1}, {-1, 0, -1}, {0, 1, 1}, {0, -1, 1}, {0, 1, -1}, {0, -1, -1}};
        const float* v = g[hash3(wrap(x, n), wrap(y, n), wrap(z, n), seed) % 12];
        return v[0] * dx + v[1] * dy + v[2] * dz;
    };
    const float u = fade(fx), v = fade(fy), w = fade(fz);
    const auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };
    float x[2][2];
    for (int j = 0; j < 2; ++j)
        for (int k = 0; k < 2; ++k)
            x[j][k] = lerp(grad(ix, iy + j, iz + k, fx, fy - static_cast<float>(j), fz - static_cast<float>(k)),
                           grad(ix + 1, iy + j, iz + k, fx - 1.0f, fy - static_cast<float>(j), fz - static_cast<float>(k)), u);
    return lerp(lerp(x[0][0], x[1][0], v), lerp(x[0][1], x[1][1], v), w);
}
float perlinFbm(Vector3 p, int n, uint32_t seed) {
    float sum = 0.0f, amp = 0.5f, norm = 0.0f;
    for (int o = 0; o < 4; ++o, n *= 2, amp *= 0.5f) sum += perlin(p, n, seed + static_cast<uint32_t>(o)) * amp, norm += amp;
    return std::clamp(sum / norm * 0.5f + 0.5f, 0.0f, 1.0f);
}

uint8_t byte(float v) { return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); }

/// size^3 texels of RGBA8, slices split over threads.
template <class F> std::vector<uint8_t> volume(int size, F texel) {
    std::vector<uint8_t> out(static_cast<size_t>(size) * size * size * 4);
    const int threads = static_cast<int>(std::clamp(std::thread::hardware_concurrency(), 1u, 16u));
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            for (int z = t; z < size; z += threads)
                for (int y = 0; y < size; ++y)
                    for (int x = 0; x < size; ++x) {
                        const Vector3 p{(static_cast<float>(x) + 0.5f) / static_cast<float>(size), (static_cast<float>(y) + 0.5f) / static_cast<float>(size),
                                        (static_cast<float>(z) + 0.5f) / static_cast<float>(size)};
                        const auto v = texel(p);
                        uint8_t* o = &out[((static_cast<size_t>(z) * size + y) * size + x) * 4];
                        for (int c = 0; c < 4; ++c) o[c] = byte(v[c]);
                    }
        });
    for (auto& th : pool) th.join();
    return out;
}

Vector3 linear(Color c, float k) {
    return {material::toLinear(c.r / 255.0f) * k, material::toLinear(c.g / 255.0f) * k, material::toLinear(c.b / 255.0f) * k};
}

// Texture units (above the ones raylib's batch uses for its own textures).
constexpr int kShapeUnit = 8, kDetailUnit = 9, kDepthUnit = 10, kHistoryUnit = 11;

unsigned shapeTexture = 0, detailTexture = 0; // shared by every view, made once

template <class T> void uniform(const Shader& s, const char* name, const T& v, gfx::Uniform type, int count = 1) {
    gfx::setUniform(s, gfx::uniformLocation(s, name), &v, type, count);
}
void uniformInt(const Shader& s, const char* name, int v) { gfx::setUniform(s, gfx::uniformLocation(s, name), &v, gfx::Uniform::Int); }

} // namespace

const CloudNoise& cloudNoise() {
    static const CloudNoise n = [] {
        ENG_PROFILE("Cloud Noise");
        CloudNoise r;
        r.shape = volume(r.shapeSize, [](Vector3 p) {
            const float w = worleyFbm(p, 4, 11);
            const float pw = Remap(perlinFbm(p, 4, 7), 0.0f, 1.0f, w, 1.0f); // perlin's billows with worley's cells
            return std::array<float, 4>{pw, w, worleyFbm(p, 8, 23), worleyFbm(p, 16, 37)};
        });
        r.detail = volume(r.detailSize, [](Vector3 p) {
            return std::array<float, 4>{worleyFbm(p, 4, 51), worleyFbm(p, 8, 63), worleyFbm(p, 16, 75), 1.0f};
        });
        return r;
    }();
    return n;
}

CloudRenderer::~CloudRenderer() { release(); }

void CloudRenderer::release() {
    for (RenderTexture2D& t : history_) freeTarget(t);
    freeTarget(shadowMap_);
    for (Shader* sh : {&march_, &composite_, &shadowPass_}) gfx::unloadProgram(*sh), *sh = {};
    tried_ = historyValid_ = false;
    result_ = 0;
}

bool CloudRenderer::ready() {
    if (tried_) return march_.id != 0;
    tried_ = true;
    const shader::Reader read = [this](const std::string& key) { return materials_.read(key); };
    const auto vs = shader::preprocess("engine:shaders/post.vs", read, shader::native());
    const auto load = [&](const char* fsKey) {
        const auto fs = shader::preprocess(fsKey, read, shader::native());
        if (!vs.problems.empty() || !fs.problems.empty()) return Shader{};
        const Shader s = gfx::loadProgram(vs.code.c_str(), fs.code.c_str(), shader::bindings(vs, fs));
        return gfx::isDefault(s) ? Shader{} : s;
    };
    march_ = load("engine:shaders/clouds.fs");
    composite_ = load("engine:shaders/clouds_composite.fs");
    shadowPass_ = load("engine:shaders/cloud_shadow.fs");
    if (!march_.id || !composite_.id || !shadowPass_.id) {
        TraceLog(LOG_WARNING, "CLOUDS: clouds.fs / clouds_composite.fs / cloud_shadow.fs didn't build (see above): no clouds");
        for (Shader* sh : {&march_, &composite_, &shadowPass_}) gfx::unloadProgram(*sh), *sh = {};
        return false;
    }
    if (!shapeTexture) {
        const CloudNoise& n = cloudNoise();
        shapeTexture = gfx::createTexture3D(n.shape.data(), n.shapeSize, n.shapeSize, n.shapeSize);
        detailTexture = gfx::createTexture3D(n.detail.data(), n.detailSize, n.detailSize, n.detailSize);
    }
    return true;
}

void CloudRenderer::gather(const Scene& scene) {
    const auto& reg = scene.registry();
    bankCount_ = segCount_ = 0;
    raining_ = false;
    banksMin_ = {1e9f, 1e9f, 1e9f}, banksMax_ = {-1e9f, -1e9f, -1e9f};
    for (auto [e, bank] : reg.view<const CloudBank>(entt::exclude<Inactive, Hidden>).each()) {
        if (bankCount_ == kMaxBanks || segCount_ == kMaxSegments || !reg.all_of<TransformComponent>(e)) break;
        const Matrix world = hierarchy::worldMatrix(reg, e);
        const float scale = std::max({Vector3Length({world.m0, world.m1, world.m2}), Vector3Length({world.m4, world.m5, world.m6}),
                                      Vector3Length({world.m8, world.m9, world.m10})});
        std::vector<spline::Sample> pts;
        if (const auto* sp = reg.try_get<Spline>(e); sp && spline::spans(*sp) > 0) {
            const int room = kMaxSegments - segCount_, spans = spline::spans(*sp);
            pts = spline::sample(*sp, world, std::clamp(room / spans, 1, 6)); // finer where there's room
        } else {
            pts.push_back({{world.m12, world.m13, world.m14}, 1.0f});
        }
        if (pts.size() == 1) pts.push_back(pts[0]); // one point: a capsule of no length (a ball)
        const int first = segCount_;
        Vector3 lo{1e9f, 1e9f, 1e9f}, hi{-1e9f, -1e9f, -1e9f};
        for (size_t i = 0; i + 1 < pts.size() && segCount_ < kMaxSegments; ++i, ++segCount_) {
            const float ra = 0.5f * bank.width * scale * pts[i].width, rb = 0.5f * bank.width * scale * pts[i + 1].width;
            const float ha = 0.5f * bank.height * scale * pts[i].width, hb = 0.5f * bank.height * scale * pts[i + 1].width;
            segA_[static_cast<size_t>(segCount_)] = {pts[i].position.x, pts[i].position.y, pts[i].position.z, ra};
            segB_[static_cast<size_t>(segCount_)] = {pts[i + 1].position.x, pts[i + 1].position.y, pts[i + 1].position.z, rb};
            segHeight_[static_cast<size_t>(segCount_)] = {ha, hb};
            const float spread = 1.0f + std::clamp(bank.anvil, 0.0f, 1.0f) * 1.3f; // an anvil's shelf reaches further out
            for (const auto& [p, r0, h] : {std::tuple{pts[i].position, ra, ha}, std::tuple{pts[i + 1].position, rb, hb}}) {
                const float r = r0 * spread;
                lo = Vector3Min(lo, Vector3Subtract(p, {r * 1.25f, h * 1.25f, r * 1.25f})); // + where the billows reach
                hi = Vector3Max(hi, Vector3Add(p, {r * 1.25f, h * 1.25f, r * 1.25f}));
            }
        }
        if (segCount_ == first) continue;
        const size_t b = static_cast<size_t>(bankCount_++);
        boxMin_[b] = {lo.x, lo.y, lo.z, static_cast<float>(first)};
        boxMax_[b] = {hi.x, hi.y, hi.z, static_cast<float>(segCount_)};
        const float puff = bank.puffSize > 0.0f ? bank.puffSize : std::max(bank.width * scale * 2.0f, 20.0f);
        // Density 1 reads as a cloud at any size: smaller banks get thicker inside (the layer is tuned for km-high clouds).
        const float thick = std::clamp(300.0f / std::max(bank.height * scale, 1.0f), 1.0f, 30.0f);
        bankLook_[b] = {std::max(bank.density, 0.0f) * thick, std::clamp(bank.fill, 0.0f, 1.0f), std::clamp(bank.detail, 0.0f, 1.0f), puff};
        bankForm_[b] = {std::clamp(bank.flatBase, 0.0f, 1.0f), std::clamp(bank.anvil, 0.0f, 1.0f), std::clamp(bank.rain, 0.0f, 1.0f), 0.0f};
        raining_ = raining_ || bank.rain > 0.0f;
        banksMin_ = Vector3Min(banksMin_, lo), banksMax_ = Vector3Max(banksMax_, hi);
    }
}

void CloudRenderer::setCommon(const Shader& sh, const CloudSettings& s, float time) const {
    uniformInt(sh, "shapeNoise", kShapeUnit), uniformInt(sh, "detailNoise", kDetailUnit);
    uniform(sh, "sky", Vector4{6360000.0f, std::max(s.distance, 1000.0f), std::clamp(s.breakup, 0.0f, 1.0f), std::max(s.breakupSize, 1000.0f)},
            gfx::Uniform::Vec4);
    const float baseSize = std::max(s.layers[0].size, 100.0f);
    uniform(sh, "shape", Vector4{0.0f, std::max(s.density, 0.0f), std::max(s.detailSize, 10.0f) / baseSize, 0.0f}, gfx::Uniform::Vec4);
    uniform(sh, "look", Vector4{std::clamp(s.detail, 0.0f, 1.0f), std::clamp(s.baseBrightness, 0.0f, 1.0f), std::max(s.ambient, 0.0f), std::clamp(s.powder, 0.0f, 1.0f)}, gfx::Uniform::Vec4);
    const int layers = std::clamp(s.layerCount, 0, CloudSettings::kMaxLayers);
    uniformInt(sh, "layerCount", layers);
    std::array<Vector4, CloudSettings::kMaxLayers> layerShape{}, layerLook{};
    for (size_t i = 0; i < s.layers.size(); ++i) {
        const CloudLayer& l = s.layers[i];
        const float bottom = std::max(l.bottom, 0.0f);
        layerShape[i] = {bottom, bottom + std::max(l.thickness, 10.0f), std::clamp(l.coverage, 0.0f, 1.0f), std::clamp(l.type, 0.0f, 1.0f)};
        layerLook[i] = {std::max(l.density, 0.0f), std::max(l.size, 100.0f), std::clamp(l.anvil, 0.0f, 1.0f), 0.0f};
    }
    if (layers > 0) {
        gfx::setUniform(sh, gfx::uniformLocation(sh, "layerShape"), layerShape.data(), gfx::Uniform::Vec4, layers);
        gfx::setUniform(sh, gfx::uniformLocation(sh, "layerLook"), layerLook.data(), gfx::Uniform::Vec4, layers);
    }
    uniform(sh, "wind", Vector4{s.wind.x, s.wind.y, s.wind.z, time}, gfx::Uniform::Vec4);
    uniform(sh, "rainWorld", worldRain_, gfx::Uniform::Float);
    uniformInt(sh, "bankCount", bankCount_);
    if (bankCount_ > 0) {
        gfx::setUniform(sh, gfx::uniformLocation(sh, "bankBoxMin"), boxMin_.data(), gfx::Uniform::Vec4, bankCount_);
        gfx::setUniform(sh, gfx::uniformLocation(sh, "bankBoxMax"), boxMax_.data(), gfx::Uniform::Vec4, bankCount_);
        gfx::setUniform(sh, gfx::uniformLocation(sh, "bankLook"), bankLook_.data(), gfx::Uniform::Vec4, bankCount_);
        gfx::setUniform(sh, gfx::uniformLocation(sh, "bankForm"), bankForm_.data(), gfx::Uniform::Vec4, bankCount_);
        gfx::setUniform(sh, gfx::uniformLocation(sh, "segA"), segA_.data(), gfx::Uniform::Vec4, segCount_);
        gfx::setUniform(sh, gfx::uniformLocation(sh, "segB"), segB_.data(), gfx::Uniform::Vec4, segCount_);
        gfx::setUniform(sh, gfx::uniformLocation(sh, "segHeight"), segHeight_.data(), gfx::Uniform::Vec2, segCount_);
        uniform(sh, "banksMin", banksMin_, gfx::Uniform::Vec3);
        uniform(sh, "banksMax", banksMax_, gfx::Uniform::Vec3);
    }
}

float cloudOvercast(const CloudSettings& c) noexcept {
    if (!c.enabled) return 0.0f;
    float through = 1.0f;
    for (int i = 0; i < std::clamp(c.layerCount, 0, CloudSettings::kMaxLayers); ++i) {
        const CloudLayer& l = c.layers[static_cast<size_t>(i)];
        const float t = std::clamp((l.coverage - 0.5f) / 0.42f, 0.0f, 1.0f); // broken cloud (under half) only shades locally: the map
        through *= 1.0f - t * t * (3.0f - 2.0f * t) * std::clamp(l.density, 0.0f, 1.0f) * std::clamp(l.thickness / 800.0f, 0.3f, 1.0f) * 0.97f;
    }
    return 1.0f - through;
}

float sunThroughOvercast(float overcast, float sunY) noexcept {
    return std::pow(1.0f - std::clamp(overcast, 0.0f, 1.0f), std::clamp(0.35f / std::max(sunY, 0.02f), 1.0f, 6.0f));
}

CloudShadowFrame CloudRenderer::shadow(const Scene& scene, const Environment& env, const Camera3D& camera, float time) {
    const CloudSettings& s = scene.world().clouds;
    const WeatherSettings& w = scene.world().weather;
    const Vector3 sun = Vector3Negate(Vector3Normalize(env.lightDir));
    // Shadows at all; the map only while the sun's high enough for it (lower, its overall cover stands in: `beyond`).
    const bool shadows = s.shadows && s.shadowStrength > 0.0f && sun.y > -0.1f && env.lightIntensity > 0.0f;
    const bool shadowMap = shadows && sun.y >= 0.02f;
    worldRain_ = w.enabled ? std::clamp(w.rain, 0.0f, 1.0f) : 0.0f;
    if (!s.enabled || !ready()) return {};
    gather(scene);
    // The map's g channel says where it rains (WeatherRenderer culls drops by it), so it's drawn for rain alone too.
    const bool rain = w.enabled && (worldRain_ > 0.0f || raining_);
    if ((!shadows && !rain) || (s.layerCount <= 0 && bankCount_ == 0)) return {};
    ENG_PROFILE_GPU("Cloud Shadows");
    constexpr int kSize = 256;
    if (!shadowMap_.id) {
        shadowMap_ = makeTarget(kSize, kSize, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, false);
        SetTextureFilter(shadowMap_.texture, TEXTURE_FILTER_BILINEAR);
    }
    const float size = std::max(s.shadowArea, 100.0f), texel = size / kSize;
    // Snapped to whole texels so the shadows don't crawl as the camera moves; the plane a little below the camera.
    const float x0 = std::floor((camera.position.x - size * 0.5f) / texel) * texel, z0 = std::floor((camera.position.z - size * 0.5f) / texel) * texel;
    const Vector4 area{x0, z0, size, camera.position.y - 50.0f};
    BeginTextureMode(shadowMap_);
    gfx::flush();
    gfx::setBlending(false);
    gfx::bindTexture3D(kShapeUnit, shapeTexture), gfx::bindTexture3D(kDetailUnit, detailTexture);
    uniform(shadowPass_, "cameraPos", camera.position, gfx::Uniform::Vec3);
    setCommon(shadowPass_, s, time);
    uniform(shadowPass_, "area", area, gfx::Uniform::Vec4);
    uniform(shadowPass_, "sunDir", sun, gfx::Uniform::Vec3);
    uniform(shadowPass_, "resolution", Vector2{kSize, kSize}, gfx::Uniform::Vec2);
    uniformInt(shadowPass_, "shadowsOn", shadowMap ? 1 : 0);
    uniformInt(shadowPass_, "rainOn", rain ? 1 : 0);
    uniformInt(shadowPass_, "rainEverywhere", w.underClouds ? 0 : 1);
    BeginShaderMode(shadowPass_);
    DrawRectangle(0, 0, kSize, kSize, WHITE);
    EndShaderMode();
    gfx::setBlending(true);
    gfx::bindTexture3D(kShapeUnit, 0), gfx::bindTexture3D(kDetailUnit, 0);
    EndTextureMode();
    // Off the map (a low sun's rays land far beyond it): no local shade (the overall cover already dims the sun itself:
    // SceneRenderer, cloudSunThrough).
    const float strength = shadows ? std::clamp(s.shadowStrength, 0.0f, 1.0f) : 0.0f;
    return {shadowMap_.texture.id, area, strength, rain, 1.0f};
}

void CloudRenderer::render(const Scene& scene, const Environment& env, const Camera3D& camera, float aspect, RenderTexture2D& target, bool hdr,
                           float time) {
    const CloudSettings& s = scene.world().clouds;
    result_ = 0;
    if (!s.enabled || !target.depth.id || !ready()) return;
    const WeatherSettings& weather = scene.world().weather;
    worldRain_ = weather.enabled ? std::clamp(weather.rain, 0.0f, 1.0f) : 0.0f;
    gather(scene);
    if (s.layerCount <= 0 && bankCount_ == 0) return;
    const float shafts = weather.enabled && (worldRain_ > 0.0f || raining_) ? std::max(weather.shafts, 0.0f) : 0.0f;
    const int w = target.texture.width, h = target.texture.height, hw = std::max(w / 2, 1), hh = std::max(h / 2, 1);
    if (history_[0].texture.width != hw || history_[0].texture.height != hh) {
        for (RenderTexture2D& t : history_) {
            freeTarget(t);
            t = makeTarget(hw, hh, PIXELFORMAT_UNCOMPRESSED_R16G16B16A16, false);
            SetTextureFilter(t.texture, TEXTURE_FILTER_BILINEAR);
        }
        historyValid_ = false;
    }
    const Matrix viewProj = MatrixMultiply(MatrixLookAt(camera.position, camera.target, camera.up),
                                           MatrixPerspective(camera.fovy * DEG2RAD, aspect, gfx::clipNear(), gfx::clipFar()));
    const RenderTexture2D& out = history_[static_cast<size_t>(current_)];
    const RenderTexture2D& prev = history_[static_cast<size_t>(current_ ^ 1)];

    { // the march, into this frame's half-resolution target, reading last frame's
        ENG_PROFILE_GPU("Cloud March");
        BeginTextureMode(out);
        gfx::flush();
        gfx::setBlending(false); // alpha is transmittance, not coverage
        gfx::bindTexture3D(kShapeUnit, shapeTexture), gfx::bindTexture3D(kDetailUnit, detailTexture);
        gfx::bindTexture(kDepthUnit, target.depth.id);
        gfx::bindTexture(kHistoryUnit, prev.texture.id);
        const Shader& m = march_;
        uniform(m, "cameraPos", camera.position, gfx::Uniform::Vec3);
        setCommon(m, s, time);
        uniformInt(m, "sceneDepth", kDepthUnit), uniformInt(m, "history", kHistoryUnit);
        gfx::setUniform(m, gfx::uniformLocation(m, "invViewProj"), MatrixInvert(viewProj));
        gfx::setUniform(m, gfx::uniformLocation(m, "prevViewProj"), prevViewProj_);
        uniform(m, "resolution", Vector2{static_cast<float>(hw), static_cast<float>(hh)}, gfx::Uniform::Vec2);
        uniform(m, "sunDir", Vector3Negate(Vector3Normalize(env.lightDir)), gfx::Uniform::Vec3);
        uniform(m, "sunColor", linear(env.lightColor, env.lightIntensity), gfx::Uniform::Vec3);
        const Vector3 sky = linear(env.ambientSky, env.ambientIntensity), ground = linear(env.ambientGround, env.ambientIntensity);
        uniform(m, "ambientTop", sky, gfx::Uniform::Vec3);
        uniform(m, "ambientBottom", Vector3Scale(Vector3Lerp(ground, sky, 0.5f), 0.7f), gfx::Uniform::Vec3);
        constexpr int kSteps[] = {32, 56, 96}, kLightSteps[] = {4, 6, 8};
        const int q = std::clamp(s.quality, 0, 2);
        uniformInt(m, "steps", kSteps[q]), uniformInt(m, "lightSteps", s.selfShadows ? kLightSteps[q] : 0);
        uniform(m, "rainShafts", shafts, gfx::Uniform::Float);
        uniform(m, "cloudLight", Vector4{std::max(s.sunLight, 0.0f), std::max(s.absorption, 0.0f), std::max(s.multiScatter, 0.0f), std::max(s.silverLining, 0.0f)},
                gfx::Uniform::Vec4);
        uniformInt(m, "frameIndex", static_cast<int>(frame_)), uniformInt(m, "historyValid", historyValid_ ? 1 : 0);
        BeginShaderMode(m);
        DrawRectangle(0, 0, hw, hh, WHITE); // every texel: the shader reads gl_FragCoord
        EndShaderMode();
        gfx::setBlending(true);
        gfx::unbindTexture(kDepthUnit), gfx::unbindTexture(kHistoryUnit);
        gfx::bindTexture3D(kShapeUnit, 0), gfx::bindTexture3D(kDetailUnit, 0);
        EndTextureMode();
    }
    { // over the scene: its colour times the transmittance, plus the light
        ENG_PROFILE_GPU("Cloud Composite");
        BeginTextureMode(target);
        gfx::flush();
        gfx::setBlend(gfx::Blend::Transmit);
        gfx::bindTexture(kHistoryUnit, out.texture.id);
        gfx::bindTexture(kDepthUnit, target.depth.id); // read only: nothing writes depth here (no depth test)
        uniformInt(composite_, "clouds", kHistoryUnit), uniformInt(composite_, "hdrOutput", hdr ? 1 : 0);
        uniformInt(composite_, "sceneDepth", kDepthUnit);
        uniform(composite_, "resolution", Vector2{static_cast<float>(w), static_cast<float>(h)}, gfx::Uniform::Vec2);
        uniform(composite_, "exposure", env.exposure, gfx::Uniform::Float);
        gfx::setUniform(composite_, gfx::uniformLocation(composite_, "invViewProj"), MatrixInvert(viewProj));
        uniform(composite_, "cameraPos", camera.position, gfx::Uniform::Vec3);
        uniform(composite_, "fogColor", linear(env.fogColor, 1.0f), gfx::Uniform::Vec3);
        uniform(composite_, "fogDensity", env.fogDensity, gfx::Uniform::Float);
        uniform(composite_, "fogHeight", env.fogHeight, gfx::Uniform::Float);
        BeginShaderMode(composite_);
        DrawRectangle(0, 0, w, h, WHITE);
        EndShaderMode();
        gfx::setBlend(gfx::Blend::Alpha);
        gfx::unbindTexture(kHistoryUnit), gfx::unbindTexture(kDepthUnit);
        EndTextureMode();
    }
    prevViewProj_ = viewProj;
    result_ = out.texture.id;
    historyValid_ = true;
    current_ ^= 1;
    ++frame_;
}

ENGINE_COMPONENT(CloudBank);

} // namespace eng
