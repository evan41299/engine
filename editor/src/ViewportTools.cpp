#include "ViewportTools.hpp"
#include "engine/gfx/Gfx.hpp"
#include "PlayChanges.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <unordered_set>

#include <imgui.h>
#include <ImGuizmo.h>
#include <raymath.h>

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
    for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>(entt::exclude<Inactive, Hidden>).each()) {
        const Model* m = scene.assets().get(mr.model);
        if (!m) continue;
        const Matrix world = meshMatrix(*m, mr, hierarchy::worldMatrix(reg, e));
        const Vector3 eye = Vector3Transform(ray.position, MatrixInvert(world)); // the view, in the mesh's space
        for (int i = 0; i < m->meshCount; ++i)
            if (!inside(eye, GetMeshBoundingBox(m->meshes[i]))) consider(GetRayCollisionMesh(ray, m->meshes[i], world), e);
    }
    for (auto [e, t] : reg.view<const TransformComponent>(entt::exclude<MeshRenderer, Inactive, Hidden>).each()) {
        const Vector3 half = Vector3Scale(kHelperSize, 0.5f), at = hierarchy::worldPose(reg, e).position;
        const BoundingBox box{Vector3Subtract(at, half), Vector3Add(at, half)};
        if (!inside(ray.position, box)) consider(GetRayCollisionBox(ray, box), e);
    }
    return hit;
}

std::optional<SurfaceHit> raycastSurface(const Scene& scene, Ray ray, entt::entity skip, float maxDistance) {
    const auto& reg = scene.registry();
    std::unordered_set<entt::entity> skipped;
    if (skip != entt::null && reg.valid(skip))
        for (const entt::entity e : hierarchy::subtree(reg, skip)) skipped.insert(e);
    std::optional<SurfaceHit> best;
    for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>(entt::exclude<Inactive, Hidden>).each()) {
        if (skipped.contains(e) || mr.visibleTo == Visibility::Debug) continue;
        const Model* m = scene.assets().get(mr.model);
        if (!m) continue;
        const Matrix world = meshMatrix(*m, mr, hierarchy::worldMatrix(reg, e));
        for (int i = 0; i < m->meshCount; ++i) {
            BoundingBox b = GetMeshBoundingBox(m->meshes[i]); // cheap reject first: the box in world space
            Vector3 lo{FLT_MAX, FLT_MAX, FLT_MAX}, hi{-FLT_MAX, -FLT_MAX, -FLT_MAX};
            for (int k = 0; k < 8; ++k) {
                const Vector3 p = Vector3Transform({k & 1 ? b.max.x : b.min.x, k & 2 ? b.max.y : b.min.y, k & 4 ? b.max.z : b.min.z}, world);
                lo = Vector3Min(lo, p), hi = Vector3Max(hi, p);
            }
            if (const RayCollision box = GetRayCollisionBox(ray, {lo, hi}); !box.hit || box.distance > maxDistance || (best && box.distance > best->distance))
                continue;
            const RayCollision rc = GetRayCollisionMesh(ray, m->meshes[i], world);
            if (rc.hit && rc.distance <= maxDistance && (!best || rc.distance < best->distance))
                best = SurfaceHit{rc.point, Vector3DotProduct(rc.normal, ray.direction) > 0.0f ? Vector3Negate(rc.normal) : rc.normal, e, rc.distance};
        }
    }
    if (const auto ground = scene.raycastGround(ray.position, ray.direction, best ? best->distance : maxDistance)) {
        const float d = Vector3Distance(ray.position, *ground);
        if (!best || d < best->distance) {
            const float s = 0.25f; // the ground's normal from its heights around the point
            const Vector3 n = Vector3Normalize({scene.groundHeight(ground->x - s, ground->z) - scene.groundHeight(ground->x + s, ground->z), 2.0f * s,
                                                scene.groundHeight(ground->x, ground->z - s) - scene.groundHeight(ground->x, ground->z + s)});
            best = SurfaceHit{*ground, n, entt::null, d};
        }
    }
    return best;
}

namespace {

std::vector<entt::entity> rootsOf(const entt::registry& reg, const Selection& sel) {
    return sel.roots([&](entt::entity a, entt::entity e) { return reg.valid(a) && reg.valid(e) && hierarchy::isAncestor(reg, a, e); });
}

} // namespace

void gizmo(Scene& scene, Selection& selection, const Camera3D& cam, Vector2 origin, Vector2 size, const GizmoSettings& s, const void* id,
           const std::function<void()>& onStart) {
    auto& reg = scene.registry();
    if (!reg.all_of<TransformComponent>(selection.primary())) return;
    ImGuizmo::PushID(id);
    ImGuizmo::SetOrthographic(false);
    ImGuizmo::SetDrawlist();
    ImGuizmo::SetRect(origin.x, origin.y, size.x, size.y);

    const float16 view = MatrixToFloatV(GetCameraMatrix(cam));
    const float16 proj = MatrixToFloatV(MatrixPerspective(cam.fovy * DEG2RAD, size.x / size.y, 0.01, 1000.0));
    const Matrix before = hierarchy::worldMatrix(reg, selection.primary());
    float16 model = MatrixToFloatV(before); // the gizmo works in world space

    const auto op = static_cast<ImGuizmo::OPERATION>(s.op);
    const float step = op == ImGuizmo::ROTATE ? s.snapRotate : op == ImGuizmo::SCALE ? s.snapScale : s.snapMove;
    const float snap[3] = {step, step, step};
    const bool snapping = s.snap != ctrlDown(); // Ctrl inverts the toolbar setting
    const bool wasUsing = ImGuizmo::IsUsing();
    const bool moved = ImGuizmo::Manipulate(view.v, proj.v, op, s.world ? ImGuizmo::WORLD : ImGuizmo::LOCAL, model.v, nullptr, snapping ? snap : nullptr);
    if (!wasUsing && ImGuizmo::IsUsing() && onStart) onStart(); // may swap the selection for copies in the same places
    if (moved) {
        // The primary's change as a world-space step, applied to every selected tree (about the primary).
        const Matrix after = fromFloatV(model.v);
        const Matrix delta = MatrixMultiply(MatrixInvert(before), after);
        const entt::entity pivot = selection.primary();
        for (const entt::entity e : rootsOf(reg, selection)) {
            if (!reg.all_of<TransformComponent>(e)) continue;
            hierarchy::setWorldMatrix(reg, e, e == pivot ? after : MatrixMultiply(hierarchy::worldMatrix(reg, e), delta)); // back to relative-to-parent
            editor::noteEdit(e, TransformComponent::kName);
            if (reg.all_of<PhysicsBody>(e)) scene.invalidateBody(e); // shape may have changed: rebuild
        }
    }
    ImGuizmo::PopID();
}

BoundingBox worldBounds(const Scene& scene, entt::entity e) {
    const auto& reg = scene.registry();
    const auto* mr = reg.try_get<MeshRenderer>(e);
    const Model* model = mr ? scene.assets().get(mr->model) : nullptr;
    if (!model || model->meshCount == 0) {
        const Vector3 at = hierarchy::worldPose(reg, e).position, half = Vector3Scale(kHelperSize, 0.5f);
        return {Vector3Subtract(at, half), Vector3Add(at, half)};
    }
    const Matrix world = meshMatrix(*model, *mr, hierarchy::worldMatrix(reg, e));
    BoundingBox out{{FLT_MAX, FLT_MAX, FLT_MAX}, {-FLT_MAX, -FLT_MAX, -FLT_MAX}};
    for (int i = 0; i < model->meshCount; ++i) {
        const BoundingBox b = GetMeshBoundingBox(model->meshes[i]);
        for (int k = 0; k < 8; ++k) { // the 8 corners through the matrix
            const Vector3 p = Vector3Transform({k & 1 ? b.max.x : b.min.x, k & 2 ? b.max.y : b.min.y, k & 4 ? b.max.z : b.min.z}, world);
            out.min = Vector3Min(out.min, p);
            out.max = Vector3Max(out.max, p);
        }
    }
    return out;
}

int dropToSurface(Scene& scene, const Selection& selection) {
    auto& reg = scene.registry();
    const auto roots = rootsOf(reg, selection);
    std::unordered_set<entt::entity> moving; // never lands on itself or on what moves with it
    for (const entt::entity r : roots)
        for (const entt::entity e : hierarchy::subtree(reg, r)) moving.insert(e);
    int dropped = 0;
    for (const entt::entity root : roots) {
        if (!reg.all_of<TransformComponent>(root)) continue;
        BoundingBox box{{FLT_MAX, FLT_MAX, FLT_MAX}, {-FLT_MAX, -FLT_MAX, -FLT_MAX}};
        for (const entt::entity e : hierarchy::subtree(reg, root)) {
            const BoundingBox b = worldBounds(scene, e);
            box = {Vector3Min(box.min, b.min), Vector3Max(box.max, b.max)};
        }
        // Down from the middle of its bounds: the first surface under its centre.
        const Vector3 centre = Vector3Scale(Vector3Add(box.min, box.max), 0.5f);
        const Ray ray{centre, {0, -1, 0}};
        float best = FLT_MAX;
        for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>(entt::exclude<Inactive, Hidden>).each()) {
            if (moving.contains(e)) continue;
            const Model* m = scene.assets().get(mr.model);
            if (!m) continue;
            const Matrix world = meshMatrix(*m, mr, hierarchy::worldMatrix(reg, e));
            for (int i = 0; i < m->meshCount; ++i)
                if (const RayCollision rc = GetRayCollisionMesh(ray, m->meshes[i], world); rc.hit && rc.distance < best) best = rc.distance;
        }
        if (const auto ground = scene.raycastGround(centre, {0, -1, 0}, best == FLT_MAX ? 100000.0f : best)) // plugins' ground (terrain) too
            best = std::min(best, centre.y - ground->y);
        if (best == FLT_MAX) continue;
        const float drop = (centre.y - best) - box.min.y; // where its bottom goes, relative to now
        if (std::fabs(drop) < 1e-5f) continue;
        Vector3 p = hierarchy::worldPose(reg, root).position;
        p.y += drop;
        hierarchy::setWorldPosition(reg, root, p);
        if (reg.all_of<PhysicsBody>(root)) scene.invalidateBody(root);
        editor::noteEdit(root, TransformComponent::kName);
        ++dropped;
    }
    return dropped;
}

entt::entity clickTarget(const entt::registry& reg, entt::entity hit, entt::entity selected) {
    if (hit == entt::null) return hit;
    entt::entity below = hit; // walking up: the one just under `e`, on the way to hit
    for (entt::entity e = hit;;) {
        if (e == selected) return below; // selected is hit or one of its parents: a level deeper
        const entt::entity up = hierarchy::parentOf(reg, e);
        if (up == entt::null) return e; // not on the way: the top
        below = e, e = up;
    }
}

bool Picker::update(const Scene& scene, Selection& selection, const Camera3D& cam, Vector2 origin, Vector2 size, bool hovered) {
    const ImGuiIO& io = ImGui::GetIO();
    const Vector2 mouse{io.MousePos.x - origin.x, io.MousePos.y - origin.y};
    const bool gizmo = ImGuizmo::IsOver() || ImGuizmo::IsUsing();
    picked_ = Picked::None;
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt && !gizmo) {
        const entt::entity hit = clickTarget(scene.registry(), pick(scene, cam, mouse, static_cast<int>(size.x), static_cast<int>(size.y)),
                                             selection.primary());
        picked_ = hit != entt::null ? Picked::Something : Picked::Nothing;
        if (io.KeyCtrl) {
            if (hit != entt::null) selection.toggle(hit);
        } else if (io.KeyShift) {
            selection.add(hit);
        } else {
            selection.set(hit); // empty space: nothing
        }
        down_ = true;
        additive_ = io.KeyCtrl || io.KeyShift;
        start_ = mouse;
    }
    if (down_ && !boxing_ && ImGui::IsMouseDragging(ImGuiMouseButton_Left) && !ImGuizmo::IsUsing()) boxing_ = true;
    if (boxing_) {
        const ImVec2 a{origin.x + std::min(start_.x, mouse.x), origin.y + std::min(start_.y, mouse.y)};
        const ImVec2 b{origin.x + std::max(start_.x, mouse.x), origin.y + std::max(start_.y, mouse.y)};
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(a, b, IM_COL32(255, 200, 40, 30));
        dl->AddRect(a, b, IM_COL32(255, 200, 40, 200));
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        if (boxing_) { // everything whose bounds' centre is inside the box (and in front of the camera)
            const float x0 = std::min(start_.x, mouse.x), x1 = std::max(start_.x, mouse.x), y0 = std::min(start_.y, mouse.y), y1 = std::max(start_.y, mouse.y);
            const Vector3 forward = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
            const auto& reg = scene.registry();
            std::vector<entt::entity> inside;
            for (auto [e, t] : reg.view<const TransformComponent>(entt::exclude<Inactive, Hidden>).each()) {
                const BoundingBox b = worldBounds(scene, e);
                const Vector3 c = Vector3Scale(Vector3Add(b.min, b.max), 0.5f);
                if (Vector3DotProduct(Vector3Subtract(c, cam.position), forward) <= 0.0f) continue;
                const Vector2 p = GetWorldToScreenEx(c, cam, static_cast<int>(size.x), static_cast<int>(size.y));
                if (p.x >= x0 && p.x <= x1 && p.y >= y0 && p.y <= y1) inside.push_back(clickTarget(reg, e, entt::null)); // their tops
            }
            std::ranges::sort(inside);
            inside.erase(std::ranges::unique(inside).begin(), inside.end());
            if (!additive_) selection.clear();
            for (const entt::entity e : inside) selection.add(e);
            if (!inside.empty()) picked_ = Picked::Something;
        }
        down_ = boxing_ = false;
    }
    return boxing_;
}

void drawSelectionBox(const Scene& scene, entt::entity e, Color color) {
    const auto& reg = scene.registry();
    const auto* mr = reg.try_get<MeshRenderer>(e);
    const Model* model = mr ? scene.assets().get(mr->model) : nullptr;
    if (!model) { // mesh-less: highlight its helper box
        DrawCubeWiresV(hierarchy::worldPose(reg, e).position, Vector3Scale(kHelperSize, 1.1f), color);
        return;
    }
    // The mesh's own bounds, drawn in its space: the box turns and scales with the object.
    gfx::pushMatrix();
    gfx::multiply(meshMatrix(*model, *mr, hierarchy::worldMatrix(reg, e)));
    for (int i = 0; i < model->meshCount; ++i) DrawBoundingBox(GetMeshBoundingBox(model->meshes[i]), color);
    gfx::popMatrix();
}

void drawPartition(const Scene& scene, Vector3 eye, std::span<const eng::WorldPartition::Cell> unloaded) {
    const float cell = std::max(scene.world().partition.cellSize, 1.0f);
    const auto ground = [&](float x, float z) { return scene.groundHeight(x, z) + 0.3f; };
    constexpr int kAround = 6;          // cells each way from the camera
    const int cx = static_cast<int>(std::floor(eye.x / cell)), cz = static_cast<int>(std::floor(eye.z / cell));
    const int pieces = std::clamp(static_cast<int>(cell / 8.0f), 1, 64); // lines follow the ground
    const auto line = [&](Vector2 a, Vector2 b, Color c) {
        Vector3 prev{a.x, ground(a.x, a.y), a.y};
        for (int i = 1; i <= pieces; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(pieces);
            const float x = a.x + (b.x - a.x) * t, z = a.y + (b.y - a.y) * t;
            const Vector3 p{x, ground(x, z), z};
            DrawLine3D(prev, p, c);
            prev = p;
        }
    };
    const Color grid{120, 200, 255, 140};
    for (int i = -kAround; i <= kAround + 1; ++i) {
        const float x = (cx + i) * cell, z = (cz + i) * cell;
        line({x, (cz - kAround) * cell}, {x, (cz + kAround + 1) * cell}, grid);
        line({(cx - kAround) * cell, z}, {(cx + kAround + 1) * cell, z}, grid);
    }
    const Color away{255, 70, 60, 220};
    for (const auto& c : unloaded) { // put away right now: crossed out
        const float x0 = c.x * cell, z0 = c.z * cell, x1 = x0 + cell, z1 = z0 + cell;
        line({x0, z0}, {x1, z1}, away);
        line({x1, z0}, {x0, z1}, away);
    }
}

void drawHelpers(const Scene& scene, const Selection& selection, const OverlayFlags& flags) {
    const auto& reg = scene.registry();
    if (flags.bounds)
        for (auto [e, mr] : reg.view<const MeshRenderer>(entt::exclude<Inactive, Hidden>).each()) DrawBoundingBox(worldBounds(scene, e), Color{200, 200, 200, 120});
    // Entities you can't otherwise see (spawners, cameras) get a small box; cameras a facing line.
    for (auto [e, t] : reg.view<const TransformComponent>(entt::exclude<MeshRenderer, Hidden>).each()) {
        if (!flags.helpers) break;
        const auto pose = hierarchy::worldPose(reg, e);
        const bool emitter = reg.all_of<ParticleEmitter>(e);
        if (const auto* v = reg.try_get<PostProcess>(e); v && !v->unbound) { // its box (the unit cube, scaled and turned)
            gfx::pushMatrix();
            gfx::multiply(hierarchy::worldMatrix(reg, e));
            DrawCubeWiresV({0, 0, 0}, {1, 1, 1}, selection.contains(e) ? Color{200, 120, 255, 255} : Color{160, 110, 220, 140});
            gfx::popMatrix();
        }
        if (const auto* light = reg.try_get<Light>(e)) { // a bulb in its own colour, and how far it reaches (selected)
            DrawSphereWires(pose.position, 0.15f, 6, 8, Color{light->color.r, light->color.g, light->color.b, 255});
            const Color tint{255, 230, 120, 90};
            if (light->type == Light::Type::Spot) { // its cone, out to its range (selected) or a short stub
                const Vector3 f = Vector3RotateByQuaternion({0, 0, -1}, pose.rotation), s = Vector3RotateByQuaternion({1, 0, 0}, pose.rotation),
                              u = Vector3RotateByQuaternion({0, 1, 0}, pose.rotation);
                const float len = selection.contains(e) ? light->range : 0.6f, r = len * std::tan(std::clamp(light->outerAngle, 1.0f, 89.0f) * DEG2RAD);
                const Vector3 end = Vector3Add(pose.position, Vector3Scale(f, len));
                for (int k = 0; k < 8; ++k) {
                    const float a = k * PI / 4, b = (k + 1) * PI / 4;
                    const auto rim = [&](float ang) { return Vector3Add(end, Vector3Add(Vector3Scale(s, r * std::cos(ang)), Vector3Scale(u, r * std::sin(ang)))); };
                    if (k % 2 == 0) DrawLine3D(pose.position, rim(a), tint);
                    DrawLine3D(rim(a), rim(b), tint);
                }
            } else if (selection.contains(e)) DrawCircle3D(pose.position, light->range, {1, 0, 0}, 90.0f, tint);
            if (!emitter) continue;
        }
        DrawCubeWiresV(pose.position, kHelperSize, reg.all_of<CameraComponent>(e) ? SKYBLUE : emitter ? Color{255, 150, 60, 255} : GRAY);
        if (emitter) DrawLine3D(pose.position, Vector3Add(pose.position, Vector3RotateByQuaternion({0, 0.6f, 0}, pose.rotation)), Color{255, 150, 60, 255}); // emits along +Y
        if (reg.all_of<CameraComponent>(e)) DrawLine3D(pose.position, Vector3Add(pose.position, forwardOf(pose.rotation)), SKYBLUE);
    }
    // Camera arms: where the camera will hang during Play.
    for (auto [e, arm] : reg.view<const CameraArm>().each()) {
        if (!flags.cameraArms) break;
        const ArmPose p = armPose(reg, e, arm);
        DrawLine3D(p.pivot, p.position, ORANGE);
        DrawSphereWires(p.pivot, 0.06f, 4, 6, ORANGE);
        DrawCubeWiresV(p.position, Vector3Scale(kHelperSize, 0.6f), ORANGE);
    }
    for (const entt::entity selected : selection.all()) {
        if (!flags.selection) break;
        if (!reg.valid(selected)) continue;
        // Attachments of the selection: a line from each child to its parent.
        for (const entt::entity e : hierarchy::subtree(reg, selected))
            if (const entt::entity p = hierarchy::parentOf(reg, e); p != entt::null)
                DrawLine3D(hierarchy::worldPose(reg, e).position, hierarchy::worldPose(reg, p).position, ORANGE);
        // A box around it (the primary brightest), dimmer ones around what's attached under it.
        const Color own = selected == selection.primary() ? Color{255, 200, 40, 255} : Color{255, 215, 120, 200};
        for (const entt::entity x : hierarchy::subtree(reg, selected))
            if (x == selected || !selection.contains(x)) drawSelectionBox(scene, x, x == selected ? own : Color{255, 170, 40, 110});
    }
}

} // namespace viewport
