#include "SplineEditing.hpp"

#include <cmath>

#include <ImGuizmo.h>
#include <imgui.h>
#include <raymath.h>

#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/Spline.hpp>

#include "PlayChanges.hpp"
#include "ViewportTools.hpp"

using namespace eng;

namespace {

constexpr float kPickRadius = 10.0f; // pixels

Spline* splineOf(Scene& scene, entt::entity e) { return scene.registry().valid(e) ? scene.registry().try_get<Spline>(e) : nullptr; }

} // namespace

bool SplineEditing::frame(Scene& scene, Selection& selection, const Camera3D& cam, Vector2 origin, Vector2 size, bool hovered, bool keys, bool snap,
                          float snapStep) {
    auto& reg = scene.registry();
    const entt::entity e = selection.primary();
    if (e != entity_) entity_ = e, point_ = -1; // another selection: back to moving entities
    Spline* sp = splineOf(scene, e);
    if (!sp || !reg.all_of<TransformComponent>(e)) return point_ = -1, false;
    if (point_ >= static_cast<int>(sp->points.size())) point_ = -1;
    const Matrix world = hierarchy::worldMatrix(reg, e);
    const Vector2 mouse{ImGui::GetMousePos().x - origin.x, ImGui::GetMousePos().y - origin.y};
    const int w = static_cast<int>(size.x), h = static_cast<int>(size.y);
    bool used = false;

    // The selected point's gizmo (translate, world axes).
    if (point_ >= 0) {
        ImGuizmo::PushID(this);
        ImGuizmo::SetOrthographic(false);
        ImGuizmo::SetDrawlist();
        ImGuizmo::SetRect(origin.x, origin.y, size.x, size.y);
        const float16 view = MatrixToFloatV(GetCameraMatrix(cam));
        const float16 proj = MatrixToFloatV(MatrixPerspective(cam.fovy * DEG2RAD, size.x / size.y, 0.01, 1000.0));
        const Vector3 at = Vector3Transform(sp->points[static_cast<size_t>(point_)].position, world);
        float16 model = MatrixToFloatV(MatrixTranslate(at.x, at.y, at.z));
        const float step[3] = {snapStep, snapStep, snapStep};
        if (ImGuizmo::Manipulate(view.v, proj.v, ImGuizmo::TRANSLATE, ImGuizmo::WORLD, model.v, nullptr, snap != viewport::ctrlDown() ? step : nullptr)) {
            const Vector3 moved{model.v[12], model.v[13], model.v[14]};
            sp->points[static_cast<size_t>(point_)].position = Vector3Transform(moved, MatrixInvert(world));
            editor::noteEdit(e, Spline::kName);
        }
        used = ImGuizmo::IsOver() || ImGuizmo::IsUsing();
        ImGuizmo::PopID();
    }
    if (!hovered || used || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::GetIO().KeyAlt) return used;

    // Click on a point: select it.
    int nearest = -1;
    float best = kPickRadius;
    for (size_t i = 0; i < sp->points.size(); ++i) {
        const Vector3 p = Vector3Transform(sp->points[i].position, world);
        if (Vector3DotProduct(Vector3Subtract(p, cam.position), Vector3Subtract(cam.target, cam.position)) <= 0.0f) continue; // behind the camera
        const Vector2 s = GetWorldToScreenEx(p, cam, w, h);
        if (const float d = Vector2Distance(s, mouse); d < best) best = d, nearest = static_cast<int>(i);
    }
    if (nearest >= 0) return point_ = nearest, true;

    // Ctrl+click: a new point where the mouse ray meets a surface, or the selected point's height.
    if (viewport::ctrlDown() && keys) {
        const Ray ray = GetScreenToWorldRayEx(mouse, cam, w, h);
        const size_t after = point_ >= 0 ? static_cast<size_t>(point_) : sp->points.size() - 1;
        const Vector3 ref = sp->points.empty() ? Vector3{world.m12, world.m13, world.m14} : Vector3Transform(sp->points[after].position, world);
        Vector3 hit{};
        if (const auto s = viewport::raycastSurface(scene, ray, e)) hit = s->point;
        else if (std::abs(ray.direction.y) > 1e-4f && (ref.y - ray.position.y) / ray.direction.y > 0.0f)
            hit = Vector3Add(ray.position, Vector3Scale(ray.direction, (ref.y - ray.position.y) / ray.direction.y));
        else return true;
        if (!sp->points.empty() && hit.y < ref.y && !viewport::shiftDown()) hit.y = ref.y; // keep the curve's height unless Shift
        SplinePoint p{Vector3Transform(hit, MatrixInvert(world)), sp->points.empty() ? 1.0f : sp->points[after].width};
        const size_t at = sp->points.empty() ? 0 : after + 1;
        sp->points.insert(sp->points.begin() + static_cast<std::ptrdiff_t>(at), p);
        point_ = static_cast<int>(at);
        editor::noteEdit(e, Spline::kName);
        return true;
    }
    if (point_ >= 0) { point_ = -1; return false; } // a click elsewhere: back to the entity (the picker sees it too)
    return false;
}

bool SplineEditing::keys(Scene& scene) {
    if (point_ < 0) return false;
    if (IsKeyPressed(KEY_ESCAPE)) return point_ = -1, true;
    if (IsKeyPressed(KEY_DELETE)) {
        if (Spline* sp = splineOf(scene, entity_); sp && sp->points.size() > 2) {
            sp->points.erase(sp->points.begin() + point_);
            point_ = std::min(point_, static_cast<int>(sp->points.size()) - 1);
            editor::noteEdit(entity_, Spline::kName);
        }
        return true;
    }
    return false;
}

void SplineEditing::draw(const Scene& scene, const Selection& selection, const Camera3D& cam) const {
    const auto& reg = scene.registry();
    const entt::entity e = selection.primary();
    const auto* sp = reg.valid(e) ? reg.try_get<Spline>(e) : nullptr;
    if (!sp || !reg.all_of<TransformComponent>(e)) return;
    const Matrix world = hierarchy::worldMatrix(reg, e);
    const auto pts = spline::sample(*sp, world, 16);
    for (size_t i = 0; i + 1 < pts.size(); ++i) DrawLine3D(pts[i].position, pts[i + 1].position, Color{255, 200, 60, 255});
    for (size_t i = 0; i < sp->points.size(); ++i) {
        const Vector3 p = Vector3Transform(sp->points[i].position, world);
        const float r = Vector3Distance(p, cam.position) * 0.008f; // the same size on screen at any distance
        DrawSphere(p, r * (static_cast<int>(i) == point_ ? 1.6f : 1.0f), static_cast<int>(i) == point_ ? Color{255, 240, 120, 255} : Color{255, 160, 40, 255});
    }
}
