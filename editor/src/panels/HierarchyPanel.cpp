#include "panels/Panels.hpp"
#include <engine/core/Platform.hpp>

#include "EditActions.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <unordered_map>
#include <vector>

#include <imgui.h>

#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>

namespace panels {

namespace {

using namespace eng;

constexpr const char* kEntityPayload = "ENGINE_ENTITY"; // data: entt::entity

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
    if (ImGui::Begin("Hierarchy", open)) hierarchyContents(ctx);
    ImGui::End();
}

void hierarchyContents(EditorContext& ctx) {
    auto& reg = ctx.scene.registry();
    enum class Action { None, Copy, Duplicate, Delete } action = Action::None;
    std::pair<entt::entity, entt::entity> reparent{entt::null, entt::null}; // child, new parent
    bool doReparent = false;

    // One pass to find everyone's children (the tree is drawn from this, not by scanning per node).
    std::unordered_map<entt::entity, std::vector<entt::entity>> children;
    std::vector<entt::entity> roots;
    for (auto [e, tag] : reg.view<const Tag>().each()) {
        const entt::entity p = hierarchy::parentOf(reg, e);
        (p == entt::null ? roots : children[p]).push_back(e);
    }
    const auto byId = [](entt::entity e) { return entt::to_integral(e); };
    std::ranges::sort(roots, {}, byId);
    for (auto& [p, list] : children) std::ranges::sort(list, {}, byId);

    // Drag an entity onto another to attach it; onto empty space to detach.
    const auto acceptEntity = [&](entt::entity target) {
        if (!ImGui::BeginDragDropTarget()) return;
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(kEntityPayload)) {
            reparent = {*static_cast<const entt::entity*>(pl->Data), target};
            doReparent = true;
        }
        ImGui::EndDragDropTarget();
    };

    const std::function<void(entt::entity)> node = [&](entt::entity e) {
        const auto& tag = reg.get<Tag>(e);
        const auto it = children.find(e);
        const bool leaf = it == children.end();
        ImGui::PushID(static_cast<int>(entt::to_integral(e)));
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen |
                                   ImGuiTreeNodeFlags_DrawLinesToNodes;
        if (leaf) flags |= ImGuiTreeNodeFlags_Leaf;
        if (e == ctx.selected) flags |= ImGuiTreeNodeFlags_Selected;
        if (ctx.scene.registry().valid(ctx.selected) && hierarchy::isAncestor(reg, e, ctx.selected)) ImGui::SetNextItemOpen(true, ImGuiCond_Once);
        const char* icon = reg.all_of<Script>(e) ? "[S] " : reg.all_of<CameraComponent>(e) ? "[C] " : "";
        const bool opened = ImGui::TreeNodeEx("##node", flags, "%s%s", icon, tag.name.c_str());
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) ctx.selected = e;

        if (ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload(kEntityPayload, &e, sizeof e);
            ImGui::Text("Attach %s to...", tag.name.c_str());
            ImGui::EndDragDropSource();
        }
        acceptEntity(e);

        if (ImGui::BeginPopupContextItem()) {
            ctx.selected = e;
            if (ImGui::MenuItem("Copy", "Ctrl+C")) action = Action::Copy;
            if (ImGui::MenuItem("Duplicate", "Ctrl+D")) action = Action::Duplicate;
            if (ImGui::MenuItem("Detach from Parent", nullptr, false, hierarchy::parentOf(reg, e) != entt::null)) {
                reparent = {e, entt::null};
                doReparent = true;
            }
            const size_t count = hierarchy::subtree(reg, e).size();
            if (ImGui::MenuItem(count > 1 ? "Save as Prefab (with children)" : "Save as Prefab")) {
                const auto file = ctx.prefabDir / (fileSafe(tag.name) + ".prefab.json");
                if (scene_io::savePrefab(ctx.scene, e, file)) TraceLog(LOG_INFO, "EDITOR: saved prefab %s (%zu entities)", eng::utf8(file).c_str(), count);
            }
            ImGui::Separator();
            if (ImGui::MenuItem(count > 1 ? "Delete (with children)" : "Delete", "Del")) action = Action::Delete;
            ImGui::EndPopup();
        }
        if (opened) {
            if (!leaf)
                for (const entt::entity c : it->second) node(c);
            ImGui::TreePop();
        }
        ImGui::PopID();
    };
    for (const entt::entity e : roots) node(e);

    // The rest of the panel: drop here to detach, right-click to create.
    const ImVec2 rest = ImGui::GetContentRegionAvail();
    ImGui::InvisibleButton("##empty", {std::max(rest.x, 1.0f), std::max(rest.y, ImGui::GetFrameHeight())});
    if (ImGui::IsItemClicked()) ctx.selected = entt::null;
    acceptEntity(entt::null);
    ImGui::SetItemTooltip("Drop here to detach. Drag an entity onto another to attach it (e.g. a camera onto the player).");

    if (ImGui::BeginPopupContextWindow("##create", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        createMenu(ctx);
        ImGui::EndPopup();
    }

    // Deferred: never add or destroy entities while iterating the view.
    if (doReparent && reg.valid(reparent.first)) {
        if (hierarchy::attach(reg, reparent.first, reparent.second)) {
            if (reg.all_of<PhysicsBody>(reparent.first)) ctx.scene.invalidateBody(reparent.first);
            ctx.selected = reparent.first;
            ctx.actions->commit();
        } else {
            TraceLog(LOG_WARNING, "EDITOR: can't attach an entity to itself or to something attached under it");
        }
    }
    switch (action) {
    case Action::Copy: ctx.actions->copy(); break;
    case Action::Duplicate: ctx.actions->duplicate(); break;
    case Action::Delete: ctx.actions->remove(); break;
    case Action::None: break;
    }
}

} // namespace panels
