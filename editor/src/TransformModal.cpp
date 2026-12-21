#include "TransformModal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include <imgui.h>
#include <raymath.h>

#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>

namespace editor {

namespace keys {
namespace {
Fn gPressed = [](int k) { return IsKeyPressed(k); };
Fn gDown = [](int k) { return IsKeyDown(k); };
} // namespace
void setSource(Fn p, Fn d) { gPressed = p, gDown = d; }
bool pressed(int key) { return gPressed(key); }
bool down(int key) { return gDown(key); }
bool shift() { return down(KEY_LEFT_SHIFT) || down(KEY_RIGHT_SHIFT); }
bool ctrl() { return down(KEY_LEFT_CONTROL) || down(KEY_RIGHT_CONTROL); }
bool alt() { return down(KEY_LEFT_ALT) || down(KEY_RIGHT_ALT); }
} // namespace keys

namespace {

Vector3 axisVector(int a) { return a == 0 ? Vector3{1, 0, 0} : a == 1 ? Vector3{0, 1, 0} : Vector3{0, 0, 1}; }
/// Blender's name for an engine axis (its Z is up: the engine's Y).
const char* blenderName(int a) { return a == 0 ? "X" : a == 1 ? "Z (up)" : "Y"; }
Color axisColor(int a) { return a == 0 ? Color{230, 70, 70, 255} : a == 1 ? Color{80, 140, 240, 255} : Color{90, 200, 90, 255}; } // Blender's: Z blue
Vector2 mouse() { return {ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y}; }
float snapTo(float v, float step) { return step > 0.0f ? std::round(v / step) * step : v; }

} // namespace

void TransformModal::begin(Kind kind, Vector3 pivot, std::optional<Vector3> along) {
    *this = {};
    kind_ = kind, pivot_ = pivot, along_ = along, start_ = mouse(), matrix_ = MatrixIdentity();
}

TransformModal::Result TransformModal::update(const ModeFrame& f) {
    if (!active()) return Result::Cancelled;
    // Axis keys, Blender's way round: X is X, Z is up (the engine's Y), Y is the engine's Z.
    static constexpr std::pair<int, int> kAxisKeys[]{{KEY_X, 0}, {KEY_Z, 1}, {KEY_Y, 2}};
    if (kind_ != Kind::Amount)
        for (const auto& [key, a] : kAxisKeys)
            if (keys::pressed(key)) {
                const bool planar = keys::shift();
                if (axis_ == a && planar_ == planar) axis_ = -1;
                else axis_ = a, planar_ = planar;
                along_.reset();
            }
    for (int d = 0; d < 10; ++d)
        if (keys::pressed(KEY_ZERO + d) || keys::pressed(KEY_KP_0 + d)) typed_ += static_cast<char>('0' + d);
    if ((keys::pressed(KEY_PERIOD) || keys::pressed(KEY_KP_DECIMAL)) && typed_.find('.') == std::string::npos) typed_ += '.';
    if (keys::pressed(KEY_MINUS) || keys::pressed(KEY_KP_SUBTRACT)) typed_ = typed_.starts_with('-') ? typed_.substr(1) : "-" + typed_;
    if (keys::pressed(KEY_BACKSPACE) && !typed_.empty()) typed_.pop_back();
    const bool typing = !typed_.empty() && typed_ != "-" && typed_ != "." && typed_ != "-.";
    const float typedValue = typing ? std::strtof(typed_.c_str(), nullptr) : 0.0f;
    const bool snapping = f.snap.on != keys::ctrl();

    const int w = static_cast<int>(f.size.x), h = static_cast<int>(f.size.y);
    const auto screen = [&](Vector3 p) {
        const Vector2 s = GetWorldToScreenEx(p, f.camera, w, h);
        return Vector2{f.origin.x + s.x, f.origin.y + s.y};
    };
    const Vector2 now = mouse(), s0 = screen(pivot_);
    const Vector3 forward = Vector3Normalize(Vector3Subtract(f.camera.target, f.camera.position));
    const auto about = [&](Matrix inner) {
        return MatrixMultiply(MatrixMultiply(MatrixTranslate(-pivot_.x, -pivot_.y, -pivot_.z), inner), MatrixTranslate(pivot_.x, pivot_.y, pivot_.z));
    };
    char shown[96] = "";
    matrix_ = MatrixIdentity();
    if (kind_ == Kind::Grab) {
        Vector3 d{};
        const std::optional<Vector3> dir = axis_ >= 0 && !planar_ ? std::optional{axisVector(axis_)} : along_;
        if (dir) {
            float t = typedValue;
            if (!typing) {
                const Vector2 sd = Vector2Subtract(screen(Vector3Add(pivot_, *dir)), s0);
                t = Vector2DotProduct(Vector2Subtract(now, start_), sd) / std::max(Vector2DotProduct(sd, sd), 1e-3f);
                if (snapping) t = snapTo(t, f.snap.move);
            }
            d = Vector3Scale(*dir, t);
            std::snprintf(shown, sizeof shown, "%.3f m along %s", t, axis_ >= 0 ? blenderName(axis_) : "the normal");
        } else if (typing) {
            d = {typedValue, 0, 0}; // Blender: a number with no axis is along X
            std::snprintf(shown, sizeof shown, "%.3f m along X", typedValue);
        } else {
            const Vector3 n = planar_ ? axisVector(axis_) : forward; // the plane it slides in
            const auto onPlane = [&](Vector2 p) {
                const Ray r = GetScreenToWorldRayEx({p.x - f.origin.x, p.y - f.origin.y}, f.camera, w, h);
                const float denom = Vector3DotProduct(r.direction, n);
                const float t = std::fabs(denom) > 1e-6f ? Vector3DotProduct(Vector3Subtract(pivot_, r.position), n) / denom : 0.0f;
                return Vector3Add(r.position, Vector3Scale(r.direction, t));
            };
            d = Vector3Subtract(onPlane(now), onPlane(start_));
            if (snapping) d = {snapTo(d.x, f.snap.move), snapTo(d.y, f.snap.move), snapTo(d.z, f.snap.move)};
            std::snprintf(shown, sizeof shown, "X %.3f  Y %.3f  Z %.3f m", d.x, d.z, d.y); // Blender's names
        }
        matrix_ = MatrixTranslate(d.x, d.y, d.z);
    } else if (kind_ == Kind::Rotate) {
        const Vector3 toCam = Vector3Negate(forward);
        const Vector3 a = axis_ >= 0 ? axisVector(axis_) : toCam;
        float deg = typedValue;
        if (!typing) {
            const float turned = std::atan2(now.y - s0.y, now.x - s0.x) - std::atan2(start_.y - s0.y, start_.x - s0.x);
            deg = std::remainder(-turned * RAD2DEG * (Vector3DotProduct(a, toCam) >= 0.0f ? 1.0f : -1.0f), 360.0f); // follows the mouse round
            if (snapping) deg = snapTo(deg, f.snap.rotate);
        }
        matrix_ = about(MatrixRotate(a, deg * DEG2RAD));
        std::snprintf(shown, sizeof shown, "%.1f deg%s%s", deg, axis_ >= 0 ? " about " : "", axis_ >= 0 ? blenderName(axis_) : "");
    } else if (kind_ == Kind::Scale) {
        float k = typing ? typedValue : Vector2Distance(now, s0) / std::max(Vector2Distance(start_, s0), 1.0f);
        if (!typing && snapping) k = snapTo(k, f.snap.scale);
        Vector3 v{k, k, k};
        if (axis_ >= 0 && !planar_) v = {axis_ == 0 ? k : 1.0f, axis_ == 1 ? k : 1.0f, axis_ == 2 ? k : 1.0f};
        else if (axis_ >= 0) (axis_ == 0 ? v.x : axis_ == 1 ? v.y : v.z) = 1.0f;
        matrix_ = about(MatrixScale(v.x, v.y, v.z));
        std::snprintf(shown, sizeof shown, "x %.3f%s%s", k, axis_ >= 0 ? (planar_ ? " except " : " along ") : "", axis_ >= 0 ? blenderName(axis_) : "");
    } else {
        float a = typing ? typedValue : 1.0f - Vector2Distance(now, s0) / std::max(Vector2Distance(start_, s0), 1.0f);
        a = std::clamp(a, 0.0f, 0.99f);
        if (!typing && snapping) a = snapTo(a, 0.05f);
        amount_ = a;
        std::snprintf(shown, sizeof shown, "%.0f%% in", a * 100.0f);
    }
    shown_ = shown;
    if (keys::pressed(KEY_ENTER) || keys::pressed(KEY_KP_ENTER) || ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return Result::Confirmed;
    if (keys::pressed(KEY_ESCAPE) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) return Result::Cancelled;
    return Result::Running;
}

std::string TransformModal::status() const {
    static constexpr const char* kName[]{"", "Move", "Rotate", "Scale", "Inset"};
    std::string line = std::string(kName[static_cast<int>(kind_)]) + ": " + shown_;
    if (!typed_.empty()) line += "  [" + typed_ + "]";
    line += kind_ == Kind::Amount ? "   mouse in/out or type (0-1)" : "   X/Y/Z lock an axis (Z is up; Shift+: the other two), type a number, Ctrl snaps";
    return line + ", Enter/click confirms, Esc/right-click cancels";
}

void TransformModal::drawWorld() const {
    if (!active() || axis_ < 0) return;
    const Vector3 a = Vector3Scale(axisVector(axis_), 1000.0f);
    if (!planar_) return DrawLine3D(Vector3Subtract(pivot_, a), Vector3Add(pivot_, a), axisColor(axis_));
    for (int o = 0; o < 3; ++o) // planar: the two other axes
        if (o != axis_) {
            const Vector3 b = Vector3Scale(axisVector(o), 1000.0f);
            DrawLine3D(Vector3Subtract(pivot_, b), Vector3Add(pivot_, b), axisColor(o));
        }
}

bool EntityMove::begin(eng::Scene& scene, std::span<const entt::entity> selection, Vector3& pivot) {
    auto& reg = scene.registry();
    base.clear();
    pivot = {};
    for (const entt::entity e : selection) {
        if (!reg.valid(e) || !reg.all_of<eng::TransformComponent>(e)) continue;
        if (std::ranges::any_of(selection, [&](entt::entity o) { return o != e && reg.valid(o) && eng::hierarchy::isAncestor(reg, o, e); }))
            continue; // comes along with its selected parent
        base.emplace_back(e, eng::hierarchy::worldMatrix(reg, e));
        pivot = Vector3Add(pivot, eng::hierarchy::worldPose(reg, e).position);
    }
    if (base.empty()) return false;
    pivot = Vector3Scale(pivot, 1.0f / static_cast<float>(base.size()));
    return true;
}

void EntityMove::apply(eng::Scene& scene, const Matrix& world) const {
    for (const auto& [e, m] : base)
        if (scene.registry().valid(e)) eng::hierarchy::setWorldMatrix(scene.registry(), e, MatrixMultiply(m, world));
}

void EntityMove::finish(eng::Scene& scene, bool confirm) const {
    auto& reg = scene.registry();
    for (const auto& [e, m] : base) {
        if (!reg.valid(e)) continue;
        if (!confirm) eng::hierarchy::setWorldMatrix(reg, e, m);
        if (reg.all_of<eng::RigidBody>(e) || reg.all_of<eng::Collider>(e)) scene.invalidateBody(e);
    }
}

} // namespace editor
