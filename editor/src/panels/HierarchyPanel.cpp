#include "panels/Panels.hpp"

#include <cctype>

#include <imgui.h>

#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>

namespace panels {

namespace {

using namespace eng;

entt::entity spawnPrimitive(Scene& scene, const char* name, std::string_view model, ColliderShape shape) {
    const entt::entity e = scene.create(name);
    auto& reg = scene.registry();
    reg.get<TransformComponent>(e).position = {0, 5, 0};
    reg.emplace<MeshRenderer>(e, scene.assets().model(model));
    reg.emplace<RigidBody>(e);
    reg.emplace<Collider>(e, shape);
    return e;
}

void createMenu(EditorContext& ctx) {
    Scene& scene = ctx.scene;
    if (ImGui::MenuItem("Empty Entity")) ctx.selected = scene.create();
    if (ImGui::MenuItem("Cube")) ctx.selected = spawnPrimitive(scene, "Cube", "builtin:cube", ColliderShape::Box);
    if (ImGui::MenuItem("Sphere")) ctx.selected = spawnPrimitive(scene, "Sphere", "builtin:sphere", ColliderShape::Sphere);
    if (ImGui::MenuItem("Camera")) {
        ctx.selected = scene.create("Camera");
        auto& t = scene.registry().get<TransformComponent>(ctx.selected);
        t.position = {0, 6, 14};
        t.rotation = QuaternionFromEuler(-20.0f * DEG2RAD, 0, 0);
        scene.registry().emplace<CameraComponent>(ctx.selected);
    }
}

std::string fileSafe(std::string_view name) {
    std::string r;
    for (const char c : name) r += (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') ? c : '_';
    return r.empty() ? "Prefab" : r;
}

} // namespace

void hierarchy(EditorContext& ctx) {
    if (!ImGui::Begin("Hierarchy")) return ImGui::End();

    auto& reg = ctx.scene.registry();
    entt::entity toDelete = entt::null;

    for (auto [e, tag] : reg.view<const Tag>().each()) {
        ImGui::PushID(static_cast<int>(entt::to_integral(e)));
        const char* icon = reg.all_of<Script>(e) ? "[S] " : reg.all_of<CameraComponent>(e) ? "[C] " : "";
        if (ImGui::Selectable((icon + tag.name).c_str(), e == ctx.selected)) ctx.selected = e;
        if (ImGui::BeginPopupContextItem()) {
            ctx.selected = e;
            if (ImGui::MenuItem("Save as Prefab")) {
                const auto file = ctx.prefabDir / (fileSafe(tag.name) + ".prefab.json");
                if (scene_io::savePrefab(ctx.scene, e, file)) TraceLog(LOG_INFO, "EDITOR: saved prefab %s", file.c_str());
            }
            if (ImGui::MenuItem("Delete")) toDelete = e;
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }

    if (ImGui::BeginPopupContextWindow("##create", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        createMenu(ctx);
        ImGui::EndPopup();
    }
    if (ImGui::IsWindowFocused() && ctx.selected != entt::null && ImGui::IsKeyPressed(ImGuiKey_Delete)) toDelete = ctx.selected;

    if (toDelete != entt::null) { // deferred: never destroy while iterating the view
        if (toDelete == ctx.selected) ctx.selected = entt::null;
        ctx.scene.destroy(toDelete);
    }
    ImGui::End();
}

} // namespace panels
