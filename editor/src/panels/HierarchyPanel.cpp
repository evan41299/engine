#include "panels/Panels.hpp"

#include <imgui.h>

#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>

namespace panels {

namespace {

entt::entity spawnPrimitive(eng::Scene& scene, const char* name, std::string_view model, eng::ColliderShape shape) {
    const entt::entity e = scene.create(name);
    auto& reg = scene.registry();
    reg.get<eng::TransformComponent>(e).position = {0, 5, 0};
    reg.emplace<eng::MeshRenderer>(e, scene.assets().model(model));
    reg.emplace<eng::RigidBody>(e);
    reg.emplace<eng::Collider>(e, shape);
    return e;
}

void createMenu(eng::Scene& scene, entt::entity& selected) {
    if (ImGui::MenuItem("Empty Entity")) selected = scene.create();
    if (ImGui::MenuItem("Cube")) selected = spawnPrimitive(scene, "Cube", "builtin:cube", eng::ColliderShape::Box);
    if (ImGui::MenuItem("Sphere")) selected = spawnPrimitive(scene, "Sphere", "builtin:sphere", eng::ColliderShape::Sphere);
}

} // namespace

void hierarchy(eng::Scene& scene, entt::entity& selected) {
    if (!ImGui::Begin("Hierarchy")) return ImGui::End();

    auto& reg = scene.registry();
    entt::entity toDelete = entt::null;

    for (auto [e, tag] : reg.view<const eng::Tag>().each()) {
        ImGui::PushID(static_cast<int>(entt::to_integral(e)));
        if (ImGui::Selectable(tag.name.c_str(), e == selected)) selected = e;
        if (ImGui::BeginPopupContextItem()) {
            if (ImGui::MenuItem("Delete")) toDelete = e;
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }

    if (ImGui::BeginPopupContextWindow("##create", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        createMenu(scene, selected);
        ImGui::EndPopup();
    }
    if (ImGui::IsWindowFocused() && selected != entt::null && ImGui::IsKeyPressed(ImGuiKey_Delete)) toDelete = selected;

    if (toDelete != entt::null) { // deferred: never destroy while iterating the view
        if (toDelete == selected) selected = entt::null;
        scene.destroy(toDelete);
    }
    ImGui::End();
}

} // namespace panels
