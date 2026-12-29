#pragma once

#include <raylib.h>

#include <entt/entity/fwd.hpp>

#include "engine/game/Fields.hpp"

namespace eng {

class PhysicsWorld;

/// A body of water: its Collider's box (make it a trigger, so bodies go in), its top the surface. Dynamic bodies in
/// it are pushed up by the water they displace (Archimedes): lighter than the water (RigidBody density, kg/m³, below
/// this one's) float, heavier sink, slowed by the water's drag; off-centre buoyancy turns them (boats right
/// themselves, logs float flat). Bodies moving through it splash and ripple (InteractionMap), and it asks for the
/// water channel. Draw it with a water material (the Demo's Pond) on a mesh at its top.
struct WaterVolume {
    static constexpr const char* kName = "WaterVolume";
    float density = 1000.0f;    ///< kg/m³: fresh water 1000, sea 1025; a body's RigidBody density below this floats
    float drag = 2.5f;          ///< 1/s: how fast the water slows what's in it (times how much of it is under)
    float angularDrag = 1.5f;   ///< 1/s: the same for turning
    Vector3 current{};          ///< m/s: the water's flow (a river): drag pulls bodies along with it
    bool liftCharacters = false; ///< characters (rotation-locked bodies: players) float too; off: they wade, slowed, and sink
    void fields(Fields& f);
};

namespace water {
/// Registers WaterVolume with the game registry (saved, the inspector). Once.
void registerTypes();
/// Before each physics step: buoyancy and drag on every dynamic body in a WaterVolume (Scene::fixedUpdate).
void applyBuoyancy(entt::registry& reg, PhysicsWorld& physics);
} // namespace water

} // namespace eng
