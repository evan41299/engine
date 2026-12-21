#include "engine/scene/Particles.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <utility>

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

bool expired(const Emitter& c, const ParticleState& p) { return c.duration > 0.0f && p.elapsed >= c.duration; }

/// What its schedule spawns this step (rate or bursts), while emitting.
int scheduled(const Emitter& c, ParticleState& p, float dt) {
    if (!c.playing || expired(c, p)) return 0;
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

int owed(const Emitter& c, ParticleState& p, float dt) { return std::exchange(p.pending, 0) + scheduled(c, p, dt); }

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
    // The entity's scale scales its particles (its biggest axis: a squashed emitter keeps round cards).
    const float scale = std::max({Vector3Length({j.world.m0, j.world.m1, j.world.m2}), Vector3Length({j.world.m4, j.world.m5, j.world.m6}),
                                  Vector3Length({j.world.m8, j.world.m9, j.world.m10})});
    const float a0[4]{c.colorStart.r / 255.0f, c.colorStart.g / 255.0f, c.colorStart.b / 255.0f, c.colorStart.a / 255.0f};
    const float a1[4]{c.colorEnd.r / 255.0f, c.colorEnd.g / 255.0f, c.colorEnd.b / 255.0f, c.colorEnd.a / 255.0f};
    for (size_t i = 0; i < n; ++i) {
        const float age = p.age[i], life = p.life[i], t = age / life;
        const float fade = (c.fadeIn > 0.0f ? std::min(age / c.fadeIn, 1.0f) : 1.0f) * (c.fadeOut > 0.0f ? std::min((life - age) / c.fadeOut, 1.0f) : 1.0f);
        const float s = std::max((c.sizeStart + (c.sizeEnd - c.sizeStart) * t) * p.size[i] * scale, 0.0f);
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
    j.state->elapsed += dt;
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

void emit(entt::registry& reg, entt::entity e, int count) {
    if (!reg.valid(e) || !reg.all_of<Emitter>(e) || count <= 0) return;
    reg.get_or_emplace<ParticleState>(e).pending += count;
}

std::vector<entt::entity> finished(const entt::registry& reg) {
    std::vector<entt::entity> out;
    for (auto [e, c, p] : reg.view<const Emitter, const ParticleState>().each()) {
        if (!c.destroyWhenDone || p.count() || p.pending) continue;
        const bool more = c.playing && !expired(c, p) && (c.mode == Emitter::Mode::Continuous || c.burstInterval > 0.0f || !p.burstDone);
        if (!more) out.push_back(e);
    }
    return out;
}

namespace {

constexpr std::array<std::string_view, 9> kPresets{"Fire", "Smoke", "Sparks", "Embers", "Magic", "Dust", "Confetti", "Explosion", "Poof"};

bool same(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

} // namespace

std::span<const std::string_view> presetNames() { return kPresets; }

std::optional<ParticleEmitter> preset(std::string_view name) {
    using M = Emitter::Mode;
    using S = Emitter::Shape;
    static constexpr const char* kSpark = "engine:materials/ParticleSpark.mat.json";
    Emitter p;
    const auto colors = [&](Color a, Color b) { p.colorStart = a, p.colorEnd = b; };
    const auto life = [&](float seconds, float in, float out) { p.lifetime = seconds, p.fadeIn = in, p.fadeOut = out; };
    const auto size = [&](float a, float b) { p.sizeStart = a, p.sizeEnd = b; };
    if (same(name, "Fire")) {
        p.rate = 70, p.shape = S::Sphere, p.radius = 0.22f, p.spread = 10, p.speed = 1.3f, p.gravity = -0.3f, p.spin = 1.5f;
        life(0.9f, 0.12f, 0.45f), size(0.7f, 0.15f), colors({255, 190, 70, 255}, {255, 40, 10, 255});
        p.material = "engine:materials/ParticleFire.mat.json";
    } else if (same(name, "Smoke")) {
        p.rate = 9, p.shape = S::Sphere, p.radius = 0.2f, p.spread = 12, p.speed = 0.7f, p.gravity = -0.08f, p.drag = 0.25f, p.spin = 0.6f;
        life(4.5f, 0.6f, 1.5f), size(0.5f, 2.2f), colors({70, 68, 66, 170}, {150, 150, 155, 0});
        p.material = Emitter::kLit;
    } else if (same(name, "Sparks")) {
        p.mode = M::Burst, p.burstCount = 160, p.burstInterval = 1.5f, p.spread = 28, p.speed = 7.5f, p.speedRandom = 0.35f;
        p.gravity = 1.0f, p.drag = 0.2f, life(1.7f, 0.0f, 0.4f), size(0.14f, 0.03f), colors({255, 250, 200, 255}, {255, 120, 30, 255});
    } else if (same(name, "Embers")) {
        p.rate = 10, p.spread = 25, p.speed = 2.2f, p.gravity = -0.15f, p.drag = 0.6f, life(2.5f, 0.05f, 0.8f), size(0.07f, 0.03f);
        colors({255, 210, 120, 255}, {255, 70, 20, 255}), p.material = kSpark;
    } else if (same(name, "Magic")) {
        p.rate = 60, p.shape = S::Sphere, p.radius = 0.9f, p.spread = 180, p.speed = 0.25f, p.spin = 2.0f, life(1.8f, 0.5f, 0.8f);
        size(0.05f, 0.22f), colors({90, 220, 255, 255}, {220, 80, 255, 255}), p.material = kSpark;
    } else if (same(name, "Dust")) {
        p.rate = 25, p.maxParticles = 400, p.shape = S::Box, p.radius = 1.6f, p.spread = 180, p.speed = 0.06f, p.lifetimeRandom = 0.4f;
        life(7.0f, 2.0f, 2.0f), size(0.05f, 0.05f), colors({255, 240, 210, 255}, {255, 240, 210, 255});
        p.material = "engine:materials/ParticleDust.mat.json";
    } else if (same(name, "Confetti")) {
        p.mode = M::Burst, p.burstCount = 140, p.burstInterval = 3.0f, p.spread = 35, p.speed = 8, p.speedRandom = 0.4f, p.gravity = 0.35f;
        p.drag = 1.6f, p.sizeRandom = 0.3f, p.spin = 9, life(3.5f, 0.0f, 0.7f), size(0.16f, 0.16f);
        colors({255, 80, 160, 255}, {255, 230, 60, 255}), p.material = "engine:materials/ParticleConfetti.mat.json";
    } else if (same(name, "Explosion")) {
        p.mode = M::Burst, p.burstCount = 220, p.burstInterval = 2.5f, p.shape = S::Sphere, p.radius = 0.3f, p.spread = 180, p.speed = 9;
        p.speedRandom = 0.5f, p.drag = 3.0f, p.gravity = -0.1f, p.spin = 2.0f, life(1.1f, 0.0f, 0.6f), size(0.9f, 0.2f);
        colors({255, 240, 160, 255}, {255, 60, 10, 255}), p.material = "engine:materials/ParticleFire.mat.json";
    } else if (same(name, "Poof")) {
        p.mode = M::Burst, p.burstCount = 24, p.burstInterval = 2.0f, p.shape = S::Sphere, p.radius = 0.3f, p.spread = 180, p.speed = 2.5f;
        p.drag = 4.0f, p.gravity = -0.1f, p.spin = 1.0f, life(1.2f, 0.05f, 0.7f), size(0.6f, 1.1f);
        colors({235, 235, 240, 200}, {200, 200, 210, 0}), p.material = Emitter::kLit;
    } else {
        return std::nullopt;
    }
    return p;
}

ParticleEmitter oneShot(ParticleEmitter p) {
    if (p.mode == Emitter::Mode::Burst) p.burstInterval = 0.0f;
    else if (p.duration <= 0.0f) p.duration = 1.0f;
    p.playing = p.destroyWhenDone = true;
    return p;
}

size_t alive(const entt::registry& reg) {
    size_t n = 0;
    for (auto [e, p] : reg.view<const ParticleState>().each()) n += p.count();
    return n;
}

} // namespace eng::particles
