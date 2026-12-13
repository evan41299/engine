#include "engine/scene/Scene.hpp"

#include "engine/scene/Components.hpp"

namespace eng {

namespace {
Vec3f toPhys(Vector3 v) noexcept { return {v.x, v.y, v.z}; }
Quatf toPhys(Quaternion q) noexcept { return {q.x, q.y, q.z, q.w}; }
} // namespace

Scene::Scene(AssetManager& assets) : assets_(assets) {
    registry_.on_destroy<PhysicsBody>().connect<&Scene::onBodyDestroyed>(*this);
}

Scene::~Scene() = default; // registry_ dies before physics_ (member order), no signals fire

entt::entity Scene::create(std::string name) {
    const entt::entity e = registry_.create();
    registry_.emplace<Tag>(e, std::move(name));
    registry_.emplace<TransformComponent>(e);
    return e;
}

void Scene::destroy(entt::entity e) {
    if (registry_.valid(e)) registry_.destroy(e);
}

void Scene::clear() {
    registry_.clear(); // fires on_destroy: physics bodies go with their entities
    // Fresh registry: EnTT recycles freed ids, so without this a reloaded scene could number its
    // entities differently from the file and serialize in a different order (breaking undo and
    // dirty tracking, which compare JSON). Observers connected by others are dropped too.
    registry_ = entt::registry{};
    registry_.on_destroy<PhysicsBody>().connect<&Scene::onBodyDestroyed>(*this);
}

void Scene::setSimulating(bool on) {
    if (on == simulating_) return;
    simulating_ = on;
    if (!on) registry_.clear<PhysicsBody, PreviousPose>(); // destroys every body
}

void Scene::invalidateBody(entt::entity e) { registry_.remove<PhysicsBody>(e); }

void Scene::syncBodyToTransform(entt::entity e) {
    const auto [body, t] = registry_.try_get<PhysicsBody, TransformComponent>(e);
    if (!body || !t) return;
    physics_.setTransform(body->id, toPhys(t->position), toPhys(t->rotation));
}

void Scene::onBodyDestroyed(entt::registry& reg, entt::entity e) {
    physics_.destroyBody(reg.get<PhysicsBody>(e).id);
}

void Scene::createPendingBodies() {
    auto pending = registry_.view<const TransformComponent, const RigidBody, const Collider>(entt::exclude<PhysicsBody>);
    if (pending.begin() == pending.end()) return;

    // Collect first: adding PhysicsBody while iterating a view that excludes it is unsafe.
    std::vector<entt::entity> batch(pending.begin(), pending.end());
    for (const entt::entity e : batch) {
        const auto& [t, rb, col] = pending.get<const TransformComponent, const RigidBody, const Collider>(e);
        const BodyDesc desc{
            .type = rb.type,
            .position = toPhys(t.position),
            .rotation = toPhys(t.rotation),
            .shape = col.shape,
            .halfExtents = toPhys(Vector3Multiply(col.halfExtents, t.scale)),
            .radius = col.radius * std::max({t.scale.x, t.scale.y, t.scale.z}),
            .density = rb.density,
            .friction = rb.friction,
            .restitution = rb.restitution,
            .sensor = col.trigger,
            .userData = entt::to_integral(e),
        };
        registry_.emplace<PhysicsBody>(e, physics_.createBody(desc));
        registry_.emplace_or_replace<PreviousPose>(e, t.position, t.rotation);
    }
}

void Scene::fixedUpdate(float dt) {
    if (!simulating_) return;
    createPendingBodies();

    for (auto [e, prev, t] : registry_.view<PreviousPose, const TransformComponent>().each()) prev = {t.position, t.rotation};

    physics_.step(dt);

    // Only bodies that actually moved are touched (Box3D move events, contiguous).
    for (const BodyMove& m : physics_.moves()) {
        const auto e = static_cast<entt::entity>(m.userData);
        if (auto* t = registry_.try_get<TransformComponent>(e)) {
            t->position = {m.position.x, m.position.y, m.position.z};
            t->rotation = {m.rotation.x, m.rotation.y, m.rotation.z, m.rotation.w};
        }
    }
}

} // namespace eng
