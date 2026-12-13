#include "engine/physics/PhysicsWorld.hpp"

// Box3D is alpha and mirrors Box2D v3's C API with a b3 prefix. If a name below
// doesn't compile, check box3d/include/box3d/box3d.h for the current spelling.
#include <box3d/box3d.h>

namespace eng {

struct PhysicsWorld::Impl {
    b3WorldId world{};
};

PhysicsWorld::PhysicsWorld(Vec3f g) : impl_(std::make_unique<Impl>()) {
    b3WorldDef def = b3DefaultWorldDef();
    def.gravity = b3Vec3{g.x, g.y, g.z};
    impl_->world = b3CreateWorld(&def);
}

PhysicsWorld::~PhysicsWorld() { b3DestroyWorld(impl_->world); }

void PhysicsWorld::step(float dt, int subSteps) { b3World_Step(impl_->world, dt, subSteps); }

} // namespace eng
