#pragma once
#include <bitset>
#include <cmath>

#include <raylib.h>

/// The editor's view of the gamepads (any connected pad: they're merged) outside Play, so the level
/// can be flown, blocked out and played without putting the controller down:
///
///     left stick   fly                  right stick   look            LB / RB   down / up
///     L3 (held)    fast                 D-pad up/down fly speed
///     LT           quick menu (stick picks, RT / A chooses, B or LT closes; RT at once: the last again)
///     placing      the crosshair aims; RT / A put it down, X put down and keep placing, B cancel,
///                  D-pad left/right turn, D-pad up/down raise, Y line up with the surface
///     Start        Play                 in Play, Start + Back   Stop
///
/// The triggers count as buttons LT / RT (past 0.6 down, under 0.4 up). `active()`: the pad was used
/// last (not the mouse), so the crosshair aims instead of the cursor.
class EditorGamepad {
public:
    static constexpr int LT = GAMEPAD_BUTTON_LEFT_TRIGGER_2, RT = GAMEPAD_BUTTON_RIGHT_TRIGGER_2;

    void update() {
        const std::bitset<32> was = down_;
        down_.reset();
        ls_ = rs_ = {};
        bool any = false;
        for (int g = 0; g < 4; ++g) {
            if (!IsGamepadAvailable(g)) continue;
            any = true;
            for (int b = 1; b < 32; ++b)
                if (b != LT && b != RT && IsGamepadButtonDown(g, b)) down_.set(static_cast<size_t>(b));
            const auto trigger = [&](int axis, int bit) { // triggers rest at -1
                const float v = (GetGamepadAxisMovement(g, axis) + 1.0f) * 0.5f;
                if (v > 0.6f || (was[static_cast<size_t>(bit)] && v > 0.4f)) down_.set(static_cast<size_t>(bit));
            };
            trigger(GAMEPAD_AXIS_LEFT_TRIGGER, LT), trigger(GAMEPAD_AXIS_RIGHT_TRIGGER, RT);
            strongest(ls_, {GetGamepadAxisMovement(g, GAMEPAD_AXIS_LEFT_X), GetGamepadAxisMovement(g, GAMEPAD_AXIS_LEFT_Y)});
            strongest(rs_, {GetGamepadAxisMovement(g, GAMEPAD_AXIS_RIGHT_X), GetGamepadAxisMovement(g, GAMEPAD_AXIS_RIGHT_Y)});
        }
        pressed_ = down_ & ~was;
        if (!any) return void(active_ = false);
        if (down_.any() || len(ls_) > 0 || len(rs_) > 0) active_ = true;
        const Vector2 m = GetMouseDelta();
        if (std::abs(m.x) + std::abs(m.y) > 2.0f || IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) active_ = false;
    }

    [[nodiscard]] bool down(int button) const { return down_[static_cast<size_t>(button)]; }
    [[nodiscard]] bool pressed(int button) const { return pressed_[static_cast<size_t>(button)]; }
    [[nodiscard]] Vector2 leftStick() const noexcept { return ls_; }  ///< after a radial dead zone, rescaled 0..1
    [[nodiscard]] Vector2 rightStick() const noexcept { return rs_; } ///< y down = positive (raylib's)
    [[nodiscard]] bool active() const noexcept { return active_; }

    static float len(Vector2 v) { return std::sqrt(v.x * v.x + v.y * v.y); }

private:
    static constexpr float kDead = 0.2f;
    static void strongest(Vector2& into, Vector2 raw) {
        const float l = len(raw);
        if (l <= kDead || l <= len(into)) return;
        const float k = std::fmin(1.0f, (l - kDead) / (1.0f - kDead)) / l;
        into = {raw.x * k, raw.y * k};
    }

    std::bitset<32> down_, pressed_;
    Vector2 ls_{}, rs_{};
    bool active_ = false;
};
