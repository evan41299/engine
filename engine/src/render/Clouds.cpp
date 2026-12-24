#include "engine/render/Clouds.hpp"

#include <algorithm>
#include <cmath>
#include <thread>

#include <raymath.h>

#include "engine/core/Profiler.hpp"
#include "engine/gfx/Gfx.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/render/MaterialParams.hpp"
#include "engine/render/PostChain.hpp"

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

enum Loc {
    LShapeNoise, LDetailNoise, LSceneDepth, LHistory, LWeatherMap, LInvViewProj, LPrevViewProj, LCameraPos, LResolution, LLayer, LShape, LLook, LWind,
    LWeatherRect, LSunDir, LSunColor, LAmbientTop, LAmbientBottom, LSteps, LLightSteps, LFrameIndex, LHistoryValid, LLocCount
};
constexpr std::array<const char*, LLocCount> kLocs{"shapeNoise", "detailNoise", "sceneDepth", "history",   "weatherMap",  "invViewProj",
                                                  "prevViewProj", "cameraPos", "resolution", "layer",     "shape",       "look",
                                                  "wind",         "weatherRect", "sunDir",   "sunColor",  "ambientTop",  "ambientBottom",
                                                  "steps",        "lightSteps", "frameIndex", "historyValid"};
// Texture units (above the ones raylib's batch uses for its own textures).
constexpr int kShapeUnit = 8, kDetailUnit = 9, kDepthUnit = 10, kHistoryUnit = 11, kWeatherUnit = 12;

unsigned shapeTexture = 0, detailTexture = 0; // shared by every view, made once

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
    gfx::unloadProgram(march_), gfx::unloadProgram(composite_);
    march_ = composite_ = {};
    tried_ = historyValid_ = false;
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
    if (!march_.id || !composite_.id) {
        TraceLog(LOG_WARNING, "CLOUDS: clouds.fs / clouds_composite.fs didn't build (see above): no clouds");
        gfx::unloadProgram(march_), gfx::unloadProgram(composite_);
        march_ = composite_ = {};
        return false;
    }
    for (size_t i = 0; i < kLocs.size(); ++i) locs_[i] = gfx::uniformLocation(march_, kLocs[i]);
    for (const auto& [i, name] : {std::pair{0, "clouds"}, {1, "resolution"}, {2, "exposure"}, {3, "hdrOutput"}})
        compositeLocs_[static_cast<size_t>(i)] = gfx::uniformLocation(composite_, name);
    if (!shapeTexture) {
        const CloudNoise& n = cloudNoise();
        shapeTexture = gfx::createTexture3D(n.shape.data(), n.shapeSize, n.shapeSize, n.shapeSize);
        detailTexture = gfx::createTexture3D(n.detail.data(), n.detailSize, n.detailSize, n.detailSize);
    }
    return true;
}

void CloudRenderer::render(const CloudSettings& s, const Environment& env, const Camera3D& camera, float aspect, RenderTexture2D& target,
                           bool hdr, float time) {
    if (!s.enabled || !target.depth.id || !ready()) return;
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
                                           MatrixPerspective(camera.fovy * DEG2RAD, aspect, gfx::kCullNear, gfx::kCullFar));
    const RenderTexture2D& out = history_[static_cast<size_t>(current_)];
    const RenderTexture2D& prev = history_[static_cast<size_t>(current_ ^ 1)];

    { // the march, into this frame's half-resolution target, reading last frame's
        ENG_PROFILE_GPU("Cloud March");
        BeginTextureMode(out);
        gfx::flush();
        gfx::setBlending(false); // alpha is transmittance, not coverage
        gfx::bindTexture3D(kShapeUnit, shapeTexture);
        gfx::bindTexture3D(kDetailUnit, detailTexture);
        gfx::bindTexture(kDepthUnit, target.depth.id);
        gfx::bindTexture(kHistoryUnit, prev.texture.id);
        gfx::bindTexture(kWeatherUnit, weather_ ? weather_ : gfx::whiteTexture());
        const auto i = [&](Loc l, int v) { gfx::setUniform(march_, locs_[l], &v, gfx::Uniform::Int); };
        const auto f = [&](Loc l, const auto& v, gfx::Uniform t) { gfx::setUniform(march_, locs_[l], &v, t); };
        i(LShapeNoise, kShapeUnit), i(LDetailNoise, kDetailUnit), i(LSceneDepth, kDepthUnit), i(LHistory, kHistoryUnit), i(LWeatherMap, kWeatherUnit);
        gfx::setUniform(march_, locs_[LInvViewProj], MatrixInvert(viewProj));
        gfx::setUniform(march_, locs_[LPrevViewProj], prevViewProj_);
        f(LCameraPos, camera.position, gfx::Uniform::Vec3);
        f(LResolution, Vector2{static_cast<float>(hw), static_cast<float>(hh)}, gfx::Uniform::Vec2);
        const float bottom = std::max(s.bottom, 0.0f), top = bottom + std::max(s.thickness, 10.0f);
        f(LLayer, Vector4{bottom, top, 6360000.0f, std::max(s.distance, 1000.0f)}, gfx::Uniform::Vec4);
        f(LShape, Vector4{std::clamp(s.coverage, 0.0f, 1.0f), std::max(s.density, 0.0f), std::max(s.shapeSize, 100.0f), std::max(s.detailSize, 10.0f)},
          gfx::Uniform::Vec4);
        f(LLook, Vector4{std::clamp(s.detail, 0.0f, 1.0f), std::clamp(s.type, 0.0f, 1.0f), std::max(s.ambient, 0.0f), std::clamp(s.powder, 0.0f, 1.0f)},
          gfx::Uniform::Vec4);
        f(LWind, Vector4{s.wind.x, s.wind.y, s.wind.z, time}, gfx::Uniform::Vec4);
        f(LWeatherRect, weather_ ? weatherRect_ : Vector4{}, gfx::Uniform::Vec4);
        f(LSunDir, Vector3Negate(Vector3Normalize(env.lightDir)), gfx::Uniform::Vec3);
        f(LSunColor, linear(env.lightColor, env.lightIntensity), gfx::Uniform::Vec3);
        const Vector3 sky = linear(env.ambientSky, env.ambientIntensity), ground = linear(env.ambientGround, env.ambientIntensity);
        f(LAmbientTop, sky, gfx::Uniform::Vec3);
        f(LAmbientBottom, Vector3Scale(Vector3Lerp(ground, sky, 0.5f), 0.7f), gfx::Uniform::Vec3);
        constexpr int kSteps[] = {32, 56, 96}, kLightSteps[] = {4, 6, 8};
        const int q = std::clamp(s.quality, 0, 2);
        i(LSteps, kSteps[q]), i(LLightSteps, kLightSteps[q]), i(LFrameIndex, static_cast<int>(frame_)), i(LHistoryValid, historyValid_ ? 1 : 0);
        BeginShaderMode(march_);
        DrawRectangle(0, 0, hw, hh, WHITE); // every texel: the shader reads gl_FragCoord
        EndShaderMode();
        gfx::setBlending(true);
        for (const int unit : {kDepthUnit, kHistoryUnit, kWeatherUnit}) gfx::unbindTexture(unit);
        gfx::bindTexture3D(kShapeUnit, 0), gfx::bindTexture3D(kDetailUnit, 0);
        EndTextureMode();
    }
    { // over the scene: its colour times the transmittance, plus the light
        ENG_PROFILE_GPU("Cloud Composite");
        BeginTextureMode(target);
        gfx::flush();
        gfx::setBlend(gfx::Blend::Transmit);
        gfx::bindTexture(kHistoryUnit, out.texture.id);
        const int unit = kHistoryUnit, hdrOut = hdr ? 1 : 0;
        gfx::setUniform(composite_, compositeLocs_[0], &unit, gfx::Uniform::Int);
        const Vector2 res{static_cast<float>(w), static_cast<float>(h)};
        gfx::setUniform(composite_, compositeLocs_[1], &res, gfx::Uniform::Vec2);
        gfx::setUniform(composite_, compositeLocs_[2], &env.exposure, gfx::Uniform::Float);
        gfx::setUniform(composite_, compositeLocs_[3], &hdrOut, gfx::Uniform::Int);
        BeginShaderMode(composite_);
        DrawRectangle(0, 0, w, h, WHITE);
        EndShaderMode();
        gfx::setBlend(gfx::Blend::Alpha);
        gfx::unbindTexture(kHistoryUnit);
        EndTextureMode();
    }
    prevViewProj_ = viewProj;
    historyValid_ = true;
    current_ ^= 1;
    ++frame_;
}

} // namespace eng
