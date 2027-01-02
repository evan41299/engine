#include "engine/render/GlobalIllumination.hpp"
#include "engine/gfx/Gfx.hpp"

#include <algorithm>
#include <cmath>

#include <raymath.h>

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

SwagGI::Material materialOf(const material::GISurface& s, Color tint) { // tint: albedo only (as in MasterLit)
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
    uploaded_ = geometryHash_ = subsystemHash_ = 0;
    statics_.clear();
    subsystemMeshes_.clear();
    nextGeometryCheck_ = 0;
    skyKey_ = {};
}

void GlobalIllumination::configure(const GlobalIlluminationSettings& settings) {
    settings_ = settings;
    settings_.probes.sanitize();
    if (!settings_.enabled) {
        release();
        return;
    }
    if (worker_) worker_->configure(settings_.probes.gi);
    appliedShare_ = 1; // the full budget again: update() re-applies a share
    frame_.intensity = settings_.intensity;
}

void GlobalIllumination::update(const Scene& scene, const Environment& env, const SkyState* sky, const SkySettings& skySettings, Vector3 focus,
                                const std::vector<PointLight>& emitters, float emitterRange) {
    if (!settings_.enabled) return;
    ENG_PROFILE("Global Illumination");
    if (!worker_) worker_ = std::make_unique<GIWorker>(settings_.probes.gi), appliedShare_ = 1;
    if (share_ != appliedShare_) { // rare: only when split-screen players group differently
        SwagGI::GIConfig cfg = settings_.probes.gi;
        cfg.maxDirtyPerFrame = std::max(4, cfg.maxDirtyPerFrame / share_);
        worker_->configure(cfg);
        appliedShare_ = share_;
    }
    worker_->setJobs(gDefaultJobs);
    worker_->setAdaptive(true);
    worker_->setSmoothing(settings_.smoothing);
    // Never wait for it: an update still running (a burst of probes after something moved) keeps the
    // light as it is for now, and the frame goes on. Its next update starts when this one's done.
    if (worker_->inFlight()) {
        ENG_PROFILE_COUNT("GI update still running", 1);
        return;
    }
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
    const SwagGI::Vec3 f = worker_->packed().focus; // moves every frame: the shader's level weights follow it smoothly
    frame_.focus = {f.x, f.y, f.z};
    {
        ENG_PROFILE("GI Gather");
        gatherStatic(scene);
        std::vector<SwagGI::Light> points;
        if (settings_.dynamicEmitters)
            for (const PointLight& p : emitters) {
                SwagGI::Light l;
                if (p.cosOuter > -1.0f) { // a spot (points keep the default dir: sameLight compares it)
                    l.type = SwagGI::Light::Type::Spot;
                    l.dir = vec(p.direction);
                    l.innerCos = p.cosInner, l.outerCos = p.cosOuter;
                } else {
                    l.type = SwagGI::Light::Type::Point;
                }
                l.pos = vec(p.position);
                l.color = {p.color.x, p.color.y, p.color.z};
                l.range = p.range;
                l.radius = p.radius; // as the lit shader: no brighter than at the glowing object's own surface
                points.push_back(l);
            }
        worker_->setEmitterLights(std::move(points), emitterRange);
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
    if (packed.half.empty()) return;
    if (atlas_.id && (atlas_.width != packed.size.width || atlas_.height != packed.size.height)) {
        UnloadTexture(atlas_);
        atlas_ = {};
    }
    if (!atlas_.id) {
        atlas_.id = gfx::createTexture(packed.half.data(), packed.size.width, packed.size.height, PIXELFORMAT_UNCOMPRESSED_R16G16B16A16, 1);
        atlas_.width = packed.size.width;
        atlas_.height = packed.size.height;
        atlas_.mipmaps = 1;
        atlas_.format = PIXELFORMAT_UNCOMPRESSED_R16G16B16A16;
        SetTextureFilter(atlas_, TEXTURE_FILTER_POINT); // texelFetch only, but keep it exact
        SetTextureWrap(atlas_, TEXTURE_WRAP_CLAMP);
    } else {
        UpdateTexture(atlas_, packed.half.data());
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
    nextGeometryCheck_ = now + settings_.geometryInterval;
    // Per entity: only what changed is collected again, and only the probes near it re-lit.
    const auto toGI = [](StaticMesh& m, GIWorker::Box* box) -> std::shared_ptr<const GIMesh> {
        if (m.indices.empty()) return nullptr;
        auto g = std::make_shared<GIMesh>();
        g->vertices.reserve(m.vertices.size());
        SwagGI::Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
        for (const Vector3& v : m.vertices) {
            g->vertices.push_back(vec(v));
            lo = {std::min(lo.x, v.x), std::min(lo.y, v.y), std::min(lo.z, v.z)}, hi = {std::max(hi.x, v.x), std::max(hi.y, v.y), std::max(hi.z, v.z)};
        }
        g->indices.assign(m.indices.begin(), m.indices.end());
        g->material = materialOf(m.surface, WHITE); // already tinted
        g->occludes = true;
        if (box) *box = {lo, hi};
        return g;
    };
    const bool first = geometryHash_ == 0;
    bool changed = false, everything = first;
    std::vector<GIWorker::Box> moved;
    // `id` is part of the scene now: as last time (same key), or new or changed (where it was and where it is).
    const auto seen = [&](auto& was, auto& now_, const auto& id, uint64_t key, auto&& collect) {
        const auto it = was.find(id);
        if (it != was.end() && it->second.key == key) {
            now_.emplace(id, std::move(it->second));
            was.erase(it);
            return;
        }
        if (it != was.end()) {
            if (it->second.mesh) moved.push_back(it->second.box);
            was.erase(it);
        }
        StaticMesh m = collect();
        CachedStatic c{key, nullptr, {}};
        c.mesh = toGI(m, &c.box);
        if (c.mesh) moved.push_back(c.box);
        now_.emplace(id, std::move(c));
        changed = true;
    };
    const auto gone = [&](const auto& was) { // whatever seen() didn't take
        for (const auto& [id, c] : was)
            if (c.mesh) moved.push_back(c.box), changed = true;
    };
    std::unordered_map<entt::entity, CachedStatic> kept;
    kept.reserve(statics_.size());
    for (const StaticKey& k : staticGeometryKeys(scene, materials_)) seen(statics_, kept, k.entity, k.key, [&] { return collectStaticMesh(scene, materials_, k.entity); });
    gone(statics_);
    statics_ = std::move(kept);
    std::unordered_map<uint64_t, CachedStatic> parts;
    uint64_t which = 0;
    for (const auto& sub : scene.subsystems()) {
        const uint64_t salt = ++which * 0x9E3779B97F4A7C15ull;
        sub->visitStaticParts(materials_, [&](uint64_t id, uint64_t key, const std::function<StaticMesh()>& mesh) { seen(parts_, parts, id ^ salt, key, mesh); });
    }
    gone(parts_);
    parts_ = std::move(parts);
    if (const uint64_t sub = subsystemGeometryHash(scene, materials_); sub != subsystemHash_ || first) { // terrain: all of it
        subsystemHash_ = sub;
        subsystemMeshes_.clear();
        for (StaticMesh& m : collectSubsystemGeometry(scene, materials_))
            if (auto g = toGI(m, nullptr)) subsystemMeshes_.push_back(std::move(g));
        changed = everything = true;
    }
    if (!changed) return;
    geometryHash_ = 1;
    std::vector<std::shared_ptr<const GIMesh>> meshes = subsystemMeshes_;
    for (const auto& [e, c] : statics_)
        if (c.mesh) meshes.push_back(c.mesh);
    for (const auto& [id, c] : parts_)
        if (c.mesh) meshes.push_back(c.mesh);
    if (everything) moved.clear(); // re-traces it all
    ENG_PROFILE_COUNT("GI static changes", static_cast<int64_t>(moved.size()));
    worker_->setStatic(std::move(meshes), std::move(moved));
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
