#pragma once
#include <entt/entity/registry.hpp>
#include <raylib.h>

namespace eng {

struct CameraArm;

/// Where a camera arm wants its camera, before lag and collision.
struct ArmPose {
    Vector3 pivot{};       // world point the arm hangs from
    Vector3 position{};    // camera at full length
    Quaternion rotation{0, 0, 0, 1};
};

[[nodiscard]] ArmPose armPose(const entt::registry& reg, entt::entity e, const CameraArm& arm);

/// The view's offset for a camera's shake right now (pure visual: transforms don't change).
/// `seconds` drives the noise; returns the camera moved and turned slightly.
[[nodiscard]] Camera3D applyShake(Camera3D cam, float trauma, double seconds);

} // namespace eng
