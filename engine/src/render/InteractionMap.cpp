#include "engine/render/InteractionMap.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include <raymath.h>

#include "engine/core/Profiler.hpp"
#include "engine/game/Water.hpp"
#include "engine/gfx/Gfx.hpp"
#include "engine/physics/PhysicsWorld.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/render/PostChain.hpp"
#include "engine/render/ShaderBuild.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

namespace {

constexpr float kSimRate = 60.0f;                 // water simulation steps a second (fixed: the same ripples at any frame rate)
constexpr Vector4 kEmpty{1e9f, 0.0f, 0.0f, 0.0f}; // nothing pressed, flat water

template <class T> void set(const Shader& s, const char* name, const T& v, gfx::Uniform type) {
    gfx::setUniform(s, gfx::uniformLocation(s, name), &v, type);
}
void setInt(const Shader& s, const char* name, int v) { gfx::setUniform(s, gfx::uniformLocation(s, name), &v, gfx::Uniform::Int); }

/// The colour mask of a set of channels.
void mask(unsigned channels) {
    gfx::setColorWrite((channels & kInteractSnow) != 0, (channels & kInteractWater) != 0, (channels & kInteractWater) != 0, false);
}

/// A body's collider as the stamp shader takes it, its footprint's reach (xz) and its lowest point.
struct Stamp {
    int shape = 0;
    Vector3 center{}, axis{}, axisX{}, axisY{}, axisZ{}, halfSize{};
    float radius = 0.0f, reach = 0.0f, bottom = 0.0f;
    float push = 0.0f; // how far it pushes the water down (0: not moving through any)
};

} // namespace

bool InteractionMap::isWater(const entt::registry& reg, entt::entity e) const {
    if (!reg.valid(e)) return false;
    if (reg.all_of<WaterVolume>(e)) return true;
    const MeshRenderer* mr = reg.try_get<MeshRenderer>(e);
    return mr && (materials_.readsInteraction(mr->material) & kInteractWater) != 0;
}

InteractionMap::~InteractionMap() {
    release();
    if (shader_.id) gfx::unloadProgram(shader_);
    if (vao_) gfx::destroyVertexArray(vao_);
}

void InteractionMap::configure(const InteractionSettings& s) {
    InteractionSettings c{std::clamp(s.resolution, 128, 2048), std::clamp(s.coverage, 8.0f, 1024.0f)};
    if (c == settings_) return;
    settings_ = c;
    release(); // starts over at the new size
}

void InteractionMap::release() {
    for (auto& m : maps_)
        if (m.id) freeTarget(m);
    frame_ = {};
    active_ = 0;
    x_ = std::numeric_limits<int>::min();
    time_ = -1.0;
    simCarry_ = 0.0f;
    last_.clear();
}

bool InteractionMap::ready() {
    if (tried_) return shader_.id != 0;
    tried_ = true;
    const shader::Reader read = [this](const std::string& key) { return materials_.read(key); };
    const auto vs = shader::preprocess("engine:shaders/interaction.vs", read, shader::native());
    const auto fs = shader::preprocess("engine:shaders/interaction.fs", read, shader::native());
    if (!vs.problems.empty() || !fs.problems.empty()) return TraceLog(LOG_WARNING, "INTERACTION: its shaders are missing: no tracks or ripples"), false;
    shader_ = gfx::loadProgram(vs.code.c_str(), fs.code.c_str(), shader::bindings(vs, fs));
    if (gfx::isDefault(shader_)) shader_ = {};
    vao_ = gfx::createVertexArray(); // the quads come from gl_VertexIndex alone
    return shader_.id != 0;
}

void InteractionMap::quad(int x0, int z0, int x1, int z1) const {
    // World texels -> where they sit in the wrapping map: the rect, and copies a map's width over where it wraps.
    const int res = settings_.resolution;
    const auto floorDiv = [res](int a) { return a >= 0 ? a / res : -((-a + res - 1) / res); };
    const int bx = floorDiv(x0) * res, bz = floorDiv(z0) * res;
    set(shader_, "rect", Vector4{static_cast<float>(x0), static_cast<float>(z0), static_cast<float>(x1), static_cast<float>(z1)}, gfx::Uniform::Vec4);
    for (int sx = bx; sx < x1; sx += res)
        for (int sz = bz; sz < z1; sz += res) {
            set(shader_, "shift", Vector2{static_cast<float>(sx), static_cast<float>(sz)}, gfx::Uniform::Vec2);
            gfx::drawArrays(0, 6, 1);
        }
}

void InteractionMap::simulate(float dt) {
    // Fixed steps, at most three a frame (a hitch doesn't make the water explode or crawl).
    simCarry_ = std::min(simCarry_ + dt * kSimRate, 3.0f);
    const int res = settings_.resolution;
    for (; simCarry_ >= 1.0f; simCarry_ -= 1.0f) {
        const RenderTexture2D& from = maps_[cur_];
        cur_ ^= 1;
        BeginTextureMode(maps_[cur_]);
        gfx::flush();
        gfx::setDepthTest(false);
        gfx::setCulling(false); // the quad's winding flips with the map's mapping
        gfx::setColorWrite(true, true, true, true);
        gfx::setBlending(false);
        gfx::useProgram(shader_.id);
        gfx::bindVertexArray(vao_);
        gfx::bindTexture(0, from.texture.id);
        setInt(shader_, "prevMap", 0);
        setInt(shader_, "mode", 3);
        set(shader_, "wave", wave_, gfx::Uniform::Vec2);
        quad(x_, z_, x_ + res, z_ + res);
        gfx::bindTexture(0, 0);
        gfx::setCulling(true);
        EndTextureMode();
    }
}

void InteractionMap::update(const Scene& scene, const Camera3D& camera, const InteractionRequest& request) {
    const unsigned want = request.channels & (kInteractSnow | kInteractWater);
    if (!want) return release();
    if (!ready()) return;
    ENG_PROFILE_GPU("Interaction Map");
    const int res = settings_.resolution;
    const float texel = settings_.coverage / static_cast<float>(res);
    const bool water = (want & kInteractWater) != 0;
    // The maps: one, two while the water's simulated (a step reads one and writes the other).
    bool fresh = false;
    for (int i = 0; i < (water ? 2 : 1); ++i) {
        RenderTexture2D& m = maps_[i == 0 ? cur_ : cur_ ^ 1];
        if (m.id) continue;
        m = makeTarget(res, res, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32, false);
        SetTextureFilter(m.texture, TEXTURE_FILTER_POINT); // read with texelFetch
        fresh |= i == 0;
    }
    if (!water && maps_[cur_ ^ 1].id) freeTarget(maps_[cur_ ^ 1]); // water off: no second map
    if (!maps_[cur_].id) return release();
    if (fresh) active_ = 0, x_ = std::numeric_limits<int>::min();

    const double now = GetTime();
    const float dt = time_ < 0.0 ? 0.0f : static_cast<float>(std::min(now - time_, 0.25));
    time_ = now;

    // Ripples: stiffness (how fast they run; stable to 2), damping per step (1: ~1.5 s to settle at 60 steps a second).
    wave_ = {std::clamp(1.2f * request.waveSpeed, 0.1f, 1.95f), std::pow(0.985f, 1.0f / std::clamp(request.waveFade, 0.1f, 4.0f))};
    if (water && (active_ & kInteractWater)) simulate(dt);

    // The window: res x res world texels around the camera, its corner snapped to whole texels.
    const int x = static_cast<int>(std::floor(camera.position.x / texel)) - res / 2;
    const int z = static_cast<int>(std::floor(camera.position.z / texel)) - res / 2;
    BeginTextureMode(maps_[cur_]);
    gfx::flush();
    gfx::setDepthTest(false);
    gfx::setCulling(false);
    gfx::setBlending(false);
    gfx::useProgram(shader_.id);
    gfx::bindVertexArray(vao_);
    set(shader_, "res", static_cast<float>(res), gfx::Uniform::Float);
    set(shader_, "texel", texel, gfx::Uniform::Float);
    setInt(shader_, "mode", 0);
    set(shader_, "value", kEmpty, gfx::Uniform::Vec4);
    // Channels just turned on: empty everywhere. The rest only where the window scrolled (what wraps round is from a
    // map's width away); a jump: all of it.
    if (const unsigned added = want & ~active_; added && x_ != std::numeric_limits<int>::min()) mask(added), quad(x, z, x + res, z + res);
    mask(want);
    if (x_ == std::numeric_limits<int>::min() || std::abs(x - x_) >= res || std::abs(z - z_) >= res) quad(x, z, x + res, z + res);
    else {
        if (x > x_) quad(x_ + res, z, x + res, z + res);
        if (x < x_) quad(x, z, x_, z + res);
        if (z > z_) quad(x, z_ + res, x + res, z + res);
        if (z < z_) quad(x, z, x + res, z_);
    }
    x_ = x, z_ = z;
    active_ = want;
    gfx::setBlending(true); // (the blends below need it on: clearing turned it off)
    gfx::bindVertexArray(vao_);

    // The snow refills: its tracks' floor rises.
    if (const float fill = request.snowRefill * dt; (want & kInteractSnow) && fill > 0.0f) {
        gfx::setBlend(gfx::Blend::Sum);
        gfx::bindVertexArray(vao_); // (a blend change flushes raylib's batch, which unbinds it)
        mask(kInteractSnow);
        set(shader_, "value", Vector4{fill, 0.0f, 0.0f, 0.0f}, gfx::Uniform::Vec4);
        quad(x, z, x + res, z + res);
    }

    // The bodies, measured once: each channel's pass then draws them all with its own blend.
    std::vector<Stamp> stamps;
    const auto& reg = scene.registry();
    const float x0 = static_cast<float>(x) * texel, z0 = static_cast<float>(z) * texel, span = settings_.coverage;
    std::unordered_map<uint32_t, Vector3> seen;
    contacts_.clear();
    const bool snow = (want & kInteractSnow) != 0;
    for (auto [e, body, collider, tr] : reg.view<const RigidBody, const Collider, const TransformComponent>(entt::exclude<Inactive>).each()) {
        if (body.type == BodyType::Static || collider.trigger) continue;
        const Matrix m = hierarchy::worldMatrix(reg, e);
        Stamp s;
        s.center = {m.m12, m.m13, m.m14};
        const Vector3 ax{m.m0, m.m1, m.m2}, ay{m.m4, m.m5, m.m6}, az{m.m8, m.m9, m.m10};
        const Vector3 scale{Vector3Length(ax), Vector3Length(ay), Vector3Length(az)};
        if (collider.shape == ColliderShape::Sphere) {
            s.shape = 0, s.radius = collider.radius * std::max({scale.x, scale.y, scale.z});
            s.reach = s.radius, s.bottom = s.center.y - s.radius;
        } else if (collider.shape == ColliderShape::Capsule) {
            s.shape = 1, s.radius = collider.radius * std::max(scale.x, scale.z);
            s.axis = Vector3Scale(Vector3Normalize(ay), std::max(collider.halfExtents.y * scale.y - s.radius, 0.001f));
            s.reach = s.radius + std::sqrt(s.axis.x * s.axis.x + s.axis.z * s.axis.z), s.bottom = s.center.y - std::abs(s.axis.y) - s.radius;
        } else { // a box (a hull: its box)
            s.shape = 2, s.halfSize = Vector3Multiply(collider.halfExtents, scale);
            s.axisX = Vector3Normalize(ax), s.axisY = Vector3Normalize(ay), s.axisZ = Vector3Normalize(az);
            s.reach = Vector3Length(s.halfSize);
            s.bottom = s.center.y - (std::abs(s.axisX.y) * s.halfSize.x + std::abs(s.axisY.y) * s.halfSize.y + std::abs(s.axisZ.y) * s.halfSize.z);
        }
        if (s.center.x + s.reach < x0 || s.center.x - s.reach > x0 + span || s.center.z + s.reach < z0 || s.center.z - s.reach > z0 + span) continue;
        const auto id = static_cast<uint32_t>(entt::to_integral(e));
        seen[id] = s.center;
        // Moving: its wake pushes the water down and it kicks up spray (contacts_) where it stands on something in the
        // snow, or in water: standing on a water material (or any ground while it's wet), or wading in a body of water.
        if (const auto was = last_.find(id); (water || snow) && was != last_.end() && dt > 0.0f) {
            const Vector3 step = Vector3Subtract(s.center, was->second);
            const float moved = Vector3Length(step);
            if (moved > 0.002f && moved < 2.0f) {
                const Vector3 v = Vector3Scale(step, 1.0f / dt);
                const float size = std::min(s.reach, 2.0f), depth = std::max(request.snowDepth, 0.0f);
                bool wet = false;
                const auto splash = [&](float surface) {
                    if (wet) return;
                    wet = true;
                    s.push = -std::min(moved * 0.06f, 0.03f) * std::clamp(request.wake, 0.0f, 4.0f);
                    contacts_.push_back({{s.center.x, surface, s.center.z}, v, size, kInteractWater});
                };
                if (const auto hit = scene.physics().raycast({s.center.x, s.center.y, s.center.z}, {0.0f, -(s.center.y - s.bottom) - 0.3f - depth, 0.0f}, id)) {
                    // Under a roof the weather doesn't reach: no snow lies there, the rain hasn't wet it (water
                    // materials still splash). Something solid straight overhead (within 60 m) counts.
                    bool covered = false, askedCover = false;
                    const auto underCover = [&] {
                        if (!askedCover) askedCover = true, covered = scene.physics().raycast({s.center.x, s.center.y + s.reach * 0.5f, s.center.z}, {0.0f, 60.0f, 0.0f}, id).has_value();
                        return covered;
                    };
                    const bool onWater = isWater(reg, static_cast<entt::entity>(hit->userData)) || (request.wetGround && !underCover());
                    if (water && onWater && s.bottom < hit->point.y + 0.15f) splash(hit->point.y);
                    if (snow && s.bottom < hit->point.y + depth + 0.05f && !underCover()) contacts_.push_back({{s.center.x, hit->point.y, s.center.z}, v, size, kInteractSnow});
                }
                if (water && !wet) // wading: in a trigger whose material is water, through its top (the surface)
                    for (const uint32_t other : scene.physics().overlapSphere({s.center.x, s.center.y, s.center.z}, s.reach)) {
                        const auto o = static_cast<entt::entity>(other);
                        const Collider* oc = reg.valid(o) ? reg.try_get<Collider>(o) : nullptr;
                        if (o == e || !oc || !oc->trigger || !isWater(reg, o)) continue;
                        const Matrix om = hierarchy::worldMatrix(reg, o);
                        const float top = om.m13 + std::abs(oc->halfExtents.y * om.m5) + std::abs(oc->halfExtents.x * om.m1) + std::abs(oc->halfExtents.z * om.m9);
                        if (s.bottom < top && top < s.center.y + s.reach) splash(top);
                    }
            }
        }
        stamps.push_back(s);
    }
    last_ = std::move(seen);

    const auto draw = [&](const Stamp& s) {
        setInt(shader_, "shape", s.shape);
        set(shader_, "center", s.center, gfx::Uniform::Vec3);
        set(shader_, "radius", s.radius, gfx::Uniform::Float);
        set(shader_, "axis", s.axis, gfx::Uniform::Vec3);
        set(shader_, "halfSize", s.halfSize, gfx::Uniform::Vec3);
        set(shader_, "axisX", s.axisX, gfx::Uniform::Vec3), set(shader_, "axisY", s.axisY, gfx::Uniform::Vec3), set(shader_, "axisZ", s.axisZ, gfx::Uniform::Vec3);
        const int tx0 = std::max(x, static_cast<int>(std::floor((s.center.x - s.reach) / texel))), tx1 = std::min(x + res, static_cast<int>(std::ceil((s.center.x + s.reach) / texel)));
        const int tz0 = std::max(z, static_cast<int>(std::floor((s.center.z - s.reach) / texel))), tz1 = std::min(z + res, static_cast<int>(std::ceil((s.center.z + s.reach) / texel)));
        if (tx0 < tx1 && tz0 < tz1) quad(tx0, tz0, tx1, tz1);
    };
    if (want & kInteractSnow) { // the lowest point of each over each texel (the map keeps the lower)
        gfx::setBlend(gfx::Blend::Min);
        gfx::bindVertexArray(vao_);
        mask(kInteractSnow);
        setInt(shader_, "mode", 1);
        for (const Stamp& s : stamps) draw(s);
    }
    if (water) { // pushed down where they move (added)
        gfx::setBlend(gfx::Blend::Sum);
        gfx::bindVertexArray(vao_);
        gfx::setColorWrite(false, true, false, false);
        setInt(shader_, "mode", 2);
        for (const Stamp& s : stamps)
            if (s.push != 0.0f) set(shader_, "value", Vector4{0.0f, s.push, 0.0f, 0.0f}, gfx::Uniform::Vec4), draw(s);
    }
    gfx::setColorWrite(true, true, true, true);
    gfx::setBlend(gfx::Blend::Alpha);
    gfx::bindVertexArray(0);
    gfx::useProgram(0);
    gfx::setCulling(true);
    EndTextureMode();

    frame_ = {maps_[cur_].texture.id, {texel, static_cast<float>(x), static_cast<float>(z), static_cast<float>(res)}, want, std::clamp(request.rippleLook, 0.0f, 4.0f)};
}

Vector4 InteractionMap::texelAt(Vector3 p) const {
    if (!maps_[cur_].id) return kEmpty;
    const int res = settings_.resolution;
    const float texel = settings_.coverage / static_cast<float>(res);
    const int tx = static_cast<int>(std::floor(p.x / texel)), tz = static_cast<int>(std::floor(p.z / texel));
    if (tx < x_ || tz < z_ || tx >= x_ + res || tz >= z_ + res) return kEmpty;
    Image img = LoadImageFromTexture(maps_[cur_].texture);
    const int wx = ((tx % res) + res) % res, wz = ((tz % res) + res) % res;
    const float* v = static_cast<const float*>(img.data) + (static_cast<size_t>(wz) * res + static_cast<size_t>(wx)) * 4;
    const Vector4 out{v[0], v[1], v[2], v[3]};
    UnloadImage(img);
    return out;
}

float InteractionMap::snowCeilingForTest(Vector3 p) const { return (active_ & kInteractSnow) ? texelAt(p).x : 1e9f; }
float InteractionMap::waterForTest(Vector3 p) const { return (active_ & kInteractWater) ? texelAt(p).y : 0.0f; }

} // namespace eng
