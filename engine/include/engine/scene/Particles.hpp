#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <entt/entity/registry.hpp>

#include "engine/render/Instancing.hpp"
#include "engine/scene/Components.hpp"

// CPU particles: each ParticleEmitter's particles live in a ParticleState (arrays per field), are
// moved on the job workers (one emitter per task) and drawn by SceneRenderer as one instanced draw of
// builtin:quad per emitter. The material's vertex section turns each instance to the camera
// (include/billboard.glsl); include/particle.glsl reads the per-particle rotation and age.
namespace eng {

/// A ParticleEmitter's live particles (runtime only, never saved: removing it starts the emitter over).
struct ParticleState {
    // one entry per particle; positions in world space, or the emitter's local space (!worldSpace)
    std::vector<Vector3> position, velocity;
    std::vector<float> age, life, size, angle, spin; // size: this particle's random size factor
    std::vector<Instance> instances; // this frame's draw, world space (model: position + size; data.zw: angle, age 0..1)
    Vector3 boundsMin{}, boundsMax{};
    MeshRenderer renderer; // the emitter's material, no shadow: what SceneRenderer draws builtin:quad with
    float spawnDebt = 0.0f; // fractional particles owed (Continuous)
    float elapsed = 0.0f;   // seconds since it started (ParticleEmitter::duration)
    int pending = 0;        // asked for by scripts (particles::emit), spawned at the next update
    float burstTimer = 0.0f;
    bool burstDone = false;
    uint32_t rng = 0;

    [[nodiscard]] size_t count() const noexcept { return age.size(); }
};

namespace particles {

/// Ages, moves, spawns and kills every active emitter's particles by `dt` seconds and builds their
/// instances. Main thread (it adds ParticleState); the emitters run on Jobs::shared() when there are several.
void update(entt::registry& reg, float dt);
/// Starts an emitter over: no particles, its burst fires again.
void reset(entt::registry& reg, entt::entity e);
/// Particles alive in the scene.
[[nodiscard]] size_t alive(const entt::registry& reg);
/// Spawns `count` more at the next update, whatever its mode, emitting or not (scripts: me.emit(n), me.burst()).
void emit(entt::registry& reg, entt::entity e, int count);
/// Emitters with destroyWhenDone that have stopped for good: nothing alive, nothing more coming.
[[nodiscard]] std::vector<entt::entity> finished(const entt::registry& reg);

/// Ready-made effects (the quick menu's VFX section, world.effect): Fire, Smoke, Sparks... by name, any case.
[[nodiscard]] std::span<const std::string_view> presetNames();
[[nodiscard]] std::optional<ParticleEmitter> preset(std::string_view name);
/// The same effect, made to play once and go (world.effect): one burst, or a second of a continuous one.
[[nodiscard]] ParticleEmitter oneShot(ParticleEmitter p);

} // namespace particles
} // namespace eng
