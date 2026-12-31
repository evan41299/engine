#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>
#include <span>

// Engine-facing physics API. Box3D types stay in the .cpp, so this header has no
// third-party dependency and swapping the backend (e.g. to Jolt) touches one file.
namespace eng {

struct Vec3f { float x = 0, y = 0, z = 0; };
struct Quatf { float x = 0, y = 0, z = 0, w = 1; };

enum class BodyType : uint8_t { Static, Kinematic, Dynamic };
/// Capsule: upright (along Y), `radius` around, `halfExtents.y` from its center to the top of the cap.
/// Turning a capsule around Y never pushes into walls, which makes it the shape for characters.
/// Hull: the convex hull of the entity's mesh (ramps, stairs, rocks), made when its body is.
enum class ColliderShape : uint8_t { Box, Sphere, Capsule, Hull };

using BodyId = uint64_t; // 0 = invalid

/// A convex hull built once from points (the slow part: tens of microseconds to a millisecond each) and put on any
/// number of bodies, scaled and offset, for next to nothing (BodyDesc::placedHulls). Destruction's pieces: built with the
/// fracture asset, placed when it breaks.
class ConvexHull {
public:
    /// Null if the points don't make a solid (fewer than 4, flat).
    [[nodiscard]] static std::shared_ptr<const ConvexHull> make(std::span<const Vec3f> points);
    ~ConvexHull();
    ConvexHull(const ConvexHull&) = delete;
    ConvexHull& operator=(const ConvexHull&) = delete;
    [[nodiscard]] const void* data() const noexcept { return data_; } // Box3D's b3HullData

private:
    explicit ConvexHull(void* data) : data_(data) {}
    void* data_;
};

/// A hull on a body: its points times `scale`, then plus `offset` (body space).
struct PlacedHull {
    const ConvexHull* hull = nullptr; // kept alive by whoever made it until the body is made
    Vec3f offset{};
    Vec3f scale{1, 1, 1};
};

struct BodyDesc {
    BodyType type = BodyType::Dynamic;
    Vec3f position{};
    Quatf rotation{};
    ColliderShape shape = ColliderShape::Box;
    Vec3f halfExtents{0.5f, 0.5f, 0.5f};
    float radius = 0.5f;
    float density = 1.0f;
    float friction = 0.6f;
    float restitution = 0.0f;
    bool sensor = false;   // trigger volume: reports overlaps, doesn't collide
    bool contactEvents = false; // report when it starts touching something (contactsBegan): only bodies someone listens to
    bool hitEvents = false;     // report hard impacts (hits): their point, normal and speed
    bool debris = false;        // small loose stuff: touches everything but other debris (cheap piles)
    float sleepSpeed = 0.0f;    // m/s under which it may fall asleep (0: Box3D's 0.05; debris settles sooner higher)
    float linearDamping = 0.0f, angularDamping = 0.0f; // 1/s: air drag on its motion and its spin (settles debris)
    bool lockRotation = false; // collisions never turn it
    uint32_t userData = 0; // typically the owning entity
    std::vector<Vec3f> hull = {}; // Hull: points in body space (scale applied); its convex hull is the shape
    /// Hull: more than one convex piece (a compound, all moving as one body): each one's points in body space.
    /// Set, it replaces `hull`.
    std::vector<std::vector<Vec3f>> hulls = {};
    /// Hull: ready-made hulls (a compound): set, it replaces `hulls` and `hull`.
    std::vector<PlacedHull> placedHulls = {};
};

struct BodyMove {
    uint32_t userData;
    Vec3f position;
    Quatf rotation;
};

/// Two bodies started touching (contact) or a body entered/left a sensor (a = sensor).
struct BodyPair {
    uint32_t a;
    uint32_t b;
};

/// Two bodies met faster than the hit threshold (1 m/s), either with hitEvents on: where, along which
/// normal (from a toward b) and how fast they were closing.
struct BodyHit {
    uint32_t a;
    uint32_t b;
    Vec3f point;
    Vec3f normal;
    float speed;
};

struct RayHit {
    uint32_t userData;
    Vec3f point;
    Vec3f normal;
    float fraction; // 0..1 along the ray
};

/// A job system the physics step can spread over (the engine's scheduler). Box3D splits each step
/// into tasks: run() starts one, wait() blocks until it's done (helping with other work meanwhile).
struct PhysicsJobs {
    virtual ~PhysicsJobs() = default;
    /// Threads that can run tasks besides the one stepping the world (0 = step on one thread).
    [[nodiscard]] virtual uint32_t workers() const noexcept = 0;
    /// Starts task(context); returns a handle for wait(), or nullptr if it already ran.
    virtual void* run(void (*task)(void*), void* context) = 0;
    virtual void wait(void* handle) = 0;
};

class PhysicsWorld {
public:
    /// Where Box3D's assert messages go (e.g. the engine log) before it breaks into the debugger.
    using AssertHandler = void (*)(const char* message);
    static void setAssertHandler(AssertHandler handler) noexcept;

    /// Worlds created without an explicit job system use this one (null: single-threaded).
    static void setDefaultJobs(PhysicsJobs* jobs) noexcept;
    [[nodiscard]] static PhysicsJobs* defaultJobs() noexcept;

    explicit PhysicsWorld(Vec3f gravity = {0.0f, -9.81f, 0.0f}, PhysicsJobs* jobs = defaultJobs());
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    void setGravity(Vec3f gravity) noexcept;
    /// Steps on `jobs` from now on. A Box3D world's worker count is fixed when it's made, so an
    /// empty world is rebuilt to match; with bodies in it this waits (returns false) for an empty one.
    bool setJobs(PhysicsJobs* jobs);
    /// Threads the step uses: 1 + the job system's workers when the world was (re)built.
    [[nodiscard]] uint32_t stepThreads() const noexcept;

    [[nodiscard]] BodyId createBody(const BodyDesc& desc);
    void destroyBody(BodyId id) noexcept;
    /// A static heightfield body (terrain): `count` x `count` samples `spacing` apart, row by row
    /// along +z, its first sample at `origin`. Heights are quantized to [minHeight, maxHeight]: give
    /// neighbouring fields the same range and their edges line up exactly. Cells split along the
    /// diagonal from (x, z+1) to (x+1, z). The samples are copied. Free with destroyBody.
    [[nodiscard]] BodyId createHeightField(Vec3f origin, int count, float spacing, const float* heights, float minHeight, float maxHeight,
                                           uint32_t userData, float friction = 0.8f);
    void setTransform(BodyId id, Vec3f position, Quatf rotation) noexcept;

    void applyImpulse(BodyId id, Vec3f impulse) noexcept;
    void applyForce(BodyId id, Vec3f force) noexcept;
    /// For the next step, at a world point (it turns the body too: buoyancy righting a boat).
    void applyForceAt(BodyId id, Vec3f force, Vec3f point) noexcept;
    void applyTorque(BodyId id, Vec3f torque) noexcept;
    [[nodiscard]] Vec3f angularVelocity(BodyId id) const noexcept; // rad/s, world
    [[nodiscard]] Vec3f centerOfMass(BodyId id) const noexcept;    // world
    [[nodiscard]] Vec3f velocity(BodyId id) const noexcept;
    [[nodiscard]] float mass(BodyId id) const noexcept;
    void setVelocity(BodyId id, Vec3f v) noexcept;
    void setAngularVelocity(BodyId id, Vec3f w) noexcept; // rad/s, world
    [[nodiscard]] bool awake(BodyId id) const noexcept;
    /// Static, kinematic or dynamic from now on (a settled pile made static costs nothing; woken: dynamic again).
    void setType(BodyId id, BodyType type) noexcept;
    /// Report (or stop reporting) this body's hard impacts: hits().
    void setHitEvents(BodyId id, bool on) noexcept;
    /// Report (or stop reporting) when this body starts touching something: contactsBegan. Off by default,
    /// so the crates stacked on a floor cost nothing; a contact is reported when either body has it on.
    void setContactEvents(BodyId id, bool on) noexcept;

    /// Closest hit along origin -> origin + translation (sensors are ignored).
    [[nodiscard]] std::optional<RayHit> raycast(Vec3f origin, Vec3f translation) const noexcept;
    /// Same, skipping bodies whose userData is `ignore` (e.g. the caster itself).
    [[nodiscard]] std::optional<RayHit> raycast(Vec3f origin, Vec3f translation, uint32_t ignore) const noexcept;
    /// A sphere swept along the translation: the first thing it would touch (sensors and `ignore` skipped).
    [[nodiscard]] std::optional<RayHit> sphereCast(Vec3f origin, float radius, Vec3f translation, uint32_t ignore = 0) const noexcept;
    /// userData of every body touching the sphere (sensors included), each once.
    [[nodiscard]] std::vector<uint32_t> overlapSphere(Vec3f center, float radius) const;

    void step(float dt, int subSteps = 4);

    /// Bodies that moved during the last step, as one contiguous array.
    [[nodiscard]] std::span<const BodyMove> moves() const noexcept;
    /// Events from the last step, contiguous like moves().
    [[nodiscard]] std::span<const BodyPair> contactsBegan() const noexcept;
    [[nodiscard]] std::span<const BodyHit> hits() const noexcept;
    /// Bodies being simulated right now (not asleep, not static).
    [[nodiscard]] int awakeBodies() const noexcept;
    [[nodiscard]] std::span<const BodyPair> sensorsEntered() const noexcept;
    [[nodiscard]] std::span<const BodyPair> sensorsExited() const noexcept;
    [[nodiscard]] uint32_t bodyCount() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace eng
