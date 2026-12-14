#pragma once
#include <algorithm>
#include <unordered_map>
#include <utility>
#include <vector>

#include <entt/core/hashed_string.hpp>
#include <raylib.h>

namespace eng {

/// Compile-time hashed action name: `using namespace entt::literals; input.pressed("jump"_hs)`.
using Action = entt::id_type;

/// Action-mapped input. Gameplay queries actions, never raw keys, so rebinding is data.
/// Blocked while the UI has focus (set by Application each frame).
class Input {
public:
    void bind(Action action, KeyboardKey key) { bindings_[action].push_back({key, false}); }
    void bind(Action action, MouseButton button) { bindings_[action].push_back({button, true}); }
    void unbind(Action action) { bindings_.erase(action); }

    [[nodiscard]] bool down(Action a) const noexcept { return query(a, IsKeyDown, IsMouseButtonDown); }
    [[nodiscard]] bool pressed(Action a) const noexcept { return query(a, IsKeyPressed, IsMouseButtonPressed); }
    [[nodiscard]] bool released(Action a) const noexcept { return query(a, IsKeyReleased, IsMouseButtonReleased); }

    void setBlocked(bool blocked) noexcept { blocked_ = blocked; }

    /// Once per frame (Application): remembers every action pressed or released this frame until
    /// the next fixed step takes it, so code that runs at the fixed rate never misses a tap.
    void update() {
        if (blocked_) return;
        for (const auto& [action, list] : bindings_) {
            if (query(action, IsKeyPressed, IsMouseButtonPressed)) latchedPressed_.push_back(action);
            if (query(action, IsKeyReleased, IsMouseButtonReleased)) latchedReleased_.push_back(action);
        }
    }
    /// Start of a fixed step: what was pressed/released since the last one.
    void beginStep() {
        stepPressed_ = std::exchange(latchedPressed_, {});
        stepReleased_ = std::exchange(latchedReleased_, {});
    }
    [[nodiscard]] bool pressedThisStep(Action a) const noexcept { return !blocked_ && std::ranges::find(stepPressed_, a) != stepPressed_.end(); }
    [[nodiscard]] bool releasedThisStep(Action a) const noexcept { return !blocked_ && std::ranges::find(stepReleased_, a) != stepReleased_.end(); }

    /// Mouse movement is gathered every frame (Application) and taken by whoever runs at the
    /// fixed rate (scripts), so none is lost or counted twice when frames and steps don't line up.
    void addMouseDelta(Vector2 d) noexcept { mouse_.x += d.x, mouse_.y += d.y; }
    [[nodiscard]] Vector2 takeMouseDelta() noexcept { return std::exchange(mouse_, Vector2{}); }
    [[nodiscard]] bool blocked() const noexcept { return blocked_; }

private:
    struct Binding {
        int code;
        bool mouse;
    };

    [[nodiscard]] bool query(Action a, bool (*key)(int), bool (*mouse)(int)) const noexcept {
        if (blocked_) return false;
        const auto it = bindings_.find(a);
        if (it == bindings_.end()) return false;
        for (const Binding& b : it->second)
            if (b.mouse ? mouse(b.code) : key(b.code)) return true;
        return false;
    }

    std::unordered_map<Action, std::vector<Binding>> bindings_;
    bool blocked_ = false;
    Vector2 mouse_{};
    std::vector<Action> latchedPressed_, latchedReleased_, stepPressed_, stepReleased_;
};

} // namespace eng
