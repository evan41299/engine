#pragma once
#include <bitset>
#include <initializer_list>
#include <cmath>

#include <raylib.h>

/// The editor's view of the gamepads (any connected pad: they're merged), so the level can be flown,
/// blocked out and played without putting the controller down. Editor only: a shipped game has none of it.
///
///     left stick   fly                  right stick   look            LB / RB   down / up
///     L3           fast on / off        D-pad up/down fly speed (Build mode)
///     LT           quick menu (stick picks, A / RT chooses, B or LT closes)
///     RT           the last quick menu choice again
///     A            pick what's under the crosshair and move it: it follows the crosshair over the
///                  level; A puts it down, B puts it back, LB / RB and D-pad left/right turn it,
///                  D-pad up/down size it, Y lines it up with the surface
///     placing      the same buttons (and X: put down and keep placing)
///     Start        Play; editing while playing: Stop     Back   fly to the pick
///     R3           the mode wheel (PadModes: Build, Precise, Paint, Light, Terrain, Shape)
///     Share        in Play: edit while playing (the pads drive the editor) and back
///                  (pads without a readable Share: Back + Start)
///
/// The triggers count as buttons LT / RT (past 0.6 down, under 0.4 up). `active()`: the pad was used
/// last (not the mouse), so the crosshair aims instead of the cursor.
class EditorGamepad {
public:
    static constexpr int LT = GAMEPAD_BUTTON_LEFT_TRIGGER_2, RT = GAMEPAD_BUTTON_RIGHT_TRIGGER_2;
    static constexpr int SHARE = 30; // not one of raylib's: read from the raw buttons (see update)

    /// Reads the pads: all of them merged, or only pad `only` (co-op: one person each).
    void update(int only = -1);

    [[nodiscard]] bool down(int button) const { return down_[static_cast<size_t>(button)]; }
    [[nodiscard]] bool pressed(int button) const { return pressed_[static_cast<size_t>(button)]; }
    [[nodiscard]] Vector2 leftStick() const noexcept { return ls_; }  ///< after a radial dead zone, rescaled 0..1
    [[nodiscard]] Vector2 rightStick() const noexcept { return rs_; } ///< y down = positive (raylib's)
    [[nodiscard]] bool active() const noexcept { return active_; }
    /// LB / RB held: degrees to turn this frame, speeding up the longer they're held (90 to 270 deg/s).
    [[nodiscard]] float shoulderTurn(float dt);
    /// Share pressed, or Back + Start where a pad's Share can't be read.
    [[nodiscard]] bool sharePressed() const {
        return pressed(SHARE) || (down(GAMEPAD_BUTTON_MIDDLE_LEFT) && down(GAMEPAD_BUTTON_MIDDLE_RIGHT) &&
                                  (pressed(GAMEPAD_BUTTON_MIDDLE_LEFT) || pressed(GAMEPAD_BUTTON_MIDDLE_RIGHT)));
    }

    static float len(Vector2 v) { return std::sqrt(v.x * v.x + v.y * v.y); }

    /// Tests: this frame's state, as if read from a pad (pressed: down this frame, not last).
    void simulate(std::initializer_list<int> down, std::initializer_list<int> pressed, Vector2 left = {}, Vector2 right = {}) {
        down_.reset(), pressed_.reset();
        for (const int b : down) down_.set(static_cast<size_t>(b));
        for (const int b : pressed) pressed_.set(static_cast<size_t>(b)), down_.set(static_cast<size_t>(b));
        ls_ = left, rs_ = right, active_ = true;
    }

private:
    std::bitset<32> down_, pressed_;
    float turnHeld_ = 0.0f;
    Vector2 ls_{}, rs_{};
    bool active_ = false;
    int shareButton_[4] = {-2, -2, -2, -2}; // per pad: its raw Share button (-1 none, -2 not looked up yet)
};
