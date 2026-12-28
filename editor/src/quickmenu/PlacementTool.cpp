#include "quickmenu/PlacementTool.hpp"

#include <algorithm>
#include <cfloat>
#include <cmath>

#include <raymath.h>

#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>

#include "ViewportTools.hpp"

namespace quickmenu {

using namespace eng;

bool PlacementTool::begin(Scene& scene, PlacementRequest request) {
    if (request.asset != request_.asset) yaw_ = 0.0f, scale_ = 1.0f, raise_ = 0.0f; // a new kind of thing starts plain
    cancel(scene);
    request_ = std::move(request);
    ghost_ = spawner_ ? spawner_(scene, request_) : entt::null;
    if (ghost_ != entt::null && !scene.registry().valid(ghost_)) ghost_ = entt::null;
    if (const auto* t = ghost_ != entt::null ? scene.registry().try_get<TransformComponent>(ghost_) : nullptr) base_ = t->rotation; // kept under the yaw (a spot pointing down)
    surface_.reset();
    return ghost_ != entt::null;
}

bool PlacementTool::adopt(Scene& scene, entt::entity e, std::string label) {
    cancel(scene);
    auto* t = scene.registry().try_get<TransformComponent>(e);
    if (!t || hierarchy::parentOf(scene.registry(), e) != entt::null) return false; // roots: their transform is the world one
    request_ = {{}, t->scale, std::move(label)};
    ghost_ = e, base_ = t->rotation, yaw_ = 0.0f, scale_ = 1.0f, raise_ = 0.0f;
    restore_ = {t->position, t->rotation};
    surface_.reset();
    return true;
}

void PlacementTool::cancel(Scene& scene) {
    auto& reg = scene.registry();
    if (ghost_ != entt::null && reg.valid(ghost_)) {
        if (restore_) {
            auto& t = reg.get<TransformComponent>(ghost_);
            t.position = restore_->first, t.rotation = restore_->second, t.scale = request_.scale;
            scene.invalidateBody(ghost_);
        } else {
            scene.destroy(ghost_);
        }
    }
    ghost_ = entt::null;
    restore_.reset();
}

PlacementTool::Result PlacementTool::update(Scene& scene, const PlacementInput& in) {
    placed_ = entt::null;
    again_ = false;
    if (!active()) return Result::Idle;
    auto& reg = scene.registry();
    if (!reg.valid(ghost_)) { // deleted under us (undo, scene change)
        ghost_ = entt::null;
        restore_.reset();
        return Result::Cancelled;
    }
    if (in.cancel) {
        cancel(scene);
        return Result::Cancelled;
    }

    // Wheel: turn by the snap angle; Shift: size; Alt: raise.
    if (in.wheel != 0.0f && in.hovered) {
        const float notches = in.wheel > 0.0f ? 1.0f : -1.0f;
        if (in.shift) scale_ = std::clamp(scale_ * (1.0f + notches * std::max(in.snapScale, 0.05f)), 0.05f, 100.0f);
        else if (in.alt) raise_ += notches * (in.snap ? in.snapMove : 0.25f);
        else yaw_ += notches * (in.snapRotate > 0.0f ? in.snapRotate : 15.0f);
    }
    yaw_ += in.turn;
    if (in.toggleAlign) align_ = !align_;

    // In the air (A held): it keeps its distance from the camera along the ray, no surface, no snap.
    if (in.air) {
        TransformComponent& t = reg.get<TransformComponent>(ghost_);
        if (!air_) { // from where it is: its distance along the aim, and how far off the aim line it sits (no jump)
            air_ = true;
            airDistance_ = std::max(Vector3DotProduct(Vector3Subtract(t.position, in.ray.position), in.ray.direction), 0.75f);
            airOffset_ = Vector3Subtract(t.position, Vector3Add(in.ray.position, Vector3Scale(in.ray.direction, airDistance_)));
        }
        t.rotation = QuaternionMultiply(QuaternionFromAxisAngle({0, 1, 0}, yaw_ * DEG2RAD), base_);
        t.scale = Vector3Scale(request_.scale, scale_);
        t.position = Vector3Add(Vector3Add(in.ray.position, Vector3Scale(in.ray.direction, airDistance_)), airOffset_);
        surface_.reset();
        if (restore_ && scene.simulating()) scene.invalidateBody(ghost_);
        if ((in.click && in.hovered) || in.enter) {
            placed_ = ghost_, ghost_ = entt::null, air_ = false;
            again_ = in.shift && !restore_;
            restore_.reset();
            return Result::Placed;
        }
        return Result::Active;
    }
    air_ = false;

    // Where it goes: the surface under the mouse, else the y = 0 plane, else in front of the camera.
    Vector3 point, normal{0, 1, 0};
    if (const auto hit = viewport::raycastSurface(scene, in.ray, ghost_)) {
        point = hit->point, normal = hit->normal;
    } else if (in.ray.direction.y < -1e-4f) {
        point = Vector3Add(in.ray.position, Vector3Scale(in.ray.direction, -in.ray.position.y / in.ray.direction.y));
    } else {
        point = Vector3Add(in.ray.position, Vector3Scale(in.ray.direction, 10.0f));
    }
    if (in.snap && in.snapMove > 0.0f && !align_) { // the grid in x and z; height from the surface
        point.x = std::round(point.x / in.snapMove) * in.snapMove;
        point.z = std::round(point.z / in.snapMove) * in.snapMove;
    }
    surface_ = point;
    normal_ = normal;

    TransformComponent& t = reg.get<TransformComponent>(ghost_);
    const Quaternion yaw = QuaternionFromAxisAngle({0, 1, 0}, yaw_ * DEG2RAD);
    const Vector3 up = align_ ? normal : Vector3{0, 1, 0};
    t.rotation = QuaternionMultiply(align_ ? QuaternionMultiply(QuaternionFromVector3ToVector3({0, 1, 0}, normal), yaw) : yaw, base_);
    t.scale = Vector3Scale(request_.scale, scale_);
    t.position = point;
    // Sit on it: lift by how far its bounds reach below its origin, along the up it stands on.
    float below = 0.0f;
    for (const entt::entity e : hierarchy::subtree(reg, ghost_)) {
        const BoundingBox b = viewport::worldBounds(scene, e);
        for (int k = 0; k < 8; ++k) {
            const Vector3 c{k & 1 ? b.max.x : b.min.x, k & 2 ? b.max.y : b.min.y, k & 4 ? b.max.z : b.min.z};
            below = std::max(below, -Vector3DotProduct(Vector3Subtract(c, point), up));
        }
    }
    t.position = Vector3Add(point, Vector3Scale(up, below + raise_));
    if (restore_ && scene.simulating()) scene.invalidateBody(ghost_); // in Play its body comes along

    if ((in.click && in.hovered) || in.enter) {
        placed_ = ghost_;
        ghost_ = entt::null;
        again_ = in.shift && !restore_;
        restore_.reset();
        return Result::Placed;
    }
    return Result::Active;
}

void PlacementTool::drawWorld(const Scene& scene, Color color) const {
    if (!active() || !scene.registry().valid(ghost_)) return;
    for (const entt::entity e : hierarchy::subtree(scene.registry(), ghost_)) viewport::drawSelectionBox(scene, e, color);
    if (surface_) {
        const Vector3 p = *surface_;
        const Vector3 a = Vector3Normalize(Vector3CrossProduct(normal_, std::abs(normal_.y) < 0.9f ? Vector3{0, 1, 0} : Vector3{1, 0, 0}));
        const Vector3 b = Vector3CrossProduct(normal_, a);
        const Vector3 lift = Vector3Add(p, Vector3Scale(normal_, 0.02f));
        DrawLine3D(Vector3Subtract(lift, Vector3Scale(a, 0.4f)), Vector3Add(lift, Vector3Scale(a, 0.4f)), Color{255, 200, 70, 255});
        DrawLine3D(Vector3Subtract(lift, Vector3Scale(b, 0.4f)), Vector3Add(lift, Vector3Scale(b, 0.4f)), Color{255, 200, 70, 255});
    }
}

void PlacementTool::drawHint(ImDrawList& dl, ImVec2 min, ImVec2 size, bool gamepad) const {
    if (!active()) return;
    const std::string what = (restore_ ? "Moving " : "Placing ") + (request_.label.empty() ? request_.asset : request_.label);
    const char* keys = gamepad ? (restore_ ? "A put down   B put back   LB/RB or D-pad left/right turn   D-pad up/down size   Y align"
                                           : "A / RT place   X place more   B cancel   LB/RB or D-pad left/right turn   D-pad up/down size   Y align")
                               : "Click place   Shift+Click place more   Right click / Esc cancel   Wheel turn   Shift+Wheel size   Alt+Wheel raise   N align";
    const ImVec2 a = ImGui::CalcTextSize(what.c_str()), b = ImGui::CalcTextSize(keys);
    const float w = std::max(a.x, b.x) + 24.0f, h = a.y + b.y + 16.0f;
    const ImVec2 lo{min.x + (size.x - w) / 2.0f, min.y + size.y - h - 14.0f}, hi{lo.x + w, lo.y + h};
    dl.AddRectFilled(lo, hi, ImGui::GetColorU32(ImGuiCol_PopupBg, 0.92f), 6.0f);
    dl.AddRect(lo, hi, ImGui::GetColorU32(ImGuiCol_Border), 6.0f);
    dl.AddText({lo.x + (w - a.x) / 2.0f, lo.y + 6.0f}, ImGui::GetColorU32(ImGuiCol_Text), what.c_str());
    dl.AddText({lo.x + (w - b.x) / 2.0f, lo.y + 10.0f + a.y}, ImGui::GetColorU32(ImGuiCol_TextDisabled), keys);
    if (align_) dl.AddText({hi.x - 70.0f, lo.y + 6.0f}, ImGui::GetColorU32(ImGuiCol_Text), "aligned");
}

} // namespace quickmenu
