#include "engine/physics/PhysicsWorld.hpp"

#include <vector>

#include <box3d/box3d.h>

namespace eng {

static_assert(static_cast<int>(BodyType::Static) == b3_staticBody);
static_assert(static_cast<int>(BodyType::Kinematic) == b3_kinematicBody);
static_assert(static_cast<int>(BodyType::Dynamic) == b3_dynamicBody);

namespace {
b3Quat toB3(Quatf q) noexcept { return b3Quat{{q.x, q.y, q.z}, q.w}; }
b3Pos toB3(Vec3f v) noexcept { return b3Pos{v.x, v.y, v.z}; }
Vec3f fromB3(b3Pos p) noexcept { return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)}; }
Quatf fromB3(b3Quat q) noexcept { return {q.v.x, q.v.y, q.v.z, q.s}; }
void* packUser(uint32_t v) noexcept { return reinterpret_cast<void*>(static_cast<uintptr_t>(v)); }
uint32_t unpackUser(void* p) noexcept { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p)); }
} // namespace

struct PhysicsWorld::Impl {
    b3WorldId world{};
    std::vector<BodyMove> moves;
    uint32_t bodies = 0;
};

PhysicsWorld::PhysicsWorld(Vec3f g) : impl_(std::make_unique<Impl>()) {
    b3WorldDef def = b3DefaultWorldDef();
    def.gravity = b3Vec3{g.x, g.y, g.z};
    impl_->world = b3CreateWorld(&def);
}

PhysicsWorld::~PhysicsWorld() { b3DestroyWorld(impl_->world); } // frees all bodies

BodyId PhysicsWorld::createBody(const BodyDesc& d) {
    b3BodyDef bd = b3DefaultBodyDef();
    bd.type = static_cast<b3BodyType>(d.type);
    bd.position = toB3(d.position);
    bd.rotation = toB3(d.rotation);
    bd.userData = packUser(d.userData);
    const b3BodyId body = b3CreateBody(impl_->world, &bd);

    b3ShapeDef sd = b3DefaultShapeDef();
    sd.density = d.density;
    sd.baseMaterial.friction = d.friction;
    sd.baseMaterial.restitution = d.restitution;

    if (d.shape == ColliderShape::Box) {
        const b3BoxHull hull = b3MakeBoxHull(d.halfExtents.x, d.halfExtents.y, d.halfExtents.z);
        b3CreateHullShape(body, &sd, &hull.base); // Box3D copies + dedups hull data
    } else {
        const b3Sphere sphere{{0, 0, 0}, d.radius};
        b3CreateSphereShape(body, &sd, &sphere);
    }
    ++impl_->bodies;
    return b3StoreBodyId(body);
}

void PhysicsWorld::destroyBody(BodyId id) noexcept {
    const b3BodyId body = b3LoadBodyId(id);
    if (!b3Body_IsValid(body)) return;
    b3DestroyBody(body);
    --impl_->bodies;
}

void PhysicsWorld::setTransform(BodyId id, Vec3f p, Quatf q) noexcept {
    if (const b3BodyId body = b3LoadBodyId(id); b3Body_IsValid(body)) b3Body_SetTransform(body, toB3(p), toB3(q));
}

void PhysicsWorld::step(float dt, int subSteps) {
    b3World_Step(impl_->world, dt, subSteps);
    const b3BodyEvents events = b3World_GetBodyEvents(impl_->world);
    impl_->moves.resize(static_cast<size_t>(events.moveCount));
    for (int i = 0; i < events.moveCount; ++i) {
        const b3BodyMoveEvent& e = events.moveEvents[i];
        impl_->moves[static_cast<size_t>(i)] = {unpackUser(e.userData), fromB3(e.transform.p), fromB3(e.transform.q)};
    }
}

std::span<const BodyMove> PhysicsWorld::moves() const noexcept { return impl_->moves; }
uint32_t PhysicsWorld::bodyCount() const noexcept { return impl_->bodies; }

} // namespace eng
