#pragma once
#include <string>

#include <raylib.h>
#include <raymath.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/physics/PhysicsWorld.hpp"

// Components are plain data. Serialized ones declare kName; to add one, define it here,
// add it to SerializedComponents in SceneSerializer.cpp and give it a write/read overload.
namespace eng {

struct Tag {
    static constexpr const char* kName = "Tag";
    std::string name = "Entity";
};

struct TransformComponent {
    static constexpr const char* kName = "Transform";
    Vector3 position{0, 0, 0};
    Quaternion rotation{0, 0, 0, 1};
    Vector3 scale{1, 1, 1};

    [[nodiscard]] Matrix matrix() const noexcept {
        return MatrixMultiply(MatrixMultiply(MatrixScale(scale.x, scale.y, scale.z), QuaternionToMatrix(rotation)),
                              MatrixTranslate(position.x, position.y, position.z));
    }
};

struct MeshRenderer {
    static constexpr const char* kName = "MeshRenderer";
    ModelHandle model;
    Color tint = WHITE;
};

struct RigidBody {
    static constexpr const char* kName = "RigidBody";
    BodyType type = BodyType::Dynamic;
    float density = 1.0f;
    float friction = 0.6f;
    float restitution = 0.0f;
};

/// Collider size is in local units and gets multiplied by TransformComponent::scale.
struct Collider {
    static constexpr const char* kName = "Collider";
    ColliderShape shape = ColliderShape::Box;
    Vector3 halfExtents{0.5f, 0.5f, 0.5f};
    float radius = 0.5f;
};

// --- Runtime-only (never serialized) -----------------------------------------

/// Live Box3D body. Removing it destroys the body; Scene recreates it next fixed step.
struct PhysicsBody {
    BodyId id = 0;
};

/// Pose at the previous fixed step, used to interpolate rendering between steps.
struct PreviousPose {
    Vector3 position;
    Quaternion rotation;
};

} // namespace eng
