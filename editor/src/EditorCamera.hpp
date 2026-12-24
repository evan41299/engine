#pragma once
#include <algorithm>
#include <cmath>

#include <raylib.h>
#include <raymath.h>

/// Editor camera (Unreal/Unity style).
///  RMB drag: look         RMB + WASD: fly, E/Q up/down, Shift fast, wheel = fly speed
///  Alt+LMB drag: orbit    MMB drag: pan    wheel: zoom    F: focus selection
///  Gamepad (EditorGamepad): left stick fly, right stick look, LB/RB down/up
/// A drag that starts in the viewport keeps control until the button is released,
/// even if the cursor leaves the viewport.
class EditorCamera {
public:
    void update(bool hovered, float dt) {
        if (hovered && IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) flying_ = true;
        if (hovered && IsMouseButtonPressed(MOUSE_BUTTON_MIDDLE)) panning_ = true;
        if (hovered && IsKeyDown(KEY_LEFT_ALT) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) orbiting_ = true;
        if (!IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) flying_ = false;
        if (!IsMouseButtonDown(MOUSE_BUTTON_MIDDLE)) panning_ = false;
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) orbiting_ = false;

        const Vector2 d = GetMouseDelta();
        const Vector3 fwd = Vector3Normalize(target_ - cam_.position);
        const Vector3 right = Vector3Normalize(Vector3CrossProduct(fwd, {0, 1, 0}));
        const Vector3 up = Vector3CrossProduct(right, fwd);

        if (orbiting_) rotate(d); // pivot fixed, camera circles it

        if (flying_) {
            const Vector3 eye = cam_.position;
            rotate(d);
            target_ = eye - offset() * distance_; // look in place: keep the eye, move the pivot
            flySpeed_ = std::clamp(flySpeed_ * (1.0f + GetMouseWheelMove() * 0.15f), 0.5f, 500.0f);

            Vector3 move{};
            if (IsKeyDown(KEY_W)) move += fwd;
            if (IsKeyDown(KEY_S)) move -= fwd;
            if (IsKeyDown(KEY_D)) move += right;
            if (IsKeyDown(KEY_A)) move -= right;
            if (IsKeyDown(KEY_E)) move.y += 1.0f;
            if (IsKeyDown(KEY_Q)) move.y -= 1.0f;
            const float boost = IsKeyDown(KEY_LEFT_SHIFT) ? 3.0f : 1.0f;
            // Moving the pivot moves the whole rig, so orbit/zoom stay consistent after flying.
            if (Vector3LengthSqr(move) > 0) target_ += Vector3Normalize(move) * (flySpeed_ * boost * dt);
        } else if (hovered) {
            distance_ = std::clamp(distance_ * (1.0f - GetMouseWheelMove() * 0.1f), 0.5f, 500.0f);
        }
        if (panning_) target_ += (right * -d.x + up * d.y) * (distance_ * kPanSpeed);

        // Smooth focus transition (F).
        if (focusing_) {
            const float k = 1.0f - std::exp(-12.0f * dt);
            target_ = Vector3Lerp(target_, focusTarget_, k);
            distance_ = Lerp(distance_, focusDistance_, k);
            focusing_ = Vector3Distance(target_, focusTarget_) > 0.01f && !capturingMouse();
        }

        cam_.target = target_;
        cam_.position = target_ + offset() * distance_;
    }

    /// A gamepad flying it: `move` (left stick: x right, y back), `look` (right stick, like the mouse
    /// with RMB held), `rise` -1..1 down/up. Moves the whole rig, so orbit and zoom carry on after.
    void padFly(Vector2 move, Vector2 look, float rise, bool fast, float dt) {
        if (move.x == 0 && move.y == 0 && look.x == 0 && look.y == 0 && rise == 0) return;
        focusing_ = false;
        const Vector3 eye = cam_.position;
        yaw_ -= look.x * kPadLook * dt;
        pitch_ = std::clamp(pitch_ + look.y * kPadLook * dt, -1.55f, 1.55f);
        const Vector3 fwd = Vector3Negate(offset()), right = Vector3Normalize(Vector3CrossProduct(fwd, {0, 1, 0}));
        const Vector3 v = fwd * -move.y + right * move.x + Vector3{0, rise, 0};
        target_ = eye - offset() * distance_ + v * (flySpeed_ * (fast ? 3.0f : 1.0f) * dt);
        cam_.target = target_;
        cam_.position = target_ + offset() * distance_;
    }
    void scaleFlySpeed(float k) noexcept { flySpeed_ = std::clamp(flySpeed_ * k, 0.5f, 500.0f); }

    void focus(Vector3 point, float radius) {
        focusTarget_ = point;
        focusDistance_ = std::max(radius * 3.0f, 2.0f);
        focusing_ = true;
    }

    /// Jump to look from `eye` along `forward` (piloting a camera entity); the pivot stays the same
    /// distance ahead, so orbit and zoom keep working.
    void lookFrom(Vector3 eye, Vector3 forward) noexcept {
        const Vector3 f = Vector3Normalize(forward);
        pitch_ = std::clamp(std::asin(std::clamp(-f.y, -1.0f, 1.0f)), -1.55f, 1.55f);
        yaw_ = std::atan2(-f.x, -f.z);
        focusing_ = false;
        target_ = eye - offset() * distance_;
        cam_.target = target_;
        cam_.position = eye;
    }
    void setFov(float fovy) noexcept { cam_.fovy = fovy; }
    /// Orbit the pivot to these angles (radians; yaw 0 looks down -Z, pitch up from the horizon), keeping its distance.
    void orbitTo(float yaw, float pitch) noexcept {
        yaw_ = yaw, pitch_ = std::clamp(pitch, -1.55f, 1.55f), focusing_ = false;
        cam_.target = target_;
        cam_.position = target_ + offset() * distance_;
    }
    [[nodiscard]] float yaw() const noexcept { return yaw_; }
    [[nodiscard]] float pitch() const noexcept { return pitch_; }
    static constexpr float kDefaultFov = 50.0f;

    [[nodiscard]] bool capturingMouse() const noexcept { return flying_ || panning_ || orbiting_; }
    [[nodiscard]] float flySpeed() const noexcept { return flySpeed_; }
    [[nodiscard]] const Camera3D& camera() const noexcept { return cam_; }

private:
    /// Unit vector from pivot to eye.
    [[nodiscard]] Vector3 offset() const noexcept {
        const float cp = std::cos(pitch_);
        return {cp * std::sin(yaw_), std::sin(pitch_), cp * std::cos(yaw_)};
    }

    void rotate(Vector2 d) noexcept {
        yaw_ -= d.x * kLookSpeed;
        pitch_ = std::clamp(pitch_ + d.y * kLookSpeed, -1.55f, 1.55f);
    }

    static constexpr float kLookSpeed = 0.004f;
    static constexpr float kPanSpeed = 0.0015f;
    static constexpr float kPadLook = 2.6f; // rad/s at full tilt

    Vector3 target_{0, 0, 0};
    float yaw_ = 0.8f, pitch_ = 0.45f, distance_ = 18.0f;
    float flySpeed_ = 8.0f;
    bool flying_ = false, panning_ = false, orbiting_ = false;

    bool focusing_ = false;
    Vector3 focusTarget_{};
    float focusDistance_ = 0.0f;

    Camera3D cam_{{0, 0, 0}, {0, 0, 0}, {0, 1, 0}, kDefaultFov, CAMERA_PERSPECTIVE};
};
