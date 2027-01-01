#include "engine/scene/Scene.hpp"

#include <algorithm>
#include <cmath>

#include "engine/anim/Animator.hpp"
#include "engine/core/Profiler.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/CameraRig.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/game/Water.hpp"
#include "engine/scene/SceneSubsystem.hpp"
#include "engine/scene/Sequence.hpp"

#include <nlohmann/json.hpp>
#include <raymath.h>

namespace eng {

using json = nlohmann::json;

namespace {
Vec3f toPhys(Vector3 v) noexcept { return {v.x, v.y, v.z}; }
Quatf toPhys(Quaternion q) noexcept { return {q.x, q.y, q.z, q.w}; }
} // namespace

Scene::Scene(AssetManager& assets) : assets_(assets) {
    connectSignals();
    seq::setClipEvaluator(&anim::evaluateClip); // Sequencer clip sections play skeletal animation
}

void Scene::connectSignals() {
    registry_.on_destroy<PhysicsBody>().connect<&Scene::onBodyDestroyed>(*this);
    registry_.on_construct<EntityId>().connect<&Scene::onIdAdded>(*this);
    registry_.on_destroy<EntityId>().connect<&Scene::onIdRemoved>(*this);
}

void Scene::onIdAdded(entt::registry& reg, entt::entity e) {
    EntityId& id = reg.get<EntityId>(e);
    while (!id || byId_.contains(id.value)) id = EntityId::generate(); // none, or taken: a fresh one
    byId_.emplace(id.value, e);
}

void Scene::onIdRemoved(entt::registry& reg, entt::entity e) { byId_.erase(reg.get<EntityId>(e).value); }

entt::entity Scene::find(EntityId id) const {
    const auto it = byId_.find(id.value);
    return it == byId_.end() ? entt::null : it->second;
}

EntityId Scene::idOf(entt::entity e) const {
    const auto* id = registry_.valid(e) ? registry_.try_get<EntityId>(e) : nullptr;
    return id ? *id : EntityId{};
}

Scene::~Scene() = default; // registry_ dies before physics_ (member order), no signals fire

entt::entity Scene::create(std::string name, EntityId id) {
    const entt::entity e = registry_.create();
    registry_.emplace<Tag>(e, std::move(name));
    registry_.emplace<TransformComponent>(e);
    registry_.emplace<EntityId>(e, id); // onIdAdded makes it unique
    return e;
}

void Scene::destroy(entt::entity e) {
    for (const entt::entity x : hierarchy::subtree(registry_, e)) registry_.destroy(x);
}

void Scene::applyWorld() { physics_.setGravity(toPhys(world_.gravity)); }

void Scene::clear() {
    for (const auto& s : subsystems()) s->stoppedSimulating(), s->resetSettings();
    pluginSettings_.clear();
    registry_.clear(); // fires on_destroy: physics bodies go with their entities
    // Fresh registry: EnTT recycles freed ids, so without this a reloaded scene could number its
    // entities differently from the file and serialize in a different order (breaking undo and
    // dirty tracking, which compare JSON). Observers connected by others are dropped too.
    registry_ = entt::registry{};
    byId_.clear();
    connectSignals();
    world_ = {};
    skyClock_ = 0.0;
    applyWorld();
}

// ---- subsystems ----------------------------------------------------------------------------

void Scene::syncSubsystems() const {
    if (subsystemGeneration_ == scene_subsystems::generation()) return;
    subsystemGeneration_ = scene_subsystems::generation();
    const auto& all = scene_subsystems::all();
    // Gone: keep its settings in the level (unchanged when saved), then drop it.
    for (size_t i = subsystems_.size(); i-- > 0;) {
        if (std::ranges::any_of(all, [&](const auto& e) { return e.name == subsystemNames_[i]; })) continue;
        json j = json::object();
        subsystems_[i]->writeSettings(j);
        pluginSettings_[subsystems_[i]->settingsKey()] = j.dump();
        subsystems_.erase(subsystems_.begin() + static_cast<std::ptrdiff_t>(i));
        subsystemNames_.erase(subsystemNames_.begin() + static_cast<std::ptrdiff_t>(i));
    }
    // New: made, and given the level's settings for it if it has some.
    for (const auto& e : all) {
        if (std::ranges::find(subsystemNames_, e.name) != subsystemNames_.end()) continue;
        auto made = e.factory(const_cast<Scene&>(*this));
        if (!made) continue;
        if (const auto it = pluginSettings_.find(made->settingsKey()); it != pluginSettings_.end()) {
            try {
                made->readSettings(json::parse(it->second));
            } catch (const json::exception& ex) {
                TraceLog(LOG_WARNING, "SCENE: bad %s settings: %s", made->settingsKey(), ex.what());
            }
            pluginSettings_.erase(it);
        }
        subsystems_.push_back(std::move(made));
        subsystemNames_.push_back(e.name);
    }
}

const std::vector<std::unique_ptr<SceneSubsystem>>& Scene::subsystems() const {
    syncSubsystems();
    return subsystems_;
}

float Scene::groundHeight(float x, float z) const {
    for (const auto& s : subsystems())
        if (const auto h = s->groundHeight(x, z)) return *h;
    return 0.0f;
}

std::optional<Vector3> Scene::raycastGround(Vector3 from, Vector3 direction, float maxDistance) const {
    std::optional<Vector3> best;
    for (const auto& s : subsystems())
        if (const auto hit = s->raycastGround(from, direction, maxDistance))
            if (!best || Vector3Distance(from, *hit) < Vector3Distance(from, *best)) best = hit;
    return best;
}

std::vector<std::pair<std::string, std::string>> Scene::pluginSettings() const {
    std::vector<std::pair<std::string, std::string>> out(pluginSettings_.begin(), pluginSettings_.end());
    for (const auto& s : subsystems()) {
        json j = json::object();
        s->writeSettings(j);
        out.emplace_back(s->settingsKey(), j.dump());
    }
    std::ranges::sort(out);
    return out;
}

void Scene::setPluginSettings(const std::string& key, const std::string& text) {
    for (const auto& s : subsystems())
        if (key == s->settingsKey()) {
            s->readSettings(json::parse(text));
            return;
        }
    pluginSettings_[key] = text;
}

void Scene::setSimulating(bool on) {
    if (on == simulating_) return;
    simulating_ = on;
    if (!on) {
        for (const auto& s : subsystems()) s->stoppedSimulating();
        clouds_.clear();
        std::vector<entt::entity> made; // what the game made while it ran goes with it
        for (const entt::entity e : registry_.view<Transient>()) made.push_back(e);
        for (const entt::entity e : made)
            if (registry_.valid(e)) destroy(e);
    }
    if (!on) registry_.clear<PhysicsBody, PreviousPose, ArmState, CameraShake, HeldForce, PhysicsOff>(); // destroys every body
    if (on) physics_.setJobs(PhysicsWorld::defaultJobs()); // match the current worker count (world is empty here)
    if (on)
        for (const auto& s : subsystems()) s->startedSimulating();
    timeScale_ = 1.0f;
}

void Scene::invalidateBody(entt::entity e) { registry_.remove<PhysicsBody>(e); }

void Scene::puff(const CloudEffect& effect, Vector3 at, Vector3 velocity) {
    if (clouds_.size() < 256 && effect.rate > 0.0f && effect.duration > 0.0f) clouds_.push_back({effect, at, velocity, 0.0f});
}

void Scene::tickClouds(float dt) {
    for (Cloud& c : clouds_) c.age += dt, c.at = Vector3Add(c.at, Vector3Scale(c.velocity, dt));
    std::erase_if(clouds_, [](const Cloud& c) { return c.age >= c.effect.duration; });
}

int Scene::explode(Vector3 at, float radius, float energy) {
    if (!simulating_ || radius <= 0.0f) return 0;
    for (const auto& s : subsystems()) s->explosion(at, radius, energy);
    int pushed = 0;
    for (const uint32_t user : physics_.overlapSphere(toPhys(at), radius)) {
        const auto e = static_cast<entt::entity>(user);
        const auto* body = registry_.valid(e) ? registry_.try_get<PhysicsBody>(e) : nullptr;
        const float mass = body ? physics_.mass(body->id) : 0.0f;
        if (mass <= 0.0f) continue;
        const Vec3f c = physics_.centerOfMass(body->id);
        Vector3 away = Vector3Subtract({c.x, c.y, c.z}, at);
        const float d = Vector3Length(away);
        const float share = energy * std::clamp(1.0f - d / radius, 0.0f, 1.0f);
        if (share <= 0.0f) continue;
        away = d > 1e-3f ? Vector3Scale(away, 1.0f / d) : Vector3{0, 1, 0};
        away = Vector3Normalize(Vector3Add(away, {0, 0.35f, 0})); // a little up: things leave the ground
        const float dv = std::min(std::sqrt(2.0f * share / mass), 20.0f); // its share as speed (light things capped)
        physics_.applyImpulse(body->id, toPhys(Vector3Scale(away, dv * mass)));
        ++pushed;
    }
    return pushed;
}

void Scene::syncBodyToTransform(entt::entity e) {
    const auto* body = registry_.try_get<PhysicsBody>(e);
    if (!body) return;
    const auto pose = hierarchy::worldPose(registry_, e);
    physics_.setTransform(body->id, toPhys(pose.position), toPhys(pose.rotation));
}

void Scene::onBodyDestroyed(entt::registry& reg, entt::entity e) {
    physics_.destroyBody(reg.get<PhysicsBody>(e).id);
}

std::vector<Vec3f> Scene::hullPoints(entt::entity e, Vector3 scale) const {
    std::vector<Vec3f> out;
    const auto* mr = registry_.try_get<MeshRenderer>(e);
    const Model* model = mr ? assets_.get(mr->model) : nullptr;
    if (!model) return out;
    size_t total = 0;
    for (int m = 0; m < model->meshCount; ++m) total += model->meshes[m].vertices ? static_cast<size_t>(model->meshes[m].vertexCount) : 0;
    const size_t stride = std::max<size_t>(1, total / 4096); // big meshes: a sample is plenty for a hull
    for (int m = 0; m < model->meshCount; ++m) {
        const Mesh& mesh = model->meshes[m];
        if (!mesh.vertices) continue;
        for (int i = 0; i < mesh.vertexCount; i += static_cast<int>(stride)) {
            const Vector3 v = Vector3Multiply(Vector3Subtract(Vector3Transform({mesh.vertices[i * 3], mesh.vertices[i * 3 + 1], mesh.vertices[i * 3 + 2]}, model->transform), mr->pivot), scale);
            out.push_back({v.x, v.y, v.z});
        }
    }
    return out;
}

const PhysicsBody* Scene::ensureBody(entt::entity e) {
    if (!registry_.valid(e)) return nullptr;
    if (const auto* b = registry_.try_get<PhysicsBody>(e)) return b;
    if (!simulating_ || registry_.any_of<Inactive, PhysicsOff>(e) || !registry_.all_of<TransformComponent, RigidBody, Collider>(e)) return nullptr;
    createBody(e);
    return registry_.try_get<PhysicsBody>(e);
}

void Scene::createPendingBodies() {
    auto pending = registry_.view<const TransformComponent, const RigidBody, const Collider>(entt::exclude<PhysicsBody, Inactive, PhysicsOff>);
    if (pending.begin() == pending.end()) return;
    // Collect first: adding PhysicsBody while iterating a view that excludes it is unsafe.
    std::vector<entt::entity> batch(pending.begin(), pending.end());
    for (const entt::entity e : batch) createBody(e);
}

void Scene::createBody(entt::entity e) {
    {
        // Simulated bodies leave their parent (as in Unreal): physics owns where they are now.
        if (registry_.get<RigidBody>(e).type == BodyType::Dynamic) hierarchy::attach(registry_, e, entt::null);
        const auto& t = registry_.get<const TransformComponent>(e);
        const auto& rb = registry_.get<const RigidBody>(e);
        const auto& col = registry_.get<const Collider>(e);
        const auto world = hierarchy::worldPose(registry_, e);
        const BodyDesc desc{
            .type = rb.type,
            .position = toPhys(world.position),
            .rotation = toPhys(world.rotation),
            .shape = col.shape,
            .halfExtents = toPhys(Vector3Multiply(col.halfExtents, world.scale)),
            .radius = col.radius * (col.shape == ColliderShape::Capsule ? std::max(world.scale.x, world.scale.z)
                                                                        : std::max({world.scale.x, world.scale.y, world.scale.z})),
            .density = rb.density,
            .friction = rb.friction,
            .restitution = rb.restitution,
            .sensor = col.trigger,
            .contactEvents = registry_.all_of<ContactEvents>(e),
            .lockRotation = rb.lockRotation,
            .userData = entt::to_integral(e),
        };
        BodyDesc made = desc;
        if (col.shape == ColliderShape::Hull) made.hull = hullPoints(e, world.scale);
        registry_.emplace<PhysicsBody>(e, physics_.createBody(made));
        registry_.emplace_or_replace<PreviousPose>(e, t.position, t.rotation);
    }
}

void Scene::fixedUpdate(float dt) {
    if (!simulating_) return;
    ENG_PROFILE("Scene Step");
    // Game time, so scripts reading the time of day see the same value however frames fall.
    if (world_.sky.timeRunning) advanceSky(dt);
    createPendingBodies();
    for (const auto& s : subsystems()) s->beforePhysicsStep(dt);

    for (auto [e, prev, t] : registry_.view<PreviousPose, const TransformComponent>().each()) prev = {t.position, t.rotation};

    // Attached static/kinematic bodies ride along with their parent.
    for (auto [e, p, body, rb] : registry_.view<const Parent, const PhysicsBody, const RigidBody>().each())
        if (rb.type != BodyType::Dynamic) syncBodyToTransform(e);

    // Script forces are held across every physics step until the script's next tick.
    for (auto [e, held, body] : registry_.view<const HeldForce, const PhysicsBody>().each()) {
        const float m = physics_.mass(body.id);
        physics_.applyForce(body.id, toPhys(Vector3Add(held.force, Vector3Scale(held.acceleration, m))));
    }
    water::applyBuoyancy(registry_, physics_); // bodies in water float or sink (WaterVolume)
    {
        ENG_PROFILE("Physics (Box3D)");
        physics_.step(dt, subSteps_);
    }
    ++physicsSteps_;
    ENG_PROFILE_COUNT("Physics bodies", physics_.bodyCount());
    ENG_PROFILE_COUNT("Physics threads", physics_.stepThreads());

    // Only bodies that actually moved are touched (Box3D move events, contiguous).
    for (const BodyMove& m : physics_.moves()) {
        const auto e = static_cast<entt::entity>(m.userData);
        if (!registry_.all_of<TransformComponent>(e)) continue;
        const Vector3 pos{m.position.x, m.position.y, m.position.z};
        const Quaternion rot{m.rotation.x, m.rotation.y, m.rotation.z, m.rotation.w};
        if (registry_.all_of<Parent>(e)) {
            hierarchy::setWorldPose(registry_, e, pos, rot);
        } else {
            auto& t = registry_.get<TransformComponent>(e);
            t.position = pos;
            t.rotation = rot;
        }
    }

    for (const auto& sub : subsystems()) sub->afterPhysicsStep(dt);
    tickClouds(dt);

    {
        ENG_PROFILE("Camera Arms");
        updateCameraArms(dt);
    }
    for (auto [e, shake] : registry_.view<CameraShake>().each()) shake.trauma = std::max(0.0f, shake.trauma - 1.4f * dt);
}

void Scene::updateCameraArms(float dt) {
    for (auto [e, arm] : registry_.view<const CameraArm>(entt::exclude<Inactive>).each()) {
        const ArmPose want = armPose(registry_, e, arm);
        Vector3 target = want.position;
        // Pull in when something's between the pivot and the camera (skipping the body it hangs from).
        if (arm.collide && arm.length > 0.0f) {
            const entt::entity parent = hierarchy::parentOf(registry_, e);
            const uint32_t ignore = parent == entt::null ? 0u : entt::to_integral(parent);
            if (const auto hit = physics_.sphereCast(toPhys(want.pivot), arm.probeRadius, toPhys(Vector3Subtract(want.position, want.pivot)), ignore))
                target = Vector3Lerp(want.pivot, want.position, hit->fraction);
        }
        auto* state = registry_.try_get<ArmState>(e);
        if (!state) {
            state = &registry_.emplace<ArmState>(e, target);
            if (const auto* t = registry_.try_get<TransformComponent>(e)) registry_.emplace_or_replace<PreviousPose>(e, t->position, t->rotation);
        }
        // Lag: ease toward the target, but never stay inside a wall (closer always wins at once).
        const float k = arm.lag > 0.0f ? 1.0f - std::exp(-arm.lag * dt) : 1.0f;
        Vector3 pos = Vector3Lerp(state->position, target, k);
        if (Vector3Distance(want.pivot, target) < Vector3Distance(want.pivot, pos)) pos = target;
        state->position = pos;
        hierarchy::setWorldPose(registry_, e, pos, want.rotation);
        // Rendering interpolates it between steps like a physics body.
        if (!registry_.all_of<PreviousPose>(e)) registry_.emplace<PreviousPose>(e, registry_.get<TransformComponent>(e).position, registry_.get<TransformComponent>(e).rotation);
    }
}

} // namespace eng
