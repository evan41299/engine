#include "engine/core/InputMap.hpp"

#include <algorithm>
#include <utility>

#include <raylib.h>

namespace eng {

namespace {

using Kind = Control::Kind;

constexpr Control key(int k) { return {Kind::Key, static_cast<uint16_t>(k)}; }
constexpr Control mouse(int b) { return {Kind::Mouse, static_cast<uint16_t>(b)}; }
constexpr Control pad(int b) { return {Kind::PadButton, static_cast<uint16_t>(b)}; }
constexpr Control axis(int a, bool positive) { return {positive ? Kind::PadAxisPos : Kind::PadAxisNeg, static_cast<uint16_t>(a)}; }

/// Named controls beyond the generated ones (a-z, 0-9, f1-f12, kp0-kp9). First name wins when
/// formatting, so aliases go after the preferred spelling.
constexpr std::pair<std::string_view, Control> kNamed[] = {
    {"space", key(KEY_SPACE)}, {"enter", key(KEY_ENTER)}, {"escape", key(KEY_ESCAPE)}, {"tab", key(KEY_TAB)},
    {"backspace", key(KEY_BACKSPACE)}, {"delete", key(KEY_DELETE)}, {"insert", key(KEY_INSERT)},
    {"home", key(KEY_HOME)}, {"end", key(KEY_END)}, {"pageup", key(KEY_PAGE_UP)}, {"pagedown", key(KEY_PAGE_DOWN)},
    {"up", key(KEY_UP)}, {"down", key(KEY_DOWN)}, {"left", key(KEY_LEFT)}, {"right", key(KEY_RIGHT)},
    {"shift", key(KEY_LEFT_SHIFT)}, {"ctrl", key(KEY_LEFT_CONTROL)}, {"alt", key(KEY_LEFT_ALT)},
    {"rshift", key(KEY_RIGHT_SHIFT)}, {"rctrl", key(KEY_RIGHT_CONTROL)}, {"ralt", key(KEY_RIGHT_ALT)},
    {"capslock", key(KEY_CAPS_LOCK)}, {"minus", key(KEY_MINUS)}, {"equal", key(KEY_EQUAL)}, {"comma", key(KEY_COMMA)},
    {"period", key(KEY_PERIOD)}, {"slash", key(KEY_SLASH)}, {"semicolon", key(KEY_SEMICOLON)},
    {"apostrophe", key(KEY_APOSTROPHE)}, {"leftbracket", key(KEY_LEFT_BRACKET)}, {"rightbracket", key(KEY_RIGHT_BRACKET)},
    {"backslash", key(KEY_BACKSLASH)}, {"grave", key(KEY_GRAVE)}, {"kpenter", key(KEY_KP_ENTER)},
    {"mouse1", mouse(MOUSE_BUTTON_LEFT)}, {"mouse2", mouse(MOUSE_BUTTON_RIGHT)}, {"mouse3", mouse(MOUSE_BUTTON_MIDDLE)},
    {"mouse4", mouse(MOUSE_BUTTON_SIDE)}, {"mouse5", mouse(MOUSE_BUTTON_EXTRA)},
    // Gamepad 0, Xbox names (A = bottom face button on every pad).
    {"pad_a", pad(GAMEPAD_BUTTON_RIGHT_FACE_DOWN)}, {"pad_b", pad(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT)},
    {"pad_x", pad(GAMEPAD_BUTTON_RIGHT_FACE_LEFT)}, {"pad_y", pad(GAMEPAD_BUTTON_RIGHT_FACE_UP)},
    {"pad_up", pad(GAMEPAD_BUTTON_LEFT_FACE_UP)}, {"pad_down", pad(GAMEPAD_BUTTON_LEFT_FACE_DOWN)},
    {"pad_left", pad(GAMEPAD_BUTTON_LEFT_FACE_LEFT)}, {"pad_right", pad(GAMEPAD_BUTTON_LEFT_FACE_RIGHT)},
    {"pad_lb", pad(GAMEPAD_BUTTON_LEFT_TRIGGER_1)}, {"pad_rb", pad(GAMEPAD_BUTTON_RIGHT_TRIGGER_1)},
    {"pad_back", pad(GAMEPAD_BUTTON_MIDDLE_LEFT)}, {"pad_guide", pad(GAMEPAD_BUTTON_MIDDLE)}, {"pad_start", pad(GAMEPAD_BUTTON_MIDDLE_RIGHT)},
    {"pad_ls", pad(GAMEPAD_BUTTON_LEFT_THUMB)}, {"pad_rs", pad(GAMEPAD_BUTTON_RIGHT_THUMB)},
    {"pad_lx-", axis(GAMEPAD_AXIS_LEFT_X, false)}, {"pad_lx+", axis(GAMEPAD_AXIS_LEFT_X, true)},
    {"pad_ly-", axis(GAMEPAD_AXIS_LEFT_Y, false)}, {"pad_ly+", axis(GAMEPAD_AXIS_LEFT_Y, true)}, // + is down, like the screen
    {"pad_rx-", axis(GAMEPAD_AXIS_RIGHT_X, false)}, {"pad_rx+", axis(GAMEPAD_AXIS_RIGHT_X, true)},
    {"pad_ry-", axis(GAMEPAD_AXIS_RIGHT_Y, false)}, {"pad_ry+", axis(GAMEPAD_AXIS_RIGHT_Y, true)},
    {"pad_lt", axis(GAMEPAD_AXIS_LEFT_TRIGGER, true)}, {"pad_rt", axis(GAMEPAD_AXIS_RIGHT_TRIGGER, true)}, // analog, 0..1
    // Aliases
    {"return", key(KEY_ENTER)}, {"esc", key(KEY_ESCAPE)}, {"control", key(KEY_LEFT_CONTROL)}, {"lshift", key(KEY_LEFT_SHIFT)},
    {"lctrl", key(KEY_LEFT_CONTROL)}, {"lalt", key(KEY_LEFT_ALT)}, {"del", key(KEY_DELETE)},
};

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return out;
}

/// "f7" -> 7 (1..max), else 0.
int numbered(std::string_view s, std::string_view prefix, int max) {
    if (!s.starts_with(prefix) || s.size() == prefix.size() || s.size() > prefix.size() + 2) return 0;
    int n = 0;
    for (const char c : s.substr(prefix.size())) {
        if (c < '0' || c > '9') return 0;
        n = n * 10 + (c - '0');
    }
    return n <= max ? n : 0;
}

} // namespace

std::string actionName(std::string_view name) { return lower(name); }

std::optional<Control> parseControl(std::string_view raw) {
    const std::string n = lower(raw);
    if (n.size() == 1 && n[0] >= 'a' && n[0] <= 'z') return key(KEY_A + (n[0] - 'a'));
    if (n.size() == 1 && n[0] >= '0' && n[0] <= '9') return key(KEY_ZERO + (n[0] - '0'));
    if (const int f = numbered(n, "f", 12)) return key(KEY_F1 + f - 1);
    if (n.size() == 3 && n.starts_with("kp") && n[2] >= '0' && n[2] <= '9') return key(KEY_KP_0 + (n[2] - '0'));
    for (const auto& [name, c] : kNamed)
        if (n == name) return c;
    return std::nullopt;
}

std::string controlName(Control c) {
    if (c.kind == Kind::Key) {
        if (c.code >= KEY_A && c.code <= KEY_Z) return std::string(1, static_cast<char>('a' + c.code - KEY_A));
        if (c.code >= KEY_ZERO && c.code <= KEY_NINE) return std::string(1, static_cast<char>('0' + c.code - KEY_ZERO));
        if (c.code >= KEY_F1 && c.code <= KEY_F12) return "f" + std::to_string(c.code - KEY_F1 + 1);
        if (c.code >= KEY_KP_0 && c.code <= KEY_KP_9) return "kp" + std::to_string(c.code - KEY_KP_0);
    }
    for (const auto& [name, named] : kNamed)
        if (named == c) return std::string(name);
    return "key" + std::to_string(c.code); // unnamed key: still saved, still works
}

std::span<const std::string_view> controlNames() {
    static const auto names = [] {
        std::vector<std::string_view> out;
        static std::vector<std::string> generated; // owns the a-z / 0-9 / f1-f12 spellings
        for (char c = 'a'; c <= 'z'; ++c) generated.emplace_back(1, c);
        for (char c = '0'; c <= '9'; ++c) generated.emplace_back(1, c);
        for (int f = 1; f <= 12; ++f) generated.push_back("f" + std::to_string(f));
        for (const auto& g : generated) out.push_back(g);
        for (const auto& [name, c] : kNamed)
            if (controlName(c) == name) out.push_back(name); // preferred spellings only
        return out;
    }();
    return names;
}

InputAction* InputMap::find(std::string_view name) {
    const std::string n = lower(name);
    const auto it = std::ranges::find(actions, n, &InputAction::name);
    return it == actions.end() ? nullptr : &*it;
}

const InputAction* InputMap::find(std::string_view name) const { return const_cast<InputMap*>(this)->find(name); }

bool InputMap::bind(std::string_view action, Control c) {
    InputAction* a = find(action);
    if (!a) { // kept sorted: the order project.json (a JSON object) gives back, so nothing reorders on reload
        std::string name = lower(action);
        const auto at = std::ranges::lower_bound(actions, name, {}, &InputAction::name);
        a = &*actions.insert(at, InputAction{std::move(name), {}});
    }
    if (std::ranges::contains(a->controls, c)) return false;
    a->controls.push_back(c);
    return true;
}

} // namespace eng
