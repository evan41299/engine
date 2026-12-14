#include "ViewportTools.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>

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
    const auto inside = [](Vector3 p, const BoundingBox& b) {
        return p.x >= b.min.x && p.x <= b.max.x && p.y >= b.min.y && p.y <= b.max.y && p.z >= b.min.z && p.z <= b.max.z;
    };
    // Things the view is inside of (a first-person body, the camera's own helper) are skipped:
    // otherwise every click from in there picks them.
    for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>(entt::exclude<Inactive>).each()) {
        const Model* m = scene.assets().get(mr.model);
        if (!m) continue;
        const Matrix world = MatrixMultiply(m->transform, hierarchy::worldMatrix(reg, e));
        const Vector3 eye = Vector3Transform(ray.position, MatrixInvert(world)); // the view, in the mesh's space
        for (int i = 0; i < m->meshCount; ++i)
            if (!inside(eye, GetMeshBoundingBox(m->meshes[i]))) consider(GetRayCollisionMesh(ray, m->meshes[i], world), e);
    }
    for (auto [e, t] : reg.view<const TransformComponent>(entt::exclude<MeshRenderer, Inactive>).each()) {
        const Vector3 half = Vector3Scale(kHelperSize, 0.5f), at = hierarchy::worldPose(reg, e).position;
        const BoundingBox box{Vector3Subtract(at, half), Vector3Add(at, half)};
        if (!inside(ray.position, box)) consider(GetRayCollisionBox(ray, box), e);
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

void drawOutline(const Scene& scene, entt::entity e, Color color, float width) {
    const auto& reg = scene.registry();
    const auto* mr = reg.try_get<MeshRenderer>(e);
    const Model* model = mr ? scene.assets().get(mr->model) : nullptr;
    if (!model) return;
    static Material flat = LoadMaterialDefault(); // raylib's unlit shader: just the color
    flat.maps[MATERIAL_MAP_DIFFUSE].color = color;
    const Matrix world = MatrixMultiply(model->transform, hierarchy::worldMatrix(reg, e));
    const Vector3 scale = hierarchy::worldPose(reg, e).scale;
    rlDrawRenderBatchActive();
    rlSetCullFace(RL_CULL_FACE_FRONT); // draw the back of a slightly bigger copy: only its rim shows
    for (int i = 0; i < model->meshCount; ++i) {
        const BoundingBox box = GetMeshBoundingBox(model->meshes[i]);
        const Vector3 center = Vector3Scale(Vector3Add(box.min, box.max), 0.5f), size = Vector3Subtract(box.max, box.min);
        // Grow by `width` in world units on every axis, whatever the object's scale.
        const auto grow = [&](float extent, float s) { return 1.0f + 2.0f * width / std::max(extent * std::fabs(s), 1e-3f); };
        const Matrix local = MatrixMultiply(MatrixMultiply(MatrixTranslate(-center.x, -center.y, -center.z),
                                                           MatrixScale(grow(size.x, scale.x), grow(size.y, scale.y), grow(size.z, scale.z))),
                                            MatrixTranslate(center.x, center.y, center.z));
        DrawMesh(model->meshes[i], flat, MatrixMultiply(local, world));
    }
    rlDrawRenderBatchActive();
    rlSetCullFace(RL_CULL_FACE_BACK);
}

void drawHelpers(const Scene& scene, entt::entity selected) {
    const auto& reg = scene.registry();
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
    // Selection: an outline around it, and a dimmer one around what's attached under it.
    for (const entt::entity x : hierarchy::subtree(reg, selected))
        drawOutline(scene, x, x == selected ? Color{255, 170, 40, 255} : Color{255, 170, 40, 120}, x == selected ? 0.035f : 0.02f);
}

} // namespace viewport
