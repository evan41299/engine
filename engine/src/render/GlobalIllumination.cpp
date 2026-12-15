#include "engine/render/GlobalIllumination.hpp"

#include <algorithm>
#include <cmath>

#include <raymath.h>
#include <rlgl.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/core/Profiler.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/render/StaticGeometry.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

namespace {

Jobs* gDefaultJobs = nullptr;

SwagGI::Vec3 vec(Vector3 v) { return {v.x, v.y, v.z}; }
SwagGI::RGB rgb(const std::array<float, 3>& c) { return {c[0], c[1], c[2]}; }
Vector3 linear(Color c, float k) {
    return {material::toLinear(c.r / 255.0f) * k, material::toLinear(c.g / 255.0f) * k, material::toLinear(c.b / 255.0f) * k};
}
float lum(Vector3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }
bool near(Vector3 a, Vector3 b, float rel) { return Vector3Distance(a, b) <= rel * std::max(lum(a), lum(b)) + 1e-5f; }

SwagGI::Material materialOf(const material::GISurface& s, Color tint) {
    SwagGI::Material m;
    m.albedo = rgb(s.albedo);
    if (s.tinted) {
        const Vector3 t = linear(tint, 1.0f);
        m.albedo = {m.albedo.r * t.x, m.albedo.g * t.y, m.albedo.b * t.z};
    }
    m.emissive = rgb(s.emissive);
    m.emissiveStr = s.emissiveStrength;
    return m;
}

} // namespace

void GlobalIllumination::setDefaultJobs(Jobs* jobs) noexcept { gDefaultJobs = jobs; }

GlobalIllumination::GlobalIllumination(MaterialLibrary& materials) : materials_(materials), capture_(materials) {}

GlobalIllumination::~GlobalIllumination() { release(); }

void GlobalIllumination::release() {
    worker_.reset(); // finishes its update first
    if (atlas_.id) UnloadTexture(atlas_);
    atlas_ = {};
    frame_ = {};
    uploaded_ = geometryHash_ = 0;
    nextGeometryCheck_ = 0;
    skyKey_ = {};
    emitters_.clear();
}

void GlobalIllumination::configure(const GlobalIlluminationSettings& settings) {
    settings_ = settings;
    settings_.probes.sanitize();
    if (!settings_.enabled) {
        release();
        return;
    }
    if (worker_) worker_->configure(settings_.probes.gi);
    frame_.intensity = settings_.intensity;
}

void GlobalIllumination::update(const Scene& scene, const Environment& env, const SkyState* sky, const SkySettings& skySettings, Vector3 focus) {
    if (!settings_.enabled) return;
    ENG_PROFILE("Global Illumination");
    if (!worker_) worker_ = std::make_unique<GIWorker>(settings_.probes.gi);
    worker_->setJobs(gDefaultJobs);
    {
        ENG_PROFILE("GI Wait");
        worker_->finish(); // usually long done: it had a whole frame
    }
    const GIWorker::Stats& st = worker_->stats();
    ENG_PROFILE_COUNT("GI probes re-lit", st.probes);
    ENG_PROFILE_COUNT("GI update ms (workers)", st.totalMs);
    ENG_PROFILE_COUNT("GI threads", st.threads);
    if (worker_->packed().version != uploaded_) {
        ENG_PROFILE("GI Upload");
        upload(worker_->packed());
    }
    {
        ENG_PROFILE("GI Gather");
        gatherStatic(scene);
        gatherEmitters(scene);
    }
    {
        ENG_PROFILE("GI Sky");
        gatherSky(env, sky, skySettings);
    }
    std::vector<SwagGI::Light> lights;
    if (env.lightIntensity > 0.0f) { // the sun or moon
        SwagGI::Light l;
        l.type = SwagGI::Light::Type::Directional;
        l.dir = vec(Vector3Normalize(env.lightDir));
        const Vector3 c = linear(env.lightColor, env.lightIntensity);
        l.color = {c.x, c.y, c.z};
        lights.push_back(l);
    }
    worker_->setLights(std::move(lights));

    const double now = GetTime();
    const float dt = lastUpdate_ < 0 ? 1.0f / 60.0f : static_cast<float>(std::min(now - lastUpdate_, 0.25));
    lastUpdate_ = now;
    worker_->start(dt, vec(focus));
}

void GlobalIllumination::upload(const GIPacked& packed) {
    if (packed.atlas.empty()) return;
    if (atlas_.id && (atlas_.width != packed.size.width || atlas_.height != packed.size.height)) {
        UnloadTexture(atlas_);
        atlas_ = {};
    }
    if (!atlas_.id) {
        atlas_.id = rlLoadTexture(packed.atlas.data(), packed.size.width, packed.size.height, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32, 1);
        atlas_.width = packed.size.width;
        atlas_.height = packed.size.height;
        atlas_.mipmaps = 1;
        atlas_.format = PIXELFORMAT_UNCOMPRESSED_R32G32B32A32;
        SetTextureFilter(atlas_, TEXTURE_FILTER_POINT); // texelFetch only, but keep it exact
        SetTextureWrap(atlas_, TEXTURE_WRAP_CLAMP);
    } else {
        UpdateTexture(atlas_, packed.atlas.data());
    }
    frame_.texture = atlas_.id;
    frame_.levels = packed.levels;
    frame_.normalBias = packed.normalBias;
    frame_.visMargin = packed.visMargin;
    frame_.intensity = settings_.intensity;
    uploaded_ = packed.version;
}

void GlobalIllumination::gatherStatic(const Scene& scene) {
    const double now = GetTime();
    if (now < nextGeometryCheck_) return;
    nextGeometryCheck_ = now + 0.25; // moving a static wall in the editor shows up within a quarter second
    const uint64_t hash = staticGeometryHash(scene, materials_);
    if (hash == geometryHash_ && geometryHash_ != 0) return;
    geometryHash_ = hash ? hash : 1;
    std::vector<GIMesh> meshes;
    for (StaticMesh& m : collectStaticGeometry(scene, materials_)) {
        GIMesh g;
        g.vertices.reserve(m.vertices.size());
        for (const Vector3& v : m.vertices) g.vertices.push_back(vec(v));
        g.indices.assign(m.indices.begin(), m.indices.end());
        g.material = materialOf(m.surface, WHITE); // collectStaticGeometry already tinted it
        g.occludes = true;
        meshes.push_back(std::move(g));
    }
    worker_->setStatic(std::move(meshes));
}

const material::GISurface& GlobalIllumination::surfaceOf(const std::string& material) {
    CachedSurface& c = surfaces_[material];
    if (const double now = GetTime(); c.at == 0 || now - c.at > 1.0) { // material edits show within a second
        c.surface = materials_.giSurface(material);
        c.at = now;
    }
    return c.surface;
}

void GlobalIllumination::gatherEmitters(const Scene& scene) {
    emitters_.clear();
    if (settings_.dynamicEmitters) {
        const auto& reg = scene.registry();
        const AssetManager& assets = scene.assets();
        for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>(entt::exclude<Inactive>).each()) {
            if (mr.isStatic) continue; // part of the static scene already
            const material::GISurface& s = surfaceOf(mr.material);
            if (s.emissiveStrength * std::max({s.emissive[0], s.emissive[1], s.emissive[2]}) < 0.05f) continue;
            const Model* model = assets.get(mr.model);
            if (!model) continue;
            auto [it, fresh] = bounds_.try_emplace(model);
            if (fresh) it->second = GetModelBoundingBox(*model);
            const BoundingBox b = it->second;
            const Matrix world = MatrixMultiply(model->transform, hierarchy::worldMatrix(reg, e));
            Vector3 mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
            for (int i = 0; i < 8; ++i) {
                const Vector3 p = Vector3Transform({i & 1 ? b.max.x : b.min.x, i & 2 ? b.max.y : b.min.y, i & 4 ? b.max.z : b.min.z}, world);
                mn = Vector3Min(mn, p), mx = Vector3Max(mx, p);
            }
            emitters_.push_back({vec(mn), vec(mx), materialOf(s, mr.tint)});
        }
    }
    worker_->setEmitters(emitters_, settings_.emitterReach);
}

void GlobalIllumination::gatherSky(const Environment& env, const SkyState* sky, const SkySettings& skySettings) {
    const Vector3 skyLin = linear(env.ambientSky, env.ambientIntensity), groundLin = linear(env.ambientGround, env.ambientIntensity);
    const bool useCapture = sky && skySettings.enabled;
    if (useCapture && capture_.stale(skySettings, *sky)) capture_.capture(skySettings, *sky, static_cast<float>(GetTime()));
    const bool captured = useCapture && capture_.valid();
    const uint64_t version = captured ? capture_.version() : 0;
    if (skyKey_.set && skyKey_.capture == version && near(skyKey_.sky, skyLin, 0.03f) && near(skyKey_.ground, groundLin, 0.03f)) return;
    skyKey_ = {version, skyLin, groundLin, true};

    // The captured sky's shape (blue zenith, glow on the sun's side), scaled so its upper half
    // averages the ambient sky color: open ground then gets what it would without GI.
    float scale = 1.0f;
    if (captured) {
        float sum = 0;
        constexpr int kSamples = 256;
        int n = 0;
        for (int i = 0; i < kSamples; ++i) {
            const SwagGI::Vec3 d = SwagGI::fibSphere(i, kSamples);
            if (d.y <= 0) continue;
            sum += lum(capture_.radiance({d.x, d.y, d.z}));
            ++n;
        }
        scale = lum(skyLin) / std::max(sum / static_cast<float>(std::max(n, 1)), 1e-5f);
    }
    const SkyCapture* cap = captured ? &capture_ : nullptr;
    worker_->setSky([cap, scale, skyLin, groundLin](SwagGI::Vec3 d) {
        const float len = std::sqrt(d.lenSq());
        const float t = std::clamp((d.y / std::max(len, 1e-6f) + 0.08f) / 0.16f, 0.0f, 1.0f); // horizon blend
        const Vector3 up = cap ? Vector3Scale(cap->radiance({d.x, std::max(d.y, 0.0f), d.z}), scale) : skyLin;
        const Vector3 c = Vector3Lerp(groundLin, up, t * t * (3 - 2 * t));
        return SwagGI::RGB{c.x, c.y, c.z};
    });
}

} // namespace eng
