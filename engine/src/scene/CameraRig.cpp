#include "engine/scene/CameraRig.hpp"

#include <cmath>

#include <raymath.h>

#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"

namespace eng {

ArmPose armPose(const entt::registry& reg, entt::entity e, const CameraArm& arm) {
    ArmPose out;
    const entt::entity parent = hierarchy::parentOf(reg, e);
    float yaw = arm.yaw;
    if (parent != entt::null) {
        const auto pose = hierarchy::worldPose(reg, parent);
        out.pivot = Vector3Add(pose.position, Vector3RotateByQuaternion(Vector3Multiply(arm.offset, pose.scale), pose.rotation));
        if (arm.followParentYaw) {
            const Vector3 f = Vector3RotateByQuaternion({0, 0, -1}, pose.rotation);
            yaw += std::atan2(-f.x, -f.z) * RAD2DEG;
        }
    } else {
        out.pivot = arm.offset;
    }
    out.rotation = QuaternionFromEuler(arm.pitch * DEG2RAD, yaw * DEG2RAD, 0.0f);
    const Vector3 forward = Vector3RotateByQuaternion({0, 0, -1}, out.rotation);
    out.position = Vector3Subtract(out.pivot, Vector3Scale(forward, arm.length));
    return out;
}

Camera3D applyShake(Camera3D cam, float trauma, double t) {
    if (trauma <= 0.0f) return cam;
    const float s = trauma * trauma;
    // Sums of sines at unrelated frequencies: smooth, non-repeating enough, no noise table needed.
    const auto wobble = [t](double a, double b, double c) {
        return static_cast<float>(std::sin(t * a) * 0.5 + std::sin(t * b + 1.3) * 0.3 + std::sin(t * c + 4.1) * 0.2);
    };
    const float yaw = 3.0f * DEG2RAD * s * wobble(23.1, 37.7, 51.3), pitch = 3.0f * DEG2RAD * s * wobble(19.7, 41.9, 57.1);
    const float roll = 2.0f * DEG2RAD * s * wobble(17.3, 29.9, 47.7);
    const Vector3 forward = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
    const Vector3 right = Vector3Normalize(Vector3CrossProduct(forward, cam.up));
    const Vector3 up = Vector3CrossProduct(right, forward);
    Quaternion q = QuaternionMultiply(QuaternionFromAxisAngle(up, yaw), QuaternionFromAxisAngle(right, pitch));
    q = QuaternionMultiply(q, QuaternionFromAxisAngle(forward, roll));
    const Vector3 offset = Vector3Add(Vector3Scale(right, 0.06f * s * wobble(13.3, 27.1, 33.9)), Vector3Scale(up, 0.06f * s * wobble(11.9, 31.3, 39.7)));
    cam.position = Vector3Add(cam.position, offset);
    cam.target = Vector3Add(cam.position, Vector3RotateByQuaternion(forward, q));
    cam.up = Vector3RotateByQuaternion(up, q);
    return cam;
}

} // namespace eng
