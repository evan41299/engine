#pragma once
#include <entt/entity/registry.hpp>
#include <raylib.h>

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
/// Draws the gizmo for `selected` over the viewport rect and applies drags (world space, written
/// back relative to the parent). `id` keeps several viewports' gizmos apart.
void gizmo(eng::Scene& scene, entt::entity selected, const Camera3D& cam, Vector2 origin, Vector2 size,
           const GizmoSettings& s, const void* id);
/// Boxes for mesh-less entities, camera facing lines, camera arms, attachment lines and a box
/// around the selection (and everything attached under it). Call inside BeginMode3D.
void drawHelpers(const eng::Scene& scene, entt::entity selected);
/// Wire box around an entity's meshes, following its rotation and scale (its helper box if it has none).
void drawSelectionBox(const eng::Scene& scene, entt::entity e, Color color);

} // namespace viewport
