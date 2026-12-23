#include "engine/core/Input.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <iterator>

#if __has_include(<GLFW/glfw3.h>)
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#endif

namespace eng {

namespace {

constexpr int kMouseBase = InputFrame::kKeys;
constexpr int kPadBase = InputFrame::kKeys + InputFrame::kMouse;
const std::bitset<InputFrame::kButtons> kKeysMouseBits = [] {
    std::bitset<InputFrame::kButtons> b;
    for (int i = 0; i < kPadBase; ++i) b.set(static_cast<size_t>(i));
    return b;
}();
const InputFrame kNoInput{};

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

// ---- players and devices ----

std::array<PlayerDevices, kMaxPlayers> Input::autoAssign(int players, uint8_t connected) {
    std::array<PlayerDevices, kMaxPlayers> out{};
    players = std::clamp(players, 1, kMaxPlayers);
    std::vector<uint8_t> pads;
    for (uint8_t i = 0; i < DeviceState::kGamepads; ++i)
        if (connected & (1u << i)) pads.push_back(i);
    out[0].keyboardMouse = true;
    if (players == 1) {
        out[0].gamepads = connected; // alone: any controller works
        return out;
    }
    const bool padEach = static_cast<int>(pads.size()) >= players; // else player one plays on the keyboard
    for (int p = padEach ? 0 : 1, next = 0; p < players && next < static_cast<int>(pads.size()); ++p, ++next)
        out[static_cast<size_t>(p)].gamepads = static_cast<uint8_t>(1u << pads[static_cast<size_t>(next)]);
    return out;
}

void Input::merge(const DeviceState& state, PlayerDevices devices, std::bitset<InputFrame::kButtons>& down,
                  std::array<float, InputFrame::kPadAxes>& axes) {
    down.reset();
    axes = {};
    if (devices.keyboardMouse)
        for (int b = 0; b < kPadBase; ++b) down[static_cast<size_t>(b)] = state.keysMouse[static_cast<size_t>(b)];
    for (int g = 0; g < DeviceState::kGamepads; ++g) {
        if (!(devices.gamepads & (1u << g)) || !(state.connected & (1u << g))) continue;
        const auto& pad = state.padButtons[static_cast<size_t>(g)];
        for (int b = 0; b < InputFrame::kPadButtons; ++b)
            if (pad[static_cast<size_t>(b)]) down.set(static_cast<size_t>(kPadBase + b));
        for (int a = 0; a < InputFrame::kPadAxes; ++a) { // the stick pushed furthest wins
            const float v = state.padAxes[static_cast<size_t>(g)][static_cast<size_t>(a)];
            if (std::abs(v) > std::abs(axes[static_cast<size_t>(a)])) axes[static_cast<size_t>(a)] = v;
        }
    }
}

int Input::players() const noexcept { return std::popcount(active_); }

void Input::setPlayers(int count) {
    players_ = std::clamp(count, 1, kMaxPlayers);
    active_ = static_cast<uint8_t>((1u << players_) - 1u);
    claimed_ = 0;
    if (autoDevices_) devices_ = autoAssign(players_, connected_);
    rebuildShared();
}

void Input::setDevices(PlayerId player, PlayerDevices devices) {
    if (player >= kMaxPlayers) return;
    autoDevices_ = false;
    devices_[player] = devices;
}

void Input::autoDevices() {
    autoDevices_ = true;
    devices_ = autoAssign(players_, connected_);
}

int Input::gamepadsConnected() const noexcept { return std::popcount(connected_); }

// ---- frame side ----

DeviceState Input::sample() {
    DeviceState s;
    s.mouseDelta = GetMouseDelta();
    for (int k = 1; k < InputFrame::kKeys; ++k)
        if (IsKeyDown(k)) s.keysMouse.set(static_cast<size_t>(k));
    for (int b = 0; b < InputFrame::kMouse; ++b)
        if (IsMouseButtonDown(b)) s.keysMouse.set(static_cast<size_t>(kMouseBase + b));
    for (int g = 0; g < DeviceState::kGamepads; ++g) {
        if (!IsGamepadAvailable(g)) continue;
        s.connected |= static_cast<uint8_t>(1u << g);
        for (int b = 1; b < InputFrame::kPadButtons; ++b)
            if (IsGamepadButtonDown(g, b)) s.padButtons[static_cast<size_t>(g)].set(static_cast<size_t>(b));
        for (int a = 0; a < InputFrame::kPadAxes; ++a) {
            const float v = GetGamepadAxisMovement(g, a);
            s.padAxes[static_cast<size_t>(g)][static_cast<size_t>(a)] =
                a >= GAMEPAD_AXIS_LEFT_TRIGGER ? std::clamp((v + 1.0f) * 0.5f, 0.0f, 1.0f) : deadZone(v); // triggers rest at -1
        }
    }
    return s;
}

namespace {
const char* padButtonName(int b) {
    static constexpr const char* kNames[]{"?", "D-pad up", "D-pad right", "D-pad down", "D-pad left", "Y", "B", "A", "X", "LB", "LT",
                                          "RB", "RT", "Back", "Guide", "Start", "L3", "R3"};
    return b >= 0 && b < static_cast<int>(std::size(kNames)) ? kNames[b] : "?";
}
const char* padAxisName(int a) {
    static constexpr const char* kNames[]{"left stick X", "left stick Y", "right stick X", "right stick Y", "LT", "RT"};
    return a >= 0 && a < static_cast<int>(std::size(kNames)) ? kNames[a] : "?";
}
} // namespace

void Input::update() {
    const DeviceState s = sample();
    for (int g = 0; g < DeviceState::kGamepads; ++g) { // say what was plugged in: a pad without a layout shows up but sends nothing
        const auto bit = 1u << g;
        if (!((s.connected ^ connected_) & bit)) continue;
        if (!(s.connected & bit)) {
            TraceLog(LOG_INFO, "INPUT: gamepad %d disconnected", g + 1);
            continue;
        }
#if __has_include(<GLFW/glfw3.h>)
        if (!glfwJoystickIsGamepad(g)) {
            TraceLog(LOG_WARNING, "INPUT: gamepad %d connected: %s, but there's no button layout for it (GUID %s), so it sends nothing. "
                     "Add its line to content/input/gamecontrollerdb.txt", g + 1, GetGamepadName(g), glfwGetJoystickGUID(g));
            continue;
        }
#endif
        TraceLog(LOG_INFO, "INPUT: gamepad %d connected: %s", g + 1, GetGamepadName(g));
    }
    if (logPads_) // each button and each stick or trigger crossing half way, to test a pad
        for (int g = 0; g < DeviceState::kGamepads; ++g) {
            const auto& now = s.padButtons[static_cast<size_t>(g)], &was = prev_.padButtons[static_cast<size_t>(g)];
            for (int b = 1; b < InputFrame::kPadButtons; ++b)
                if (now[static_cast<size_t>(b)] != was[static_cast<size_t>(b)])
                    TraceLog(LOG_INFO, "INPUT: gamepad %d %s %s", g + 1, padButtonName(b), now[static_cast<size_t>(b)] ? "down" : "up");
            for (int a = 0; a < InputFrame::kPadAxes; ++a) {
                const auto zone = [](float v) { return v > kThreshold ? 1 : v < -kThreshold ? -1 : 0; };
                const float v = s.padAxes[static_cast<size_t>(g)][static_cast<size_t>(a)];
                if (const int z = zone(v); z != zone(prev_.padAxes[static_cast<size_t>(g)][static_cast<size_t>(a)]))
                    TraceLog(LOG_INFO, "INPUT: gamepad %d %s %s (%.2f)", g + 1, padAxisName(a), z > 0 ? "+" : z < 0 ? "-" : "back to centre", v);
            }
        }
    process(s);
}

void Input::process(const DeviceState& state) {
    if (state.connected != connected_) { // plugged in or out: hand the pads out again
        connected_ = state.connected;
        if (autoDevices_) devices_ = autoAssign(players_, connected_);
    }
    // Blocked = the editor UI has keyboard & mouse. Gamepads never drive the UI, so they always reach the game.
    if (players() < joinUpTo_) detectJoins(state);
    claimed_ &= state.connected;
    for (int g = 0; g < DeviceState::kGamepads; ++g) // a pad its owner plays with is theirs: its A is a jump, not a join
        if (state.padButtons[static_cast<size_t>(g)].any() ||
            std::ranges::any_of(state.padAxes[static_cast<size_t>(g)], [](float v) { return std::abs(v) > kThreshold; }))
            claimed_ |= static_cast<uint8_t>(state.connected & (1u << g));
    prev_ = state;
    std::vector<int> leaveBits;
    if (leaving_) {
        const auto [keys, buttons] = keysAndButtons("leave", {KEY_BACKSPACE}, {GAMEPAD_BUTTON_MIDDLE_LEFT});
        for (const int k : keys) leaveBits.push_back(k);
        for (const int b : buttons) leaveBits.push_back(kPadBase + b);
    }
    std::vector<PlayerId> leaving;
    for (int i = 0; i < players_; ++i) {
        const auto p = static_cast<size_t>(i);
        if (!playing(static_cast<PlayerId>(i))) continue;
        std::bitset<InputFrame::kButtons> now, live;
        std::array<float, InputFrame::kPadAxes> axes{};
        merge(state, devices_[p], now, axes);
        live = now;
        if (blocked_ && devices_[p].keyboardMouse) live &= ~kKeysMouseBits; // keys held into or out of the UI don't "press" either
        if (padsBlocked_) live &= kKeysMouseBits, axes = {};
        if (std::ranges::any_of(leaveBits, [&](int b) { return b >= 0 && b < InputFrame::kButtons && live[static_cast<size_t>(b)] && !prevDown_[p][static_cast<size_t>(b)]; }))
            leaving.push_back(static_cast<PlayerId>(i));
        InputFrame& g = gathering_[p];
        g.pressed |= live & ~prevDown_[p];
        g.released |= prevDown_[p] & ~now & (blocked_ ? ~kKeysMouseBits : ~decltype(now){}) & (padsBlocked_ ? kKeysMouseBits : ~decltype(now){});
        g.down = live;
        g.axes = axes;
        if (devices_[p].keyboardMouse && !blocked_) g.mouseDelta.x += state.mouseDelta.x, g.mouseDelta.y += state.mouseDelta.y;
        prevDown_[p] = now;
    }
    for (const PlayerId p : leaving) removePlayer(p);
}

bool Input::removePlayer(PlayerId player) {
    if (!playing(player) || players() <= 1) return false;
    active_ = static_cast<uint8_t>(active_ & ~(1u << player));
    autoDevices_ = false; // the others keep what they have
    devices_[player] = {};
    gathering_[player] = {}, step_[player] = {}, prevDown_[player].reset();
    while (players_ > 1 && !playing(static_cast<PlayerId>(players_ - 1))) --players_;
    leaves_.push_back(player);
    rebuildShared();
    return true;
}

std::pair<std::vector<int>, std::vector<int>> Input::keysAndButtons(std::string_view action, std::vector<int> keys, std::vector<int> buttons) const {
    if (const auto* bound = controls(id(action))) { // the project's binding replaces the defaults
        keys.clear(), buttons.clear();
        for (const Control c : *bound)
            if (c.kind == Control::Kind::Key) keys.push_back(c.code);
            else if (c.kind == Control::Kind::PadButton) buttons.push_back(c.code);
    }
    return {std::move(keys), std::move(buttons)};
}

// ---- joining ----

int Input::addPlayerNow(PlayerDevices devices) {
    const int keep = std::exchange(joinUpTo_, kMaxPlayers);
    const bool added = addPlayer(prev_, devices);
    joinUpTo_ = keep;
    return added ? joins_.back() : -1;
}

bool Input::addPlayer(const DeviceState& state, PlayerDevices devices) {
    if (players() >= std::min(joinUpTo_, kMaxPlayers)) return false;
    PlayerId p = 0; // the lowest free number: someone who left leaves a gap the next player fills
    while (playing(p)) ++p;
    players_ = std::max(players_, p + 1);
    active_ = static_cast<uint8_t>(active_ | 1u << p);
    autoDevices_ = false; // from now on devices stay where joining put them
    devices_[p] = devices;
    gathering_[p] = {};
    std::array<float, InputFrame::kPadAxes> axes{};
    merge(state, devices, prevDown_[p], axes); // the join press itself isn't the new player's first "jump"
    joins_.push_back(p);
    std::string how = devices.keyboardMouse ? "keyboard & mouse" : "";
    for (int g = 0; g < DeviceState::kGamepads; ++g)
        if (devices.gamepads & (1u << g)) how += (how.empty() ? "gamepad " : " + gamepad ") + std::to_string(g + 1);
    TraceLog(LOG_INFO, "INPUT: player %d joined on %s", p + 1, how.c_str());
    return true;
}

void Input::detectJoins(const DeviceState& state) {
    // Join controls: the project's "join" action, else Enter / Start / A / X.
    const auto [keys, buttons] = keysAndButtons("join", {KEY_ENTER, KEY_KP_ENTER},
                                                {GAMEPAD_BUTTON_MIDDLE_RIGHT, GAMEPAD_BUTTON_RIGHT_FACE_DOWN, GAMEPAD_BUTTON_RIGHT_FACE_LEFT});
    const auto owner = [&](auto&& owns) {
        for (int p = 0; p < players_; ++p)
            if (playing(static_cast<PlayerId>(p)) && owns(devices_[static_cast<size_t>(p)])) return p;
        return -1;
    };
    if (!blocked_ && owner([](PlayerDevices d) { return d.keyboardMouse; }) < 0)
        for (const int k : keys)
            if (state.keysMouse[static_cast<size_t>(k)] && !prev_.keysMouse[static_cast<size_t>(k)] && addPlayer(state, {true, 0})) break;
    for (int g = 0; g < DeviceState::kGamepads && !padsBlocked_; ++g) {
        if (!(state.connected & (1u << g))) continue;
        const auto bitOf = static_cast<uint8_t>(1u << g);
        const bool pressed = std::ranges::any_of(buttons, [&](int b) {
            return b < InputFrame::kPadButtons && state.padButtons[static_cast<size_t>(g)][static_cast<size_t>(b)] &&
                   !prev_.padButtons[static_cast<size_t>(g)][static_cast<size_t>(b)];
        });
        if (!pressed) continue;
        const int p = owner([&](PlayerDevices d) { return (d.gamepads & bitOf) != 0; });
        if (p >= 0) { // only a spare pad moves: a player's one and only device, or one they've played with, stays theirs
            PlayerDevices& d = devices_[static_cast<size_t>(p)];
            if ((!d.keyboardMouse && d.gamepads == bitOf) || (claimed_ & bitOf)) continue;
            if (players() >= std::min(joinUpTo_, kMaxPlayers)) break;
            d.gamepads = static_cast<uint8_t>(d.gamepads & ~bitOf);
        }
        addPlayer(state, {false, bitOf});
    }
}

// ---- step side ----

InputFrame Input::takeStep(PlayerId player) {
    if (player >= kMaxPlayers) return {};
    InputFrame& g = gathering_[player];
    InputFrame f = g;
    f.prevAxes = step_[player].axes;
    g.pressed.reset();
    g.released.reset();
    g.mouseDelta = {};
    return f;
}

void Input::setStep(const InputFrame& frame, PlayerId player) {
    if (player >= kMaxPlayers) return;
    step_[player] = frame;
    rebuildShared();
}

void Input::beginStep() {
    for (int p = 0; p < kMaxPlayers; ++p) step_[static_cast<size_t>(p)] = playing(static_cast<PlayerId>(p)) ? takeStep(static_cast<PlayerId>(p)) : InputFrame{};
    rebuildShared();
}

void Input::rebuildShared() {
    shared_ = {};
    for (int i = 0; i < players_; ++i) {
        if (!playing(static_cast<PlayerId>(i))) continue;
        const InputFrame& f = step_[static_cast<size_t>(i)];
        shared_.down |= f.down;
        shared_.pressed |= f.pressed;
        shared_.released |= f.released;
        for (size_t a = 0; a < shared_.axes.size(); ++a) { // the stick pushed furthest, by anyone
            if (std::abs(f.axes[a]) > std::abs(shared_.axes[a])) shared_.axes[a] = f.axes[a];
            if (std::abs(f.prevAxes[a]) > std::abs(shared_.prevAxes[a])) shared_.prevAxes[a] = f.prevAxes[a];
        }
        shared_.mouseDelta.x += f.mouseDelta.x;
        shared_.mouseDelta.y += f.mouseDelta.y;
    }
}

const InputFrame& Input::step(PlayerId player) const {
    if (player == kAnyPlayer) return shared_;
    return player < kMaxPlayers ? step_[player] : kNoInput;
}

// ---- queries ----

float Input::value(Control c, PlayerId p) const {
    const InputFrame& f = step(p);
    if (isAxis(c)) return strength(c, f.axes);
    const int b = bit(c);
    return b >= 0 && f.down.test(static_cast<size_t>(b)) ? 1.0f : 0.0f;
}

float Input::value(Action a, PlayerId p) const {
    float v = 0.0f;
    if (const auto* list = controls(a))
        for (const Control c : *list) v = std::max(v, value(c, p));
    return v;
}

bool Input::pressed(Action a, PlayerId p) const {
    const InputFrame& f = step(p);
    if (const auto* list = controls(a))
        for (const Control c : *list)
            if (isAxis(c) ? strength(c, f.prevAxes) < kThreshold && strength(c, f.axes) >= kThreshold
                          : bit(c) >= 0 && f.pressed.test(static_cast<size_t>(bit(c))))
                return true;
    return false;
}

bool Input::released(Action a, PlayerId p) const {
    const InputFrame& f = step(p);
    if (const auto* list = controls(a))
        for (const Control c : *list)
            if (isAxis(c) ? strength(c, f.prevAxes) >= kThreshold && strength(c, f.axes) < kThreshold
                          : bit(c) >= 0 && f.released.test(static_cast<size_t>(bit(c))))
                return true;
    return false;
}

} // namespace eng
