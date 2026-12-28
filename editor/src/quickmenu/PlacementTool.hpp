#pragma once
#include <functional>
#include <optional>
#include <string>

#include <entt/entity/entity.hpp>
#include <imgui.h>
#include <raylib.h>

namespace eng {
class Scene;
}

/// Placing something in the level by pointing (the quick menu's shapes and prefabs): the real thing
/// follows the mouse, sitting on whatever is under it, until you click.
///
///     left click / Enter    put it down (one undo step; it's selected)
///     Shift + left click    put it down and keep placing another
///     right click / Esc     cancel
///     wheel                 turn it (the snap angle)      Shift+wheel  size      Alt+wheel  raise
///     N                     line it up with the surface it's on (else it stays upright)
namespace quickmenu {

struct PlacementRequest {
    std::string asset;            // builtin:wedge, prefabs/Tree.prefab.json, models/rock.glb
    Vector3 scale{1.0f, 1.0f, 1.0f};
    std::string label;            // what the hint line calls it
};

struct PlacementInput {
    Ray ray{};                    // from the camera through the mouse
    bool hovered = false;         // the mouse is over the viewport image
    bool click = false, enter = false, cancel = false; // left click, Enter, right click or Esc (this frame)
    bool shift = false, alt = false;
    float wheel = 0.0f;
    float turn = 0.0f; // degrees to turn by now (held shoulder buttons: smooth, not by the snap angle)
    bool toggleAlign = false;     // N pressed
    bool snap = false;
    float snapMove = 0.5f, snapRotate = 15.0f, snapScale = 0.1f;
    bool air = false; // held (a pad's A): off the surface, it keeps its distance from the camera and follows the ray (no
                      // snap): moved about in the air. A click while it's on puts it down there.
};

/// A pad's A while placing: a tap puts it down (on release); held past kAirHold it lifts into the air (PlacementInput::
/// air) and stays there when let go, following the aim, until a tap puts it down where it is (held again: back onto
/// the surface). Sets in.click / in.air. Start a fresh one with each thing placed.
inline constexpr float kAirHold = 0.3f;
struct PadPlaceA {
    float held = -1.0f; // A down this long (< 0: up)
    bool air = false;   // carried in the air (latched)
    void update(bool pressed, bool down, float dt, PlacementInput& in) {
        if (pressed) held = 0.0f;
        if (held >= 0.0f) {
            const bool wasLong = held >= kAirHold;
            held = down ? held + dt : held;
            if (down && !wasLong && held >= kAirHold) air = !air; // a hold toggles: into the air, or back to the surface
            if (!down) {
                if (!wasLong) in.click = true; // a tap: put it down (in the air if it's there)
                held = -1.0f;
            }
        }
        in.air = air;
    }
};

class PlacementTool {
public:
    enum class Result { Active, Placed, Cancelled, Idle };
    /// Makes the entity being placed from an asset (its root): the editor's spawner.
    using Spawner = std::function<entt::entity(eng::Scene&, const PlacementRequest&)>;

    explicit PlacementTool(Spawner spawner) : spawner_(std::move(spawner)) {}

    /// Starts placing (replacing anything being placed). False if the asset can't be made.
    bool begin(eng::Scene& scene, PlacementRequest request);
    /// Moves something already in the level the same way (a gamepad's A on it). Cancel puts it back.
    bool adopt(eng::Scene& scene, entt::entity e, std::string label);
    /// Removes what's being placed (Esc, Play, a scene change); something adopted goes back where it was.
    void cancel(eng::Scene& scene);
    [[nodiscard]] bool adopted() const noexcept { return restore_.has_value(); }
    [[nodiscard]] bool active() const noexcept { return ghost_ != entt::null; }
    [[nodiscard]] entt::entity target() const noexcept { return ghost_; } // what's being placed or moved
    [[nodiscard]] const PlacementRequest& request() const noexcept { return request_; }

    /// A frame: moves it under the mouse; confirms or cancels on the input. Placed: it stays in the
    /// scene (`placed()`); the caller records the undo step, selects it and, when `again()` (Shift-click),
    /// begins the next with the same request (turned and sized the same).
    Result update(eng::Scene& scene, const PlacementInput& in);
    [[nodiscard]] entt::entity placed() const noexcept { return placed_; }
    [[nodiscard]] bool again() const noexcept { return again_; }
    /// The last surface point it sat on.
    [[nodiscard]] std::optional<Vector3> surface() const noexcept { return surface_; }

    /// Its outline (in the 3D overlay pass) and the hint line (ImGui, over the viewport).
    void drawWorld(const eng::Scene& scene, Color color = {255, 200, 70, 255}) const;
    void drawHint(ImDrawList& dl, ImVec2 viewportMin, ImVec2 viewportSize, bool gamepad = false) const; // gamepad: its buttons in the hint

private:
    Spawner spawner_;
    PlacementRequest request_;
    entt::entity ghost_ = entt::null, placed_ = entt::null;
    float yaw_ = 0.0f, scale_ = 1.0f, raise_ = 0.0f;
    Quaternion base_{0, 0, 0, 1}; // the spawned ghost's own rotation
    bool align_ = false, again_ = false;
    std::optional<Vector3> surface_;
    bool air_ = false;
    float airDistance_ = 0.0f; // in the air: how far along the aim it's carried, and its offset from the aim line
    Vector3 airOffset_{};
    std::optional<std::pair<Vector3, Quaternion>> restore_; // adopted: where it was (position, rotation; scale is request_.scale)
    Vector3 normal_{0, 1, 0};
};

} // namespace quickmenu
