#pragma once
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
};

} // namespace eng
