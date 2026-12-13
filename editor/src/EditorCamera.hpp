#pragma once
#include <algorithm>
#include <cmath>

#include <raylib.h>
#include <raymath.h>

/// Orbit camera: RMB orbit, MMB pan, wheel zoom. Only reacts while `active`.
class EditorCamera {
public:
    void update(bool active) {
        if (active) {
            const Vector2 d = GetMouseDelta();
            if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) {
                yaw_ -= d.x * kOrbitSpeed;
                pitch_ = std::clamp(pitch_ + d.y * kOrbitSpeed, -1.55f, 1.55f);
            }
            if (IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) {
                const Vector3 fwd = Vector3Normalize(target_ - cam_.position);
                const Vector3 right = Vector3Normalize(Vector3CrossProduct(fwd, cam_.up));
                const Vector3 up = Vector3CrossProduct(right, fwd);
                target_ += (right * -d.x + up * d.y) * (distance_ * kPanSpeed);
            }
            distance_ = std::clamp(distance_ * (1.0f - GetMouseWheelMove() * 0.1f), 0.5f, 500.0f);
        }
        const float cp = std::cos(pitch_);
        cam_.target = target_;
        cam_.position = target_ + Vector3{cp * std::sin(yaw_), std::sin(pitch_), cp * std::cos(yaw_)} * distance_;
    }

    [[nodiscard]] const Camera3D& camera() const noexcept { return cam_; }

private:
    static constexpr float kOrbitSpeed = 0.005f;
    static constexpr float kPanSpeed = 0.0015f;

    Vector3 target_{0, 0, 0};
    float yaw_ = 0.8f, pitch_ = 0.45f, distance_ = 18.0f;
    Camera3D cam_{{0, 0, 0}, {0, 0, 0}, {0, 1, 0}, 50.0f, CAMERA_PERSPECTIVE};
};
