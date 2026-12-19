#pragma once
// Debug drawing in the world, for seeing what the game is doing: lines, arrows, spheres, boxes,
// points and labels, from C++ (scene.debug()) and Swag scripts (the `debug` device). Shown by the
// debug overlay (Shift+F2 during Play) and always in the editor while not playing.
//
// Builds without dev tools (CMake ENGINE_DEV_TOOLS=OFF: the release preset) keep none of it:
// every call is an empty inline function, nothing is stored or drawn, and scripts' `debug` calls
// still run (doing nothing), so the same game code ships unchanged.
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <raylib.h>
#include <raymath.h>

#ifndef ENG_DEV_TOOLS
#define ENG_DEV_TOOLS 1
#endif

namespace eng {

/// How a debug shape looks and how long it stays (DebugDraw::Style).
struct DebugStyle {
    Color color = {80, 255, 120, 255};
    /// Seconds of game time it stays; 0: until the next game tick (draw it every tick to keep it).
    float duration = 0.0f;
    bool onTop = false;            // drawn over everything (else geometry in front hides it)
    std::string_view channel = {}; // a name to show or hide it by in the editor's Show menu ("ai", "physics")
};

class DebugDraw {
public:
    using Style = DebugStyle;

    static constexpr bool kEnabled = ENG_DEV_TOOLS != 0; // false: every call below does nothing

#if ENG_DEV_TOOLS
    void line(Vector3 a, Vector3 b, const Style& s = {}) { add(Kind::Line, a, b, 0, s); }
    void arrow(Vector3 from, Vector3 to, const Style& s = {}) { add(Kind::Arrow, from, to, 0, s); }
    void sphere(Vector3 center, float radius, const Style& s = {}) { add(Kind::Sphere, center, {}, radius, s); }
    /// A box with these half sizes, turned by `rotation`.
    void box(Vector3 center, Vector3 half, Quaternion rotation, const Style& s = {}) { add(Kind::Box, center, half, 0, s, {}, rotation); }
    void box(Vector3 center, Vector3 half, const Style& s = {}) { box(center, half, QuaternionIdentity(), s); }
    void point(Vector3 at, const Style& s = {}) { add(Kind::Point, at, {}, 0, s); }
    /// A label at a point in the world, facing the camera, always on top.
    void text(Vector3 at, std::string_view text, const Style& s = {}) { add(Kind::Text, at, {}, 0, s, text); }

    /// A game tick starts: shapes that last one tick go, timed ones age by `dt`.
    void beginStep(float dt);
    void clear() noexcept { shapes_.clear(); }
    [[nodiscard]] size_t size() const noexcept { return shapes_.size(); }
    /// Every channel a shape has used (for the Show menu); "" (no channel) isn't listed.
    [[nodiscard]] std::span<const std::string> channels() const noexcept { return channels_; }

    /// Draws the shapes (inside BeginMode3D), skipping hidden channels: first those geometry can
    /// hide (the scene's depth must be bound), then those on top.
    void draw(std::span<const std::string> hiddenChannels) const;
    /// The labels, in 2D over a w x h image seen through `camera` (after EndMode3D).
    void drawText(const Camera3D& camera, int w, int h, std::span<const std::string> hiddenChannels) const;
#else
    void line(Vector3, Vector3, const Style& = {}) {}
    void arrow(Vector3, Vector3, const Style& = {}) {}
    void sphere(Vector3, float, const Style& = {}) {}
    void box(Vector3, Vector3, Quaternion, const Style& = {}) {}
    void box(Vector3, Vector3, const Style& = {}) {}
    void point(Vector3, const Style& = {}) {}
    void text(Vector3, std::string_view, const Style& = {}) {}
    void beginStep(float) {}
    void clear() noexcept {}
    [[nodiscard]] size_t size() const noexcept { return 0; }
    [[nodiscard]] std::span<const std::string> channels() const noexcept { return {}; }
    void draw(std::span<const std::string>) const {}
    void drawText(const Camera3D&, int, int, std::span<const std::string>) const {}
#endif

private:
#if ENG_DEV_TOOLS
    enum class Kind : uint8_t { Line, Arrow, Sphere, Box, Point, Text };
    struct Shape {
        Kind kind;
        bool onTop;
        uint16_t channel; // index into channels_ + 1; 0 = none
        Color color;
        float life;       // seconds left; <= 0: this tick only
        Vector3 a, b;     // points; centre + half size (Box)
        float radius;
        Quaternion rotation;
        std::string text;
    };
    void add(Kind kind, Vector3 a, Vector3 b, float radius, const Style& s, std::string_view text = {}, Quaternion rot = {0, 0, 0, 1});
    [[nodiscard]] bool hidden(const Shape& s, std::span<const std::string> hiddenChannels) const;
    static constexpr size_t kMaxShapes = 65536; // a runaway loop can't eat memory: the oldest go first
    std::vector<Shape> shapes_;
    std::vector<std::string> channels_;
#endif
};

class Scene;
/// Colliders as physics builds them (scaled like Scene's bodies): green moving, blue static,
/// yellow triggers. Inside BeginMode3D. (The editor's Show > Collision and the debug overlay.)
void drawCollision(const Scene& scene);

} // namespace eng
