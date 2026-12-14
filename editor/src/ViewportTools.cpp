#include "ViewportTools.hpp"

#include <cfloat>

#include <imgui.h>
#include <ImGuizmo.h>
#include <raymath.h>
#include <rlgl.h>

#include <engine/scene/CameraRig.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>

using namespace eng;

namespace viewport {

bool ctrlDown() { return IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL); }
bool shiftDown() { return IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT); }

Matrix fromFloatV(const float* v) { // raylib stores m0,m4,m8,m12 first; float16 is column-major
    return {v[0], v[4], v[8], v[12], v[1], v[5], v[9], v[13], v[2], v[6], v[10], v[14], v[3], v[7], v[11], v[15]};
}

entt::entity pick(const Scene& scene, const Camera3D& cam, Vector2 local, int w, int h) {
    const Ray ray = GetScreenToWorldRayEx(local, cam, w, h);
    const auto& reg = scene.registry();
    float best = FLT_MAX;
    entt::entity hit = entt::null;
    auto consider = [&](RayCollision rc, entt::entity e) {
        if (rc.hit && rc.distance < best) best = rc.distance, hit = e;
    };
    for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>().each()) {
        const Model* m = scene.assets().get(mr.model);
        if (!m) continue;
        const Matrix world = MatrixMultiply(m->transform, hierarchy::worldMatrix(reg, e));
        for (int i = 0; i < m->meshCount; ++i) consider(GetRayCollisionMesh(ray, m->meshes[i], world), e);
    }
    for (auto [e, t] : reg.view<const TransformComponent>(entt::exclude<MeshRenderer>).each()) {
        const Vector3 half = Vector3Scale(kHelperSize, 0.5f), at = hierarchy::worldPose(reg, e).position;
        consider(GetRayCollisionBox(ray, {Vector3Subtract(at, half), Vector3Add(at, half)}), e);
    }
    return hit;
}

void gizmo(Scene& scene, entt::entity sel, const Camera3D& cam, Vector2 origin, Vector2 size, const GizmoSettings& s, const void* id) {
    auto& reg = scene.registry();
    if (!reg.all_of<TransformComponent>(sel)) return;
    ImGuizmo::PushID(id);
    ImGuizmo::SetOrthographic(false);
    ImGuizmo::SetDrawlist();
    ImGuizmo::SetRect(origin.x, origin.y, size.x, size.y);

    const float16 view = MatrixToFloatV(GetCameraMatrix(cam));
    const float16 proj = MatrixToFloatV(MatrixPerspective(cam.fovy * DEG2RAD, size.x / size.y, 0.01, 1000.0));
    float16 model = MatrixToFloatV(hierarchy::worldMatrix(reg, sel)); // the gizmo works in world space

    const auto op = static_cast<ImGuizmo::OPERATION>(s.op);
    const float step = op == ImGuizmo::ROTATE ? s.snapRotate : op == ImGuizmo::SCALE ? s.snapScale : s.snapMove;
    const float snap[3] = {step, step, step};
    const bool snapping = s.snap != ctrlDown(); // Ctrl inverts the toolbar setting
    if (ImGuizmo::Manipulate(view.v, proj.v, op, s.world ? ImGuizmo::WORLD : ImGuizmo::LOCAL, model.v, nullptr, snapping ? snap : nullptr)) {
        hierarchy::setWorldMatrix(reg, sel, fromFloatV(model.v)); // back to relative-to-parent
        if (reg.all_of<PhysicsBody>(sel)) scene.invalidateBody(sel); // shape may have changed: rebuild
    }
    ImGuizmo::PopID();
}

void drawHelpers(const entt::registry& reg, entt::entity selected) {
    // Entities you can't otherwise see (spawners, cameras) get a small box; cameras a facing line.
    for (auto [e, t] : reg.view<const TransformComponent>(entt::exclude<MeshRenderer>).each()) {
        const auto pose = hierarchy::worldPose(reg, e);
        DrawCubeWiresV(pose.position, kHelperSize, reg.all_of<CameraComponent>(e) ? SKYBLUE : GRAY);
        if (reg.all_of<CameraComponent>(e)) DrawLine3D(pose.position, Vector3Add(pose.position, forwardOf(pose.rotation)), SKYBLUE);
    }
    // Camera arms: where the camera will hang during Play.
    for (auto [e, arm] : reg.view<const CameraArm>().each()) {
        const ArmPose p = armPose(reg, e, arm);
        DrawLine3D(p.pivot, p.position, ORANGE);
        DrawSphereWires(p.pivot, 0.06f, 4, 6, ORANGE);
        DrawCubeWiresV(p.position, Vector3Scale(kHelperSize, 0.6f), ORANGE);
    }
    if (!reg.valid(selected)) return;
    // Attachments of the selection: a line from each child to its parent.
    for (const entt::entity e : hierarchy::subtree(reg, selected))
        if (const entt::entity p = hierarchy::parentOf(reg, e); p != entt::null)
            DrawLine3D(hierarchy::worldPose(reg, e).position, hierarchy::worldPose(reg, p).position, ORANGE);
    // Selection: an oriented box that follows rotation and scale.
    if (reg.all_of<TransformComponent, MeshRenderer>(selected)) {
        rlPushMatrix();
        rlMultMatrixf(MatrixToFloatV(hierarchy::worldMatrix(reg, selected)).v);
        DrawCubeWires({0, 0, 0}, 1.02f, 1.02f, 1.02f, YELLOW);
        rlPopMatrix();
    }
}

} // namespace viewport
