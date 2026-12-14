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
enum class ColliderShape : uint8_t { Box, Sphere, Capsule };

using BodyId = uint64_t; // 0 = invalid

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
    bool lockRotation = false; // collisions never turn it
    uint32_t userData = 0; // typically the owning entity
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

struct RayHit {
    uint32_t userData;
    Vec3f point;
    Vec3f normal;
    float fraction; // 0..1 along the ray
};

class PhysicsWorld {
public:
    /// Where Box3D's assert messages go (e.g. the engine log) before it breaks into the debugger.
    using AssertHandler = void (*)(const char* message);
    static void setAssertHandler(AssertHandler handler) noexcept;

    explicit PhysicsWorld(Vec3f gravity = {0.0f, -9.81f, 0.0f});
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    void setGravity(Vec3f gravity) noexcept;

    [[nodiscard]] BodyId createBody(const BodyDesc& desc);
    void destroyBody(BodyId id) noexcept;
    void setTransform(BodyId id, Vec3f position, Quatf rotation) noexcept;

    void applyImpulse(BodyId id, Vec3f impulse) noexcept;
    void applyForce(BodyId id, Vec3f force) noexcept;
    [[nodiscard]] Vec3f velocity(BodyId id) const noexcept;
    [[nodiscard]] float mass(BodyId id) const noexcept;
    void setVelocity(BodyId id, Vec3f v) noexcept;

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
    [[nodiscard]] std::span<const BodyPair> sensorsEntered() const noexcept;
    [[nodiscard]] std::span<const BodyPair> sensorsExited() const noexcept;
    [[nodiscard]] uint32_t bodyCount() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace eng
