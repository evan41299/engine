#include "panels/Panels.hpp"

#include "EditActions.hpp"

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
    const entt::entity before = ctx.selected;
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
    if (ctx.selected != before) ctx.actions->commit();
}

std::string fileSafe(std::string_view name) {
    std::string r;
    for (const char c : name) r += (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') ? c : '_';
    return r.empty() ? "Prefab" : r;
}

} // namespace

void hierarchy(EditorContext& ctx, bool* open) {
    if (!*open) return;
    if (!ImGui::Begin("Hierarchy", open)) return ImGui::End();

    auto& reg = ctx.scene.registry();
    enum class Action { None, Copy, Duplicate, Delete } action = Action::None;

    for (auto [e, tag] : reg.view<const Tag>().each()) {
        ImGui::PushID(static_cast<int>(entt::to_integral(e)));
        const char* icon = reg.all_of<Script>(e) ? "[S] " : reg.all_of<CameraComponent>(e) ? "[C] " : "";
        if (ImGui::Selectable((icon + tag.name).c_str(), e == ctx.selected)) ctx.selected = e;
        if (ImGui::BeginPopupContextItem()) {
            ctx.selected = e;
            if (ImGui::MenuItem("Copy", "Ctrl+C")) action = Action::Copy;
            if (ImGui::MenuItem("Duplicate", "Ctrl+D")) action = Action::Duplicate;
            if (ImGui::MenuItem("Save as Prefab")) {
                const auto file = ctx.prefabDir / (fileSafe(tag.name) + ".prefab.json");
                if (scene_io::savePrefab(ctx.scene, e, file)) TraceLog(LOG_INFO, "EDITOR: saved prefab %s", file.c_str());
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Delete", "Del")) action = Action::Delete;
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }

    if (ImGui::BeginPopupContextWindow("##create", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        createMenu(ctx);
        ImGui::EndPopup();
    }

    // Deferred: never add or destroy entities while iterating the view.
    switch (action) {
    case Action::Copy: ctx.actions->copy(); break;
    case Action::Duplicate: ctx.actions->duplicate(); break;
    case Action::Delete: ctx.actions->remove(); break;
    case Action::None: break;
    }
    ImGui::End();
}

} // namespace panels
