#include "engine/game/Water.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include <entt/entity/registry.hpp>
#include <raymath.h>

#include "engine/game/Registry.hpp"
#include "engine/physics/PhysicsWorld.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"

namespace eng {

void WaterVolume::fields(Fields& f) {
    f("density", density, {.min = 1.0f, .max = 20000.0f, .tip = "kg/m³ (fresh water 1000, sea 1025): bodies with a lower RigidBody density float, higher sink"});
    f("drag", drag, {.min = 0.0f, .max = 50.0f, .tip = "1/s: how fast the water slows what's in it"});
    f("angularDrag", angularDrag, {.min = 0.0f, .max = 50.0f, .tip = "1/s: how fast it stops what's in it turning"});
    f("current", current, {.speed = 0.05f, .tip = "m/s: the water's flow (a river): what's in it drifts along"});
    f("liftCharacters", liftCharacters, {.tip = "Characters (rotation-locked bodies, players) float too. Off: they wade through it, slowed, and walk on the bottom"});
}

namespace water {

void registerTypes() {
    static const bool once = [] { return game::registry().addComponent<WaterVolume>(), true; }();
    (void)once;
}

namespace {

constexpr float kGravity = 9.81f;
constexpr float kMaxRatio = 10.0f; // water / body density, at most: lighter bodies float as if this light (a stiffer
                                   // spring than a 60 Hz step holds steady)
constexpr float kBobDamping = 1.0f; // of critical: floaters settle without bouncing (the bob dies in about one swing)
constexpr float kStep = 1.0f / 60.0f;

Vec3f toPhys(Vector3 v) { return {v.x, v.y, v.z}; }
Vector3 fromPhys(Vec3f v) { return {v.x, v.y, v.z}; }

struct Volume {
    Matrix world, toLocal;
    Vector3 half;
    BoundingBox bounds;
    const WaterVolume* water;
};

} // namespace

void applyBuoyancy(entt::registry& reg, PhysicsWorld& physics) {
    std::vector<Volume> volumes;
    for (auto [e, w, col] : reg.view<const WaterVolume, const Collider>(entt::exclude<Inactive>).each()) {
        Volume v{hierarchy::worldMatrix(reg, e), {}, col.halfExtents, {}, &w};
        v.toLocal = MatrixInvert(v.world);
        v.bounds = {{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        for (int k = 0; k < 8; ++k) {
            const Vector3 c = Vector3Transform({k & 1 ? v.half.x : -v.half.x, k & 2 ? v.half.y : -v.half.y, k & 4 ? v.half.z : -v.half.z}, v.world);
            v.bounds.min = Vector3Min(v.bounds.min, c), v.bounds.max = Vector3Max(v.bounds.max, c);
        }
        volumes.push_back(v);
    }
    if (volumes.empty()) return;

    for (auto [e, rb, col, body] : reg.view<const RigidBody, const Collider, const PhysicsBody>(entt::exclude<Inactive, PhysicsOff>).each()) {
        if (rb.type != BodyType::Dynamic || col.trigger) continue;
        const Matrix m = hierarchy::worldMatrix(reg, e);
        const Vector3 scale{Vector3Length({m.m0, m.m1, m.m2}), Vector3Length({m.m4, m.m5, m.m6}), Vector3Length({m.m8, m.m9, m.m10})};
        // Its shape as eight cells (a 2 x 2 x 2 split of its box), each an eighth of its volume: where each is under
        // the surface pushes up there, so a lopsided float turns it.
        Vector3 h = col.halfExtents; // in local units
        float volume;
        if (col.shape == ColliderShape::Sphere) {
            const float r = col.radius * std::max({scale.x, scale.y, scale.z});
            h = Vector3Scale(Vector3{1, 1, 1}, col.radius), volume = 4.18879f * r * r * r;
        } else if (col.shape == ColliderShape::Capsule) {
            const float r = col.radius * std::max(scale.x, scale.z), half = std::max(col.halfExtents.y * scale.y, r);
            h = {col.radius, col.halfExtents.y, col.radius}, volume = 3.14159f * r * r * (2.0f * (half - r)) + 4.18879f * r * r * r;
        } else {
            volume = 8.0f * h.x * h.y * h.z * scale.x * scale.y * scale.z;
        }
        const Vector3 c = Vector3Transform({0, 0, 0}, m);
        const float reach = Vector3Length(Vector3Multiply(h, scale));
        const float mass = physics.mass(body.id);
        if (mass <= 0.0f || volume <= 1e-6f) continue;
        const float bodyDensity = mass / volume;
        const float cellVolume = volume / 8.0f, cellHeight = std::cbrt(cellVolume);
        const Vector3 v = fromPhys(physics.velocity(body.id)), w = fromPhys(physics.angularVelocity(body.id)), com = fromPhys(physics.centerOfMass(body.id));
        for (const Volume& vol : volumes) {
            if (c.x + reach < vol.bounds.min.x || c.x - reach > vol.bounds.max.x || c.z + reach < vol.bounds.min.z || c.z - reach > vol.bounds.max.z ||
                c.y - reach > vol.bounds.max.y || c.y + reach < vol.bounds.min.y)
                continue;
            const bool character = rb.lockRotation && !vol.water->liftCharacters; // wades: drag, no lift
            const float ratio = character ? 0.0f : std::min(vol.water->density / bodyDensity, kMaxRatio);
            float under = 0.0f; // the share of it under water
            for (int k = 0; k < 8; ++k) {
                const Vector3 p = Vector3Transform({k & 1 ? h.x * 0.5f : -h.x * 0.5f, k & 2 ? h.y * 0.5f : -h.y * 0.5f, k & 4 ? h.z * 0.5f : -h.z * 0.5f}, m);
                const Vector3 q = Vector3Transform(p, vol.toLocal);
                if (std::abs(q.x) > vol.half.x || std::abs(q.z) > vol.half.z || q.y < -vol.half.y) continue;
                const float surface = Vector3Transform({q.x, vol.half.y, q.z}, vol.world).y;
                const float f = std::clamp((surface - p.y) / cellHeight + 0.5f, 0.0f, 1.0f); // how much of this cell is under
                if (f <= 0.0f) continue;
                under += f / 8.0f;
                // Up by the weight of the water it displaces (as light as kMaxRatio allows), and the water's drag on
                // this cell's motion through it (relative to the current).
                const Vector3 pv = Vector3Add(v, Vector3CrossProduct(w, Vector3Subtract(p, com)));
                const Vector3 rel = Vector3Subtract(pv, vol.water->current);
                const Vector3 lift{0.0f, ratio * bodyDensity * kGravity * cellVolume * f, 0.0f};
                const Vector3 drag = Vector3Scale(rel, -vol.water->drag * (mass / 8.0f) * f);
                physics.applyForceAt(body.id, toPhys(Vector3Add(lift, drag)), toPhys(p));
            }
            if (under > 0.0f) {
                // The bob: buoyancy is a spring (its stiffness from how fast lift grows with depth), damped near
                // critically on the vertical so a floater settles instead of bouncing; never more than the step
                // can take (it mustn't flip the motion).
                if (ratio > 0.0f) {
                    const float omega = std::sqrt(ratio * kGravity / (2.0f * cellHeight));
                    const float damp = std::min(2.0f * kBobDamping * omega * under, 0.8f / kStep);
                    physics.applyForce(body.id, {0.0f, -mass * damp * (v.y - vol.water->current.y), 0.0f});
                }
                const float inertia = mass * cellHeight * cellHeight * 0.66f; // turning, slowed (as a solid of its size)
                physics.applyTorque(body.id, toPhys(Vector3Scale(w, -vol.water->angularDrag * inertia * under)));
            }
        }
    }
}

} // namespace water
} // namespace eng
