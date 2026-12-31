#include "PreviewWorld.hpp"

#include <algorithm>
#include <cmath>

#include <engine/project/Project.hpp>
#include <engine/render/RenderPipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>

#include "RenderImage.hpp"
#include "panels/Panels.hpp"

#include <raymath.h>

namespace editor {

using namespace eng;

PreviewWorld::PreviewWorld(EditorContext& ctx) : scene_(std::make_unique<Scene>(ctx.scene.assets())) {
    auto& reg = scene_->registry();
    floor_ = scene_->create("Floor");
    auto& t = reg.get<TransformComponent>(floor_);
    t.position = {0, -0.5f, 0}, t.scale = {40, 1, 40};
    auto& mr = reg.emplace<MeshRenderer>(floor_);
    mr.model = ctx.scene.assets().model("builtin:cube"), mr.tint = {150, 150, 146, 255};
    reg.emplace<Collider>(floor_);
    reg.emplace<RigidBody>(floor_).type = BodyType::Static;
    if (ctx.materials) {
        pipeline_ = std::make_unique<RenderPipeline>(*ctx.materials);
        pipeline_->configure(ctx.projectSettings ? *ctx.projectSettings : ProjectSettings{});
    }
}

PreviewWorld::~PreviewWorld() = default;

ImVec2 PreviewWorld::View::onScreen(Vector3 p) const {
    const Vector2 s = GetWorldToScreenEx(p, camera, width, height);
    return {at.x + s.x, at.y + s.y};
}

void PreviewWorld::frame(Vector3 at, float radius) {
    focus = at;
    distance = std::clamp(radius * 3.2f, 1.0f, 80.0f);
}

PreviewWorld::View PreviewWorld::draw(ImVec2 size) {
    View v;
    v.at = ImGui::GetCursorScreenPos();
    if (!pipeline_ || size.x < 16 || size.y < 16) {
        ImGui::Dummy(size);
        return v;
    }
    const Vector3 eye = Vector3Add(focus, Vector3Scale({std::cos(pitch) * std::sin(yaw), std::sin(pitch), std::cos(pitch) * std::cos(yaw)}, distance));
    v.camera = {eye, focus, {0, 1, 0}, fovy, CAMERA_PERSPECTIVE};
    v.width = static_cast<int>(size.x), v.height = static_cast<int>(size.y);
    renderImage(pipeline_->render(*scene_, 1.0f, v.camera, v.width, v.height), size);
    v.hovered = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();
    v.ray = GetScreenToWorldRayEx({io.MousePos.x - v.at.x, io.MousePos.y - v.at.y}, v.camera, v.width, v.height);
    if (!v.hovered) return v;
    if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f) || ImGui::IsMouseDragging(ImGuiMouseButton_Right, 1.0f)) {
        yaw -= io.MouseDelta.x * 0.01f;
        pitch = std::clamp(pitch + io.MouseDelta.y * 0.01f, -0.2f, 1.45f);
    }
    if (io.MouseWheel != 0.0f) distance = std::clamp(distance * std::pow(0.88f, io.MouseWheel), 0.3f, 80.0f);
    v.clicked = ImGui::IsMouseReleased(ImGuiMouseButton_Left) && io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < 9.0f;
    return v;
}

} // namespace editor
