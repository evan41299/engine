#include "engine/core/Input.hpp"

#include <algorithm>
#include <cmath>

namespace eng {

namespace {

constexpr int kMouseBase = InputFrame::kKeys;
constexpr int kPadBase = InputFrame::kKeys + InputFrame::kMouse;

int bit(Control c) {
    switch (c.kind) {
    case Control::Kind::Key: return c.code < InputFrame::kKeys ? c.code : -1;
    case Control::Kind::Mouse: return c.code < InputFrame::kMouse ? kMouseBase + c.code : -1;
    case Control::Kind::PadButton: return c.code < InputFrame::kPadButtons ? kPadBase + c.code : -1;
    default: return -1;
    }
}

bool isAxis(Control c) { return c.kind == Control::Kind::PadAxisPos || c.kind == Control::Kind::PadAxisNeg; }

/// A half-axis's strength from a signed axis value.
float strength(Control c, const std::array<float, InputFrame::kPadAxes>& axes) {
    if (c.code >= InputFrame::kPadAxes) return 0.0f;
    const float v = axes[c.code];
    return std::clamp(c.kind == Control::Kind::PadAxisPos ? v : -v, 0.0f, 1.0f);
}

/// Rescaled so the stick reads 0 at the edge of the dead zone and 1 at full travel.
float deadZone(float v) {
    const float a = std::abs(v);
    return a <= Input::kDeadZone ? 0.0f : std::copysign(std::min(1.0f, (a - Input::kDeadZone) / (1.0f - Input::kDeadZone)), v);
}

} // namespace

Input::Action Input::id(std::string_view action) {
    const std::string n = actionName(action);
    return entt::hashed_string::value(n.data(), n.size());
}

void Input::setMap(InputMap map) {
    map_ = std::move(map);
    rebuild();
}

bool Input::bind(std::string_view action, Control c) {
    const bool added = map_.bind(action, c);
    if (added) rebuild();
    return added;
}

void Input::rebuild() {
    byId_.clear();
    for (const InputAction& a : map_.actions) byId_[id(a.name)] = a.controls;
}

const std::vector<Control>* Input::controls(Action a) const {
    const auto it = byId_.find(a);
    return it == byId_.end() ? nullptr : &it->second;
}

void Input::update() {
    std::bitset<InputFrame::kButtons> now;
    std::array<float, InputFrame::kPadAxes> axes{};
    Vector2 mouse = GetMouseDelta();
    for (int k = 1; k < InputFrame::kKeys; ++k)
        if (IsKeyDown(k)) now.set(k);
    for (int b = 0; b < InputFrame::kMouse; ++b)
        if (IsMouseButtonDown(b)) now.set(kMouseBase + b);
    if (IsGamepadAvailable(0)) {
        for (int b = 1; b < InputFrame::kPadButtons; ++b)
            if (IsGamepadButtonDown(0, b)) now.set(kPadBase + b);
        for (int a = 0; a < InputFrame::kPadAxes; ++a) {
            const float v = GetGamepadAxisMovement(0, a);
            axes[a] = a >= GAMEPAD_AXIS_LEFT_TRIGGER ? std::clamp((v + 1.0f) * 0.5f, 0.0f, 1.0f) : deadZone(v); // triggers rest at -1
        }
    }
    if (blocked_) { // the UI has the devices: the game sees nothing, and keys held into or out of it don't "press"
        prevDown_ = now;
        gathering_.down.reset();
        gathering_.axes = {};
        return;
    }
    gathering_.pressed |= now & ~prevDown_;
    gathering_.released |= prevDown_ & ~now;
    gathering_.down = now;
    gathering_.axes = axes;
    gathering_.mouseDelta.x += mouse.x;
    gathering_.mouseDelta.y += mouse.y;
    prevDown_ = now;
}

InputFrame Input::takeStep() {
    InputFrame f = gathering_;
    f.prevAxes = step_.axes;
    gathering_.pressed.reset();
    gathering_.released.reset();
    gathering_.mouseDelta = {};
    return f;
}

float Input::value(Control c) const {
    if (isAxis(c)) return strength(c, step_.axes);
    const int b = bit(c);
    return b >= 0 && step_.down.test(static_cast<size_t>(b)) ? 1.0f : 0.0f;
}

float Input::value(Action a) const {
    float v = 0.0f;
    if (const auto* list = controls(a))
        for (const Control c : *list) v = std::max(v, value(c));
    return v;
}

bool Input::pressed(Action a) const {
    if (const auto* list = controls(a))
        for (const Control c : *list) {
            if (isAxis(c) ? strength(c, step_.prevAxes) < kThreshold && strength(c, step_.axes) >= kThreshold
                          : bit(c) >= 0 && step_.pressed.test(static_cast<size_t>(bit(c))))
                return true;
        }
    return false;
}

bool Input::released(Action a) const {
    if (const auto* list = controls(a))
        for (const Control c : *list) {
            if (isAxis(c) ? strength(c, step_.prevAxes) >= kThreshold && strength(c, step_.axes) < kThreshold
                          : bit(c) >= 0 && step_.released.test(static_cast<size_t>(bit(c))))
                return true;
        }
    return false;
}

} // namespace eng
