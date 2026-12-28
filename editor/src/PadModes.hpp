#pragma once

#include <functional>
#include <string>
#include <vector>

#include <entt/entity/registry.hpp>
#include <imgui.h>
#include <raylib.h>

#include "EditorGamepad.hpp"

namespace eng {
class Scene;
}

namespace editor {

/// Controller edit modes (R3: the wheel), for the solo pad and each co-op member alike. Every mode keeps the home
/// row: sticks fly / look, LB / RB down / up, D-pad left / right undo / redo, L3 fast, R3 the wheel, Start play,
/// Back frame the selection. What the face buttons and triggers do is the mode's:
///
///   Build    (the editor's own: select, move, duplicate, delete, the place menu)
///   Precise  the left stick nudges the selection a grid step at a time along the level axis nearest the view (RT held:
///            fly instead), D-pad up / down raise / lower it, LT / RT taps turn it by the snap angle, A cycles the step,
///            X duplicates it a step over, Y switches the stick to scaling, B tap back to Build (held: delete)
///   Paint    A paints the aimed part (held: sweep over several) with the current material and tint, Y takes them off
///            what's aimed at, X cycles the tint, LT / RT the material, D-pad up / down part / whole thing, B held
///            resets what's aimed at to the default material, B tap back to Build
///   Light    A selects a light or places one at the aim, RT / LT held brighter / dimmer (none selected: the time of
///            day), X cycles its colour, D-pad up / down its range, B tap deselects (none: back to Build), held deletes
///   Terrain, Shape  (to come)
enum class PadMode : uint8_t { Build, Precise, Paint, Light, Terrain, Shape };
inline constexpr int kPadModeCount = 6;
[[nodiscard]] const char* padModeName(PadMode m) noexcept;

/// B held: counts `held` up while `down` (drawing a filling ring at `at`), true once it's full (kHoldDelete); then
/// nothing until let go (held < 0). A quick tap shows nothing.
inline constexpr float kHoldDelete = 0.6f;
bool holdRing(float& held, bool down, float dt, ImDrawList& dl, ImVec2 at, ImU32 color);

/// A copy of `e` and its subtree, under the same parent, at the same pose. Not committed.
entt::entity duplicateEntity(eng::Scene& scene, entt::entity e);

/// What a pad's mode works on: the editor (solo) or one co-op member.
struct PadTarget {
    eng::Scene& scene;
    const Camera3D& view;
    ImVec2 viewSize;      // the view, for aiming through its middle
    ImDrawList& draw;     // its overlay (the hold ring)
    ImVec2 crosshair;     // on screen
    ImU32 color;          // theirs
    entt::entity selected = entt::null;                                   // in / out
    std::function<entt::entity(bool whole)> aimed{};                        // under the crosshair: the part, or its whole thing
    std::function<bool(entt::entity)> free{};                               // nobody else is holding it (co-op)
    std::function<void(entt::entity, const std::string& before, const std::string& label)> edited{}; // one undo step: before as
                                                                          // CoopHistory::capture ("": created); entity null: the world
    std::function<void(entt::entity)> remove{};                             // delete it (one undo step)
    std::function<void(const std::string&)> say{};
};

class PadModes {
public:
    [[nodiscard]] PadMode mode() const noexcept { return mode_; }
    void setMode(PadMode m, PadTarget* t = nullptr);
    [[nodiscard]] bool wheelOpen() const noexcept { return wheel_; }
    /// R3 opens the wheel; the right stick points at a mode, A or R3 picks it, B closes it. True while it's open (it has
    /// the right stick and the buttons): draw over the view at `center`.
    bool wheel(EditorGamepad& in, PadTarget& t, ImVec2 center);
    /// The mode's buttons, any mode but Build (the caller's own). True: they were its this frame.
    bool update(EditorGamepad& in, PadTarget& t, float dt);
    /// Precise with a selection, RT not held: the left stick is the mode's (nudging), the camera mustn't fly with it.
    [[nodiscard]] bool holdsLeftStick(bool hasSelection) const noexcept;
    [[nodiscard]] bool holdsDpadUpDown() const noexcept { return mode_ != PadMode::Build; } // not fly speed / views
    /// The mode's name over the view (top middle), with its key hints.
    void drawChip(ImDrawList& dl, ImVec2 topMiddle, ImU32 color) const;

private:
    void flush(PadTarget& t);           // a gesture (nudging, brightening) ends: one undo step
    void begin(PadTarget& t, entt::entity e, const char* label); // before it changes
    void precise(EditorGamepad& in, PadTarget& t, float dt);
    void paint(EditorGamepad& in, PadTarget& t, float dt);
    void light(EditorGamepad& in, PadTarget& t, float dt);
    const std::vector<std::string>& materials(const eng::Scene& scene);

    PadMode mode_ = PadMode::Build;
    bool wheel_ = false;
    int hover_ = 0;
    // a gesture in progress: what changed, as it was
    entt::entity gesture_ = entt::null;
    std::string gestureBefore_, gestureLabel_;
    bool gestureOn_ = false;
    // Precise
    int step_ = 2;          // kSteps index (25 cm)
    bool scaling_ = false;
    float repeat_ = 0.0f;   // stick held: the next nudge in
    float rtHeld_ = -1.0f, ltHeld_ = -1.0f;
    Vector3 lastStep_{1, 0, 0};
    // Paint
    int material_ = 0, tint_ = 0;
    bool whole_ = false;
    entt::entity painted_ = entt::null; // the last one a sweep painted
    std::vector<std::string> materials_;
    bool listed_ = false;
    float bHeld_ = 0.0f;
    // Light
    int colour_ = 1;
};

} // namespace editor
