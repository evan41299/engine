#include "engine/scene/Particles.hpp"

#include <algorithm>
#include <cmath>

#include "engine/core/Jobs.hpp"
#include "engine/core/Profiler.hpp"
#include "engine/scene/Hierarchy.hpp"

namespace eng::particles {

namespace {

using Emitter = ParticleEmitter;

/// xorshift32: [0, 1)
float unit(uint32_t& s) noexcept {
    s ^= s << 13, s ^= s >> 17, s ^= s << 5;
    return static_cast<float>(s >> 8) * (1.0f / 16777216.0f);
}
float centered(uint32_t& s) noexcept { return unit(s) * 2.0f - 1.0f; } // [-1, 1)

struct Job {
    const Emitter* emitter;
    ParticleState* state;
    Matrix world;
    Quaternion rotation;
};

/// Drops dead particles (keeping the rest in order) and ages the living.
void age(ParticleState& p, float dt) {
    size_t w = 0;
    for (size_t i = 0, n = p.count(); i < n; ++i) {
        const float a = p.age[i] + dt;
        if (a >= p.life[i]) continue;
        p.position[w] = p.position[i], p.velocity[w] = p.velocity[i], p.age[w] = a, p.life[w] = p.life[i];
        p.size[w] = p.size[i], p.angle[w] = p.angle[i], p.spin[w] = p.spin[i];
        ++w;
    }
    for (auto* v : {&p.age, &p.life, &p.size, &p.angle, &p.spin}) v->resize(w);
    p.position.resize(w), p.velocity.resize(w);
}

void integrate(const Job& j, float dt) {
    const Emitter& c = *j.emitter;
    ParticleState& p = *j.state;
    Vector3 g{0.0f, -9.81f * c.gravity * dt, 0.0f};
    if (!c.worldSpace) g = Vector3RotateByQuaternion(g, QuaternionInvert(j.rotation)); // down, in the emitter's space
    const float damp = 1.0f / (1.0f + c.drag * dt);
    for (size_t i = 0, n = p.count(); i < n; ++i) {
        Vector3& v = p.velocity[i];
        v = Vector3Scale(Vector3Add(v, g), damp);
        p.position[i] = Vector3Add(p.position[i], Vector3Scale(v, dt));
        p.angle[i] += p.spin[i] * dt;
    }
}

int owed(const Emitter& c, ParticleState& p, float dt) {
    if (!c.playing) return 0;
    if (c.mode == Emitter::Mode::Continuous) {
        p.spawnDebt = std::min(p.spawnDebt + c.rate * dt, static_cast<float>(c.maxParticles)); // a hitch doesn't flood
        const int n = static_cast<int>(p.spawnDebt);
        p.spawnDebt -= static_cast<float>(n);
        return n;
    }
    if (p.burstDone || (p.burstTimer -= dt) > 0.0f) return 0;
    if (c.burstInterval > 0.0f) p.burstTimer = std::max(p.burstTimer + c.burstInterval, 0.0f);
    else p.burstDone = true;
    return c.burstCount;
}

void spawn(const Job& j, int count) {
    const Emitter& c = *j.emitter;
    ParticleState& p = *j.state;
    count = std::min(count, c.maxParticles - static_cast<int>(p.count()));
    if (count <= 0) return;
    const float cosMax = std::cos(std::clamp(c.spread, 0.0f, 180.0f) * DEG2RAD);
    uint32_t& r = p.rng;
    for (int k = 0; k < count; ++k) {
        Vector3 at{};
        if (c.shape == Emitter::Shape::Box) at = Vector3Scale({centered(r), centered(r), centered(r)}, c.radius);
        else if (c.shape == Emitter::Shape::Sphere) { // uniform in the ball
            do at = {centered(r), centered(r), centered(r)};
            while (Vector3LengthSqr(at) > 1.0f);
            at = Vector3Scale(at, c.radius);
        }
        // uniform over the cap within `spread` of +Y
        const float y = 1.0f - unit(r) * (1.0f - cosMax), ring = std::sqrt(std::max(0.0f, 1.0f - y * y)), phi = unit(r) * 2.0f * PI;
        Vector3 v = Vector3Scale({ring * std::cos(phi), y, ring * std::sin(phi)}, c.speed * (1.0f + c.speedRandom * centered(r)));
        if (c.worldSpace) at = Vector3Transform(at, j.world), v = Vector3RotateByQuaternion(v, j.rotation);
        p.position.push_back(at);
        p.velocity.push_back(v);
        p.age.push_back(0.0f);
        p.life.push_back(std::max(c.lifetime * (1.0f + c.lifetimeRandom * centered(r)), 0.01f));
        p.size.push_back(1.0f + c.sizeRandom * centered(r));
        p.angle.push_back(unit(r) * 2.0f * PI);
        p.spin.push_back(c.spin * centered(r));
    }
}

void build(const Job& j) {
    const Emitter& c = *j.emitter;
    ParticleState& p = *j.state;
    const size_t n = p.count();
    p.instances.resize(n);
    Vector3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    const float a0[4]{c.colorStart.r / 255.0f, c.colorStart.g / 255.0f, c.colorStart.b / 255.0f, c.colorStart.a / 255.0f};
    const float a1[4]{c.colorEnd.r / 255.0f, c.colorEnd.g / 255.0f, c.colorEnd.b / 255.0f, c.colorEnd.a / 255.0f};
    for (size_t i = 0; i < n; ++i) {
        const float age = p.age[i], life = p.life[i], t = age / life;
        const float fade = (c.fadeIn > 0.0f ? std::min(age / c.fadeIn, 1.0f) : 1.0f) * (c.fadeOut > 0.0f ? std::min((life - age) / c.fadeOut, 1.0f) : 1.0f);
        const float s = std::max((c.sizeStart + (c.sizeEnd - c.sizeStart) * t) * p.size[i], 0.0f);
        const Vector3 at = c.worldSpace ? p.position[i] : Vector3Transform(p.position[i], j.world);
        Instance& in = p.instances[i];
        std::fill(std::begin(in.model), std::end(in.model), 0.0f);
        in.model[0] = in.model[5] = s, in.model[10] = in.model[15] = 1.0f;
        in.model[12] = at.x, in.model[13] = at.y, in.model[14] = at.z;
        for (int k = 0; k < 4; ++k) in.tint[k] = a0[k] + (a1[k] - a0[k]) * t;
        in.tint[3] *= fade;
        in.data[0] = in.data[1] = 0.0f, in.data[2] = p.angle[i], in.data[3] = t;
        const Vector3 h{s, s, s}; // a spinning card stays inside its size in every direction
        lo = Vector3Min(lo, Vector3Subtract(at, h)), hi = Vector3Max(hi, Vector3Add(at, h));
    }
    p.boundsMin = n ? lo : Vector3{}, p.boundsMax = n ? hi : Vector3{};
}

void run(const Job& j, float dt) {
    age(*j.state, dt);
    integrate(j, dt);
    spawn(j, owed(*j.emitter, *j.state, dt));
    build(j);
}

} // namespace

void update(entt::registry& reg, float dt) {
    ENG_PROFILE("Particles");
    dt = std::clamp(dt, 0.0f, 0.1f);
    std::vector<Job> jobs;
    for (auto [e, c] : reg.view<const Emitter>(entt::exclude<Inactive>).each()) {
        auto* p = reg.try_get<ParticleState>(e);
        if (!p) {
            p = &reg.emplace<ParticleState>(e);
            p->rng = (0x9E3779B9u ^ (entt::to_integral(e) * 2654435761u)) | 1u; // never 0 (xorshift's fixed point)
        }
        if (p->renderer.material != c.material) p->renderer.material = c.material;
        p->renderer.castShadow = false;
        const auto pose = hierarchy::worldPose(reg, e);
        jobs.push_back({&c, p, hierarchy::worldMatrix(reg, e), pose.rotation});
    }
    // Emitters that lost their component (removed in the inspector) drop their particles.
    for (auto [e, p] : reg.view<ParticleState>(entt::exclude<Emitter>).each()) reg.remove<ParticleState>(e);

    Jobs* workers = Jobs::shared();
    if (!workers || !workers->running() || jobs.size() < 2) {
        for (const Job& j : jobs) run(j, dt);
        return;
    }
    workers->scheduler().parallel_for(0, static_cast<uint32_t>(jobs.size()), 1, [&](uint32_t a, uint32_t b, quilt::TaskContext&) {
        for (uint32_t i = a; i < b; ++i) run(jobs[i], dt);
    });
}

void reset(entt::registry& reg, entt::entity e) {
    if (reg.valid(e)) reg.remove<ParticleState>(e);
}

size_t alive(const entt::registry& reg) {
    size_t n = 0;
    for (auto [e, p] : reg.view<const ParticleState>().each()) n += p.count();
    return n;
}

} // namespace eng::particles
