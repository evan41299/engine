#pragma once
#include <memory>

namespace eng {

struct Vec3f { float x, y, z; };

// Owns the Box3D world. Box3D types stay in the .cpp so swapping to Jolt later
// only touches engine/src/physics.
class PhysicsWorld {
public:
    explicit PhysicsWorld(Vec3f gravity = {0.0f, -9.81f, 0.0f});
    ~PhysicsWorld();
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    void step(float dt, int subSteps = 4);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace eng
