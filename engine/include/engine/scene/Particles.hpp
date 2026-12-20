#pragma once
#include <cstddef>
#include <cstdint>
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

} // namespace particles
} // namespace eng
