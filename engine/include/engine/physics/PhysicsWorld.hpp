#pragma once
#include <cstdint>
#include <memory>
#include <span>

// Engine-facing physics API. Box3D types stay in the .cpp, so this header has no
// third-party dependency and swapping the backend (e.g. to Jolt) touches one file.
namespace eng {

struct Vec3f { float x = 0, y = 0, z = 0; };
struct Quatf { float x = 0, y = 0, z = 0, w = 1; };

enum class BodyType : uint8_t { Static, Kinematic, Dynamic };
enum class ColliderShape : uint8_t { Box, Sphere };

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
    uint32_t userData = 0; // typically the owning entity
};

struct BodyMove {
    uint32_t userData;
    Vec3f position;
    Quatf rotation;
};

class PhysicsWorld {
public:
    explicit PhysicsWorld(Vec3f gravity = {0.0f, -9.81f, 0.0f});
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    [[nodiscard]] BodyId createBody(const BodyDesc& desc);
    void destroyBody(BodyId id) noexcept;
    void setTransform(BodyId id, Vec3f position, Quatf rotation) noexcept;

    void step(float dt, int subSteps = 4);

    /// Bodies that moved during the last step, as one contiguous array.
    [[nodiscard]] std::span<const BodyMove> moves() const noexcept;
    [[nodiscard]] uint32_t bodyCount() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace eng
