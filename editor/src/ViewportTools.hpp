#pragma once
#include <functional>
#include <optional>
#include <span>

#include <entt/entity/registry.hpp>
#include <raylib.h>

#include <engine/scene/WorldPartition.hpp>

#include "Selection.hpp"

namespace eng {
class Scene;
}

/// What the main viewport and the prefab editor's viewport share: picking, the transform gizmo
/// and helper drawing for things without a mesh.
namespace viewport {

inline constexpr Vector3 kHelperSize{0.4f, 0.4f, 0.4f}; // pickable box for entities without a mesh

struct GizmoSettings {
    int op = 0;          // ImGuizmo::OPERATION (an int keeps ImGuizmo out of headers)
    bool world = false;  // world or local axes
    bool snap = false;   // Ctrl flips it
    float snapMove = 0.5f, snapRotate = 15.0f, snapScale = 0.1f;
};

[[nodiscard]] bool ctrlDown();
[[nodiscard]] bool shiftDown();
/// Inverse of MatrixToFloatV.
[[nodiscard]] Matrix fromFloatV(const float* v);

/// The entity under a point of a w x h viewport, or entt::null.
[[nodiscard]] entt::entity pick(const eng::Scene& scene, const Camera3D& cam, Vector2 local, int w, int h);
/// What a click on `hit` selects, as Unreal selects the actor rather than its parts: the top of its attachment tree,
/// then one level further down with each click while what's selected is on the way to `hit` (so a prefab's
/// parts aren't moved by accident, yet stay a few clicks away). The Hierarchy still selects anything directly.
[[nodiscard]] entt::entity clickTarget(const entt::registry& reg, entt::entity hit, entt::entity selected);

/// Where a ray first meets a mesh (skipping `skip`'s whole subtree) or any ground (terrain): the point,
/// the surface's normal and the entity hit (null for ground).
struct SurfaceHit {
    Vector3 point, normal;
    entt::entity entity = entt::null;
    float distance = 0.0f;
};
[[nodiscard]] std::optional<SurfaceHit> raycastSurface(const eng::Scene& scene, Ray ray, entt::entity skip = entt::null, float maxDistance = 10000.0f);
/// Draws the gizmo on the selection's primary over the viewport rect and moves the whole selection
/// with it (each selected tree once, about the primary; written back relative to parents). `onStart`
/// runs as a drag begins, before anything moves: Alt+drag duplicates there (the selection becomes
/// the copies, which the drag then moves). `id` keeps several viewports' gizmos apart.
void gizmo(eng::Scene& scene, Selection& selection, const Camera3D& cam, Vector2 origin, Vector2 size, const GizmoSettings& s,
           const void* id, const std::function<void()>& onStart = {});

/// Mouse selection in a viewport: click picks (Ctrl+click toggles, Shift+click adds, empty space
/// clears), dragging from anywhere but the gizmo draws a box that selects what's inside it (Shift
/// or Ctrl add to the selection). Alt+drag is the camera's, and never starts either.
class Picker {
public:
    /// After the viewport's image and gizmo are drawn. `hovered`: the image is under the mouse and
    /// no overlay is. Returns true while a box is being dragged (the camera should leave the mouse alone).
    bool update(const eng::Scene& scene, Selection& selection, const Camera3D& cam, Vector2 origin, Vector2 size, bool hovered);
    /// What this frame's update picked: something (a click on an object, or a box around some), or
    /// nothing (a click on empty space or the sky). None when there was no pick this frame.
    enum class Picked { None, Something, Nothing };
    [[nodiscard]] Picked picked() const noexcept { return picked_; }

private:
    Picked picked_ = Picked::None;
    bool down_ = false, boxing_ = false, additive_ = false;
    Vector2 start_{};
};

/// World bounding box of an entity's meshes (its helper box without any), in world space.
[[nodiscard]] BoundingBox worldBounds(const eng::Scene& scene, entt::entity e);
/// End: moves each selected tree straight down until it rests on the first surface (a mesh) under
/// its centre. Things with nothing under them stay. Returns how many moved.
int dropToSurface(eng::Scene& scene, const Selection& selection);
/// Boxes for mesh-less entities, camera facing lines, camera arms, attachment lines and a box
/// around everything selected (the primary brightest; dimmer ones for what's attached under it). Call inside BeginMode3D.
/// What drawHelpers draws (the viewport's Show menu, editor part).
struct OverlayFlags {
    bool helpers = true;    // boxes for entities with no mesh (cameras, spawn points, empties)
    bool cameraArms = true; // where an arm holds its camera
    bool selection = true;  // boxes around the selection, lines to parents
    bool bounds = false;    // every mesh's bounding box
};
void drawHelpers(const eng::Scene& scene, const Selection& selection, const OverlayFlags& flags = {});

/// The world partition's cells around `eye`, on the ground; `unloaded` ones (during Play) crossed out in red.
void drawPartition(const eng::Scene& scene, Vector3 eye, std::span<const eng::WorldPartition::Cell> unloaded);

/// Wire box around an entity's meshes, following its rotation and scale (its helper box if it has none).
void drawSelectionBox(const eng::Scene& scene, entt::entity e, Color color);

} // namespace viewport
