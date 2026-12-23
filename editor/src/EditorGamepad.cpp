#include "EditorGamepad.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <string>

#include <engine/assets/AssetManager.hpp>

#if __has_include(<GLFW/glfw3.h>)
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#define EDITOR_HAS_GLFW 1
#endif

namespace {

constexpr float kDead = 0.2f;

void strongest(Vector2& into, Vector2 raw) {
    const float l = EditorGamepad::len(raw);
    if (l <= kDead) return;
    const float k = std::fmin(1.0f, (l - kDead) / (1.0f - kDead)) / l;
    if (const Vector2 v{raw.x * k, raw.y * k}; EditorGamepad::len(v) > EditorGamepad::len(into)) into = v;
}

#ifdef EDITOR_HAS_GLFW
/// The raw button a pad's Share is on ("misc1:bN" in its line of SDL's layouts), -1 if none (XInput has none).
int findShare(int pad) {
    static const std::string db = [] {
        std::ifstream in(eng::engineContentDir() / "input" / "gamecontrollerdb.txt");
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }();
#if defined(_WIN32)
    constexpr const char* kPlatform = "platform:Windows";
#elif defined(__APPLE__)
    constexpr const char* kPlatform = "platform:Mac OS X";
#else
    constexpr const char* kPlatform = "platform:Linux";
#endif
    const char* guid = glfwGetJoystickGUID(pad);
    if (!guid) return -1;
    for (size_t at = db.find(guid); at != std::string::npos; at = db.find(guid, at + 1)) {
        if (at != 0 && db[at - 1] != '\n') continue;
        const std::string line = db.substr(at, db.find('\n', at) - at);
        if (line.find(kPlatform) == std::string::npos) continue;
        const size_t m = line.find(",misc1:b");
        return m == std::string::npos ? -1 : std::stoi(line.substr(m + 8));
    }
    return -1;
}
#endif

} // namespace

void EditorGamepad::update(int only) {
    const std::bitset<32> was = down_;
    down_.reset();
    ls_ = rs_ = {};
    bool any = false;
    for (int g = 0; g < 4; ++g) {
        if (only >= 0 && g != only) continue;
        if (!IsGamepadAvailable(g)) {
            shareButton_[g] = -2; // look again when something's plugged in there
            continue;
        }
        any = true;
        for (int b = 1; b < 18; ++b)
            if (b != LT && b != RT && IsGamepadButtonDown(g, b)) down_.set(static_cast<size_t>(b));
        const auto trigger = [&](int axis, int bit) { // triggers rest at -1
            const float v = (GetGamepadAxisMovement(g, axis) + 1.0f) * 0.5f;
            if (v > 0.6f || (was[static_cast<size_t>(bit)] && v > 0.4f)) down_.set(static_cast<size_t>(bit));
        };
        trigger(GAMEPAD_AXIS_LEFT_TRIGGER, LT), trigger(GAMEPAD_AXIS_RIGHT_TRIGGER, RT);
        strongest(ls_, {GetGamepadAxisMovement(g, GAMEPAD_AXIS_LEFT_X), GetGamepadAxisMovement(g, GAMEPAD_AXIS_LEFT_Y)});
        strongest(rs_, {GetGamepadAxisMovement(g, GAMEPAD_AXIS_RIGHT_X), GetGamepadAxisMovement(g, GAMEPAD_AXIS_RIGHT_Y)});
#ifdef EDITOR_HAS_GLFW
        if (shareButton_[g] == -2) {
            shareButton_[g] = findShare(g);
            TraceLog(LOG_INFO, "EDITOR: gamepad %d Share %s", g + 1, shareButton_[g] >= 0 ? "found" : "not readable (Back + Start instead)");
        }
        int count = 0;
        const unsigned char* raw = glfwGetJoystickButtons(g, &count);
        if (raw && shareButton_[g] >= 0 && shareButton_[g] < count && raw[shareButton_[g]] == GLFW_PRESS) down_.set(SHARE);
#endif
    }
    pressed_ = down_ & ~was;
    if (!any) return void(active_ = false);
    if (down_.any() || len(ls_) > 0 || len(rs_) > 0) active_ = true;
    const Vector2 m = GetMouseDelta();
    if (std::abs(m.x) + std::abs(m.y) > 2.0f || IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) active_ = false;
}

float EditorGamepad::shoulderTurn(float dt) {
    const int dir = down(GAMEPAD_BUTTON_RIGHT_TRIGGER_1) - down(GAMEPAD_BUTTON_LEFT_TRIGGER_1);
    turnHeld_ = dir ? turnHeld_ + dt : 0.0f;
    return static_cast<float>(dir) * (90.0f + 180.0f * std::min(turnHeld_, 1.0f)) * dt;
}
