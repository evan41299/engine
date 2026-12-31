#include "engine/physics/PhysicsWorld.hpp"

#include <array>
#include <unordered_map>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include <box3d/box3d.h>

namespace eng {

static_assert(static_cast<int>(BodyType::Static) == b3_staticBody);
static_assert(static_cast<int>(BodyType::Kinematic) == b3_kinematicBody);
static_assert(static_cast<int>(BodyType::Dynamic) == b3_dynamicBody);

namespace {
// Box3D asserts (Debug) on rotations that aren't unit length within ~20 float epsilons, and on
// NaN/inf. Rotations built by repeated multiplication (a script turning every tick) or decomposed
// from a gizmo matrix drift outside that within a second, so everything is cleaned at this boundary.
b3Quat toB3(Quatf q) noexcept {
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!std::isfinite(len) || len < 1e-6f) return b3Quat{{0, 0, 0}, 1};
    const float inv = 1.0f / len;
    return b3Quat{{q.x * inv, q.y * inv, q.z * inv}, q.w * inv};
}
b3Pos toB3(Vec3f v) noexcept {
    const bool ok = std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
    return ok ? b3Pos{v.x, v.y, v.z} : b3Pos{0, 0, 0};
}
float extent(float v) noexcept { return std::isfinite(v) ? std::max(std::abs(v), 1e-3f) : 1e-3f; }
Vec3f fromB3(b3Pos p) noexcept { return {static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z)}; }
Quatf fromB3(b3Quat q) noexcept { return {q.v.x, q.v.y, q.v.z, q.s}; }
void* packUser(uint32_t v) noexcept { return reinterpret_cast<void*>(static_cast<uintptr_t>(v)); }
uint32_t unpackUser(void* p) noexcept { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p)); }
b3Vec3 toB3v(Vec3f v) noexcept { return b3Vec3{v.x, v.y, v.z}; }
Vec3f fromB3v(b3Vec3 v) noexcept { return {v.x, v.y, v.z}; }
uint32_t shapeUser(b3ShapeId s) noexcept { return unpackUser(b3Body_GetUserData(b3Shape_GetBody(s))); }

template <class F>
void withBody(BodyId id, F&& f) noexcept {
    if (const b3BodyId body = b3LoadBodyId(id); b3Body_IsValid(body)) f(body);
}
} // namespace

struct PhysicsWorld::Impl {
    b3WorldId world{};
    b3Vec3 gravity{};
    PhysicsJobs* jobs = nullptr;
    uint32_t threads = 1;
    std::vector<BodyMove> moves;
    std::vector<BodyPair> contacts, entered, exited;
    std::vector<BodyHit> hits;
    uint32_t bodies = 0;
    std::unordered_map<BodyId, b3HeightFieldData*> fields; // a heightfield shape's data lives as long as its body
};

namespace {
PhysicsWorld::AssertHandler g_assertHandler = nullptr;

int onBox3DAssert(const char* condition, const char* file, int line) {
    char msg[512];
    std::snprintf(msg, sizeof msg, "Box3D assert failed: %s (%s:%d)", condition, file, line);
    if (g_assertHandler) g_assertHandler(msg);
    else std::fprintf(stderr, "%s\n", msg);
    return 1; // still break: continuing past a failed physics assert corrupts the world
}
} // namespace

void PhysicsWorld::setAssertHandler(AssertHandler handler) noexcept {
    g_assertHandler = handler;
    b3SetAssertFcn(&onBox3DAssert);
}

namespace {
PhysicsJobs* g_defaultJobs = nullptr;

void* enqueueTask(b3TaskCallback* task, void* taskContext, void* user, const char*) {
    return static_cast<PhysicsJobs*>(user)->run(task, taskContext);
}
void finishTask(void* handle, void* user) { static_cast<PhysicsJobs*>(user)->wait(handle); }

/// A world stepping on `jobs`: Box3D makes one task per worker and the stepping thread joins in.
b3WorldId createWorld(b3Vec3 gravity, PhysicsJobs* jobs, uint32_t& threads) {
    b3WorldDef def = b3DefaultWorldDef();
    def.gravity = gravity;
    threads = 1 + (jobs ? jobs->workers() : 0);
    if (threads > 1) {
        def.workerCount = std::min<uint32_t>(threads, B3_MAX_WORKERS);
        def.enqueueTask = &enqueueTask;
        def.finishTask = &finishTask;
        def.userTaskContext = jobs;
        threads = def.workerCount;
    }
    return b3CreateWorld(&def);
}
} // namespace

void PhysicsWorld::setDefaultJobs(PhysicsJobs* jobs) noexcept { g_defaultJobs = jobs; }
PhysicsJobs* PhysicsWorld::defaultJobs() noexcept { return g_defaultJobs; }

PhysicsWorld::PhysicsWorld(Vec3f g, PhysicsJobs* jobs) : impl_(std::make_unique<Impl>()) {
    impl_->gravity = b3Vec3{g.x, g.y, g.z};
    impl_->jobs = jobs;
    impl_->world = createWorld(impl_->gravity, jobs, impl_->threads);
}

bool PhysicsWorld::setJobs(PhysicsJobs* jobs) {
    const uint32_t want = jobs && jobs->workers() > 0 ? std::min<uint32_t>(1 + jobs->workers(), B3_MAX_WORKERS) : 1;
    if (jobs == impl_->jobs && want == impl_->threads) return true;
    if (impl_->bodies > 0) return false;
    b3DestroyWorld(impl_->world);
    impl_->jobs = jobs;
    impl_->world = createWorld(impl_->gravity, jobs, impl_->threads);
    return true;
}

uint32_t PhysicsWorld::stepThreads() const noexcept { return impl_->threads; }

float PhysicsWorld::mass(BodyId id) const noexcept {
    float m = 0.0f;
    withBody(id, [&](b3BodyId b) { m = b3Body_GetMass(b); });
    return m;
}

void PhysicsWorld::setGravity(Vec3f g) noexcept {
    impl_->gravity = b3Vec3{g.x, g.y, g.z};
    b3World_SetGravity(impl_->world, impl_->gravity);
}

PhysicsWorld::~PhysicsWorld() {
    b3DestroyWorld(impl_->world); // frees all bodies
    for (auto& [id, hf] : impl_->fields) b3DestroyHeightField(hf);
}

namespace {
/// Every solid (non-sensor) shape of a body: one, or a compound's several.
template <class F> void forShapes(b3BodyId body, F&& f) {
    std::array<b3ShapeId, 16> few{};
    std::vector<b3ShapeId> many;
    const int count = b3Body_GetShapeCount(body);
    b3ShapeId* shapes = few.data();
    if (count > static_cast<int>(few.size())) many.resize(static_cast<size_t>(count)), shapes = many.data();
    const int n = b3Body_GetShapes(body, shapes, std::max(count, 0));
    for (int i = 0; i < n; ++i)
        if (!b3Shape_IsSensor(shapes[i])) f(shapes[i]);
}
} // namespace

void PhysicsWorld::setContactEvents(BodyId id, bool on) noexcept {
    const b3BodyId body = b3LoadBodyId(id);
    if (!b3Body_IsValid(body)) return;
    forShapes(body, [on](b3ShapeId s) { b3Shape_EnableContactEvents(s, on); });
}

void PhysicsWorld::setHitEvents(BodyId id, bool on) noexcept {
    withBody(id, [on](b3BodyId b) { forShapes(b, [on](b3ShapeId s) { b3Shape_EnableHitEvents(s, on); }); });
}

namespace {
/// One convex hull shape from `pts` on `body` (false: too few or degenerate points).
bool addHull(b3BodyId body, const b3ShapeDef& sd, const std::vector<Vec3f>& pts) {
    if (pts.size() < 4) return false;
    std::vector<b3Vec3> points(pts.size());
    for (size_t i = 0; i < pts.size(); ++i) points[i] = {pts[i].x, pts[i].y, pts[i].z};
    b3HullData* hull = b3CreateHull(points.data(), static_cast<int>(points.size()), 64);
    if (!hull) return false;
    b3CreateHullShape(body, &sd, hull); // Box3D keeps its own copy
    b3DestroyHull(hull);
    return true;
}
} // namespace

std::shared_ptr<const ConvexHull> ConvexHull::make(std::span<const Vec3f> pts) {
    if (pts.size() < 4) return nullptr;
    std::vector<b3Vec3> points(pts.size());
    for (size_t i = 0; i < pts.size(); ++i) points[i] = {pts[i].x, pts[i].y, pts[i].z};
    b3HullData* hull = b3CreateHull(points.data(), static_cast<int>(points.size()), 64);
    return hull ? std::shared_ptr<const ConvexHull>(new ConvexHull(hull)) : nullptr;
}

ConvexHull::~ConvexHull() { b3DestroyHull(static_cast<b3HullData*>(data_)); }

BodyId PhysicsWorld::createBody(const BodyDesc& d) {
    b3BodyDef bd = b3DefaultBodyDef();
    bd.type = static_cast<b3BodyType>(d.type);
    bd.position = toB3(d.position);
    bd.rotation = toB3(d.rotation);
    bd.userData = packUser(d.userData);
    bd.motionLocks.angularX = bd.motionLocks.angularY = bd.motionLocks.angularZ = d.lockRotation;
    if (d.sleepSpeed > 0.0f) bd.sleepThreshold = d.sleepSpeed;
    bd.linearDamping = d.linearDamping, bd.angularDamping = d.angularDamping;
    const b3BodyId body = b3CreateBody(impl_->world, &bd);

    b3ShapeDef sd = b3DefaultShapeDef();
    sd.density = d.density;
    sd.baseMaterial.friction = d.friction;
    sd.baseMaterial.restitution = d.restitution;
    sd.isSensor = d.sensor;
    sd.enableContactEvents = d.contactEvents && !d.sensor;
    sd.enableSensorEvents = true; // so this shape can be seen by sensors (and report, if it is one)

    sd.enableHitEvents = d.hitEvents && !d.sensor;
    if (d.debris) { // its own category, and blind to it
        constexpr uint64_t kDebris = 1ull << 62;
        sd.filter.categoryBits = kDebris;
        sd.filter.maskBits = ~kDebris;
    }

    if (d.shape == ColliderShape::Hull && !d.placedHulls.empty()) {
        bool any = false;
        for (const PlacedHull& p : d.placedHulls) {
            if (!p.hull) continue;
            // Box3D scales a copy, then offsets it (shared through its hull database: the same piece at the same size once).
            b3CreateTransformedHullShape(body, &sd, static_cast<const b3HullData*>(p.hull->data()), {toB3(p.offset), b3Quat_identity}, toB3(p.scale));
            any = true;
        }
        if (!any) {
            const b3BoxHull box = b3MakeBoxHull(extent(d.halfExtents.x), extent(d.halfExtents.y), extent(d.halfExtents.z));
            b3CreateHullShape(body, &sd, &box.base);
        }
    } else if (d.shape == ColliderShape::Hull && !d.hulls.empty()) {
        bool any = false;
        for (const auto& part : d.hulls) any |= addHull(body, sd, part);
        if (!any) {
            const b3BoxHull box = b3MakeBoxHull(extent(d.halfExtents.x), extent(d.halfExtents.y), extent(d.halfExtents.z));
            b3CreateHullShape(body, &sd, &box.base);
        }
    } else if (d.shape == ColliderShape::Box || (d.shape == ColliderShape::Hull && d.hull.size() < 4)) {
        const b3BoxHull hull = b3MakeBoxHull(extent(d.halfExtents.x), extent(d.halfExtents.y), extent(d.halfExtents.z));
        b3CreateHullShape(body, &sd, &hull.base); // Box3D copies + dedups hull data
    } else if (d.shape == ColliderShape::Hull && d.hull.size() >= 4) {
        if (!addHull(body, sd, d.hull)) { // flat or degenerate: its box
            const b3BoxHull box = b3MakeBoxHull(extent(d.halfExtents.x), extent(d.halfExtents.y), extent(d.halfExtents.z));
            b3CreateHullShape(body, &sd, &box.base);
        }
    } else if (d.shape == ColliderShape::Capsule) {
        const float r = extent(d.radius), half = std::max(extent(d.halfExtents.y) - r, 0.001f);
        const b3Capsule capsule{{0, -half, 0}, {0, half, 0}, r};
        b3CreateCapsuleShape(body, &sd, &capsule);
    } else {
        const b3Sphere sphere{{0, 0, 0}, extent(d.radius)};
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
    if (const auto it = impl_->fields.find(id); it != impl_->fields.end()) {
        b3DestroyHeightField(it->second);
        impl_->fields.erase(it);
    }
}

BodyId PhysicsWorld::createHeightField(Vec3f origin, int count, float spacing, const float* heights, float minHeight, float maxHeight,
                                       uint32_t userData, float friction) {
    b3HeightFieldDef def{};
    def.heights = const_cast<float*>(heights); // read only (Box3D's struct isn't const)
    def.scale = {spacing, 1.0f, spacing};
    def.countX = def.countZ = count;
    def.globalMinimumHeight = minHeight;
    def.globalMaximumHeight = maxHeight;
    b3HeightFieldData* hf = b3CreateHeightField(&def);

    b3BodyDef bd = b3DefaultBodyDef();
    bd.type = b3_staticBody;
    bd.position = toB3(origin);
    bd.userData = packUser(userData);
    const b3BodyId body = b3CreateBody(impl_->world, &bd);
    b3ShapeDef sd = b3DefaultShapeDef();
    sd.baseMaterial.friction = friction;
    sd.enableSensorEvents = true;
    b3CreateHeightFieldShape(body, &sd, hf);
    ++impl_->bodies;
    const BodyId id = b3StoreBodyId(body);
    impl_->fields.emplace(id, hf);
    return id;
}

void PhysicsWorld::setTransform(BodyId id, Vec3f p, Quatf q) noexcept {
    withBody(id, [&](b3BodyId b) { b3Body_SetTransform(b, toB3(p), toB3(q)); });
}

void PhysicsWorld::applyImpulse(BodyId id, Vec3f v) noexcept {
    withBody(id, [&](b3BodyId b) { b3Body_ApplyLinearImpulseToCenter(b, toB3v(v), true); });
}

void PhysicsWorld::applyForce(BodyId id, Vec3f v) noexcept {
    withBody(id, [&](b3BodyId b) { b3Body_ApplyForceToCenter(b, toB3v(v), true); });
}

void PhysicsWorld::applyForceAt(BodyId id, Vec3f f, Vec3f point) noexcept {
    withBody(id, [&](b3BodyId b) { b3Body_ApplyForce(b, toB3v(f), toB3(point), true); });
}

void PhysicsWorld::applyTorque(BodyId id, Vec3f t) noexcept {
    withBody(id, [&](b3BodyId b) { b3Body_ApplyTorque(b, toB3v(t), true); });
}

Vec3f PhysicsWorld::angularVelocity(BodyId id) const noexcept {
    Vec3f out{};
    withBody(id, [&](b3BodyId b) { out = fromB3v(b3Body_GetAngularVelocity(b)); });
    return out;
}

Vec3f PhysicsWorld::centerOfMass(BodyId id) const noexcept {
    Vec3f out{};
    withBody(id, [&](b3BodyId b) { out = fromB3(b3Body_GetWorldCenterOfMass(b)); });
    return out;
}

Vec3f PhysicsWorld::velocity(BodyId id) const noexcept {
    Vec3f out{};
    withBody(id, [&](b3BodyId b) { out = fromB3v(b3Body_GetLinearVelocity(b)); });
    return out;
}

void PhysicsWorld::setVelocity(BodyId id, Vec3f v) noexcept {
    withBody(id, [&](b3BodyId b) { b3Body_SetLinearVelocity(b, toB3v(v)); });
}

void PhysicsWorld::setAngularVelocity(BodyId id, Vec3f w) noexcept {
    withBody(id, [&](b3BodyId b) { b3Body_SetAngularVelocity(b, toB3v(w)); });
}

bool PhysicsWorld::awake(BodyId id) const noexcept {
    const b3BodyId b = b3LoadBodyId(id);
    return b3Body_IsValid(b) && b3Body_IsAwake(b);
}

void PhysicsWorld::setType(BodyId id, BodyType type) noexcept {
    withBody(id, [type](b3BodyId b) { b3Body_SetType(b, static_cast<b3BodyType>(type)); });
}

std::optional<RayHit> PhysicsWorld::raycast(Vec3f origin, Vec3f translation) const noexcept { return raycast(origin, translation, 0); }

namespace {

/// Keeps the closest hit, skipping sensors and one body (Box3D clips the cast to what we return).
struct ClosestHit {
    uint32_t ignore;
    std::optional<RayHit> hit;

    static float collect(b3ShapeId shape, b3Pos point, b3Vec3 normal, float fraction, uint64_t, int, int, void* ctx) {
        auto& self = *static_cast<ClosestHit*>(ctx);
        const uint32_t user = shapeUser(shape);
        if (b3Shape_IsSensor(shape) || (self.ignore != 0 && user == self.ignore)) return -1.0f; // ignore, keep going
        self.hit = RayHit{user, fromB3(point), fromB3v(normal), fraction};
        return fraction; // only closer hits from now on
    }
};

} // namespace

std::optional<RayHit> PhysicsWorld::raycast(Vec3f origin, Vec3f translation, uint32_t ignore) const noexcept {
    ClosestHit c{ignore, std::nullopt};
    b3World_CastRay(impl_->world, toB3(origin), toB3v(translation), b3DefaultQueryFilter(), &ClosestHit::collect, &c);
    return c.hit;
}

std::optional<RayHit> PhysicsWorld::sphereCast(Vec3f origin, float radius, Vec3f translation, uint32_t ignore) const noexcept {
    const b3Vec3 center{0, 0, 0};
    const b3ShapeProxy proxy{&center, 1, std::max(radius, 0.001f)};
    ClosestHit c{ignore, std::nullopt};
    b3World_CastShape(impl_->world, toB3(origin), &proxy, toB3v(translation), b3DefaultQueryFilter(), &ClosestHit::collect, &c);
    return c.hit;
}

std::vector<uint32_t> PhysicsWorld::overlapSphere(Vec3f center, float radius) const {
    const b3Vec3 origin{0, 0, 0};
    const b3ShapeProxy proxy{&origin, 1, std::max(radius, 0.001f)};
    std::vector<uint32_t> out;
    b3World_OverlapShape(impl_->world, toB3(center), &proxy, b3DefaultQueryFilter(),
                         [](b3ShapeId shape, void* ctx) {
                             auto& list = *static_cast<std::vector<uint32_t>*>(ctx);
                             const uint32_t user = shapeUser(shape);
                             if (std::ranges::find(list, user) == list.end()) list.push_back(user);
                             return true; // keep going
                         },
                         &out);
    return out;
}

void PhysicsWorld::step(float dt, int subSteps) {
    b3World_Step(impl_->world, dt, subSteps);
    const b3BodyEvents events = b3World_GetBodyEvents(impl_->world);
    impl_->moves.resize(static_cast<size_t>(events.moveCount));
    for (int i = 0; i < events.moveCount; ++i) {
        const b3BodyMoveEvent& e = events.moveEvents[i];
        impl_->moves[static_cast<size_t>(i)] = {unpackUser(e.userData), fromB3(e.transform.p), fromB3(e.transform.q)};
    }

    // Shapes can be destroyed between events being recorded and read: validate each one.
    auto pairs = [](auto* list, int count, auto getA, auto getB, std::vector<BodyPair>& out) {
        out.clear();
        for (int i = 0; i < count; ++i) {
            const b3ShapeId a = getA(list[i]), b = getB(list[i]);
            if (b3Shape_IsValid(a) && b3Shape_IsValid(b)) out.push_back({shapeUser(a), shapeUser(b)});
        }
    };
    const b3ContactEvents c = b3World_GetContactEvents(impl_->world);
    pairs(c.beginEvents, c.beginCount, [](const auto& e) { return e.shapeIdA; }, [](const auto& e) { return e.shapeIdB; },
          impl_->contacts);
    impl_->hits.clear();
    for (int i = 0; i < c.hitCount; ++i) {
        const b3ContactHitEvent& h = c.hitEvents[i];
        if (b3Shape_IsValid(h.shapeIdA) && b3Shape_IsValid(h.shapeIdB))
            impl_->hits.push_back({shapeUser(h.shapeIdA), shapeUser(h.shapeIdB), fromB3(h.point), {h.normal.x, h.normal.y, h.normal.z}, h.approachSpeed});
    }
    const b3SensorEvents s = b3World_GetSensorEvents(impl_->world);
    pairs(s.beginEvents, s.beginCount, [](const auto& e) { return e.sensorShapeId; },
          [](const auto& e) { return e.visitorShapeId; }, impl_->entered);
    pairs(s.endEvents, s.endCount, [](const auto& e) { return e.sensorShapeId; },
          [](const auto& e) { return e.visitorShapeId; }, impl_->exited);
}

std::span<const BodyMove> PhysicsWorld::moves() const noexcept { return impl_->moves; }
std::span<const BodyPair> PhysicsWorld::contactsBegan() const noexcept { return impl_->contacts; }
std::span<const BodyHit> PhysicsWorld::hits() const noexcept { return impl_->hits; }
int PhysicsWorld::awakeBodies() const noexcept { return b3World_GetAwakeBodyCount(impl_->world); }
std::span<const BodyPair> PhysicsWorld::sensorsEntered() const noexcept { return impl_->entered; }
std::span<const BodyPair> PhysicsWorld::sensorsExited() const noexcept { return impl_->exited; }
uint32_t PhysicsWorld::bodyCount() const noexcept { return impl_->bodies; }

} // namespace eng
