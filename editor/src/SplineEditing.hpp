#pragma once
#include <entt/entity/registry.hpp>
#include <raylib.h>

#include "Selection.hpp"

namespace eng {
class Scene;
}

/// Splines in the viewport (Selection mode), as in Unreal: select an entity with a Spline and its curve and points
/// show; click a point to select it and move it with the gizmo (which then moves the point, not the entity),
/// Ctrl+click anywhere to add a point there (after the selected one, else at the end), Delete removes the selected
/// point, Esc goes back to moving the entity.
class SplineEditing {
public:
    /// Before the editor's picking and gizmo. True when it used the mouse this frame (the picker should leave it).
    bool frame(eng::Scene& scene, Selection& selection, const Camera3D& cam, Vector2 origin, Vector2 size, bool hovered, bool keys, bool snap,
               float snapStep);
    /// A point is selected: its gizmo replaces the entity's, and Delete / Esc are the spline's.
    [[nodiscard]] bool pointSelected() const noexcept { return point_ >= 0; }
    /// Delete / Esc while a point is selected (true: handled, the editor's own keys should skip them).
    bool keys(eng::Scene& scene);
    /// The selected entity's curve and points (inside BeginMode3D).
    void draw(const eng::Scene& scene, const Selection& selection, const Camera3D& cam) const;

private:
    entt::entity entity_ = entt::null;
    int point_ = -1;
};
