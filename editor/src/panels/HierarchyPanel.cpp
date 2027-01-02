#include "panels/Panels.hpp"
#include "../Hiding.hpp"

#include "Assets.hpp"
#include "EditActions.hpp"
#include "PlayChanges.hpp"

#include <algorithm>
#include <cctype>
#include <functional>
#include <span>
#include <unordered_map>
#include <vector>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <engine/core/Platform.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/render/Clouds.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/Spline.hpp>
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
    const entt::entity before = ctx.selection.primary();
    if (ImGui::MenuItem("Empty Entity")) ctx.selection.set(scene.create());
    if (ImGui::MenuItem("Cube")) ctx.selection.set(spawnPrimitive(scene, "Cube", "builtin:cube", ColliderShape::Box));
    if (ImGui::MenuItem("Sphere")) ctx.selection.set(spawnPrimitive(scene, "Sphere", "builtin:sphere", ColliderShape::Sphere));
    if (ImGui::MenuItem("Sprite")) { // a camera-facing quad with the masked Sprite material
        const entt::entity e = scene.create("Sprite");
        scene.registry().get<TransformComponent>(e).position = {0, 1, 0};
        MeshRenderer& mr = scene.registry().emplace<MeshRenderer>(e, scene.assets().model("builtin:quad"));
        mr.material = "engine:materials/Sprite.material.glsl";
        mr.castShadow = false;
        ctx.selection.set(e);
    }
    ImGui::SetItemTooltip("A picture that always faces the camera (engine:materials/Sprite.material.glsl on a quad)");
    if (ImGui::MenuItem("Particle Emitter")) {
        const entt::entity e = scene.create("Particles");
        scene.registry().get<TransformComponent>(e).position = {0, 0.5f, 0};
        scene.registry().emplace<ParticleEmitter>(e);
        ctx.selection.set(e);
    }
    ImGui::SetItemTooltip("Sprays glowing particles upward; everything is set on its ParticleEmitter component");
    if (ImGui::MenuItem("Cloud Bank")) { // a spline with a CloudBank following it, up where clouds go
        const entt::entity e = scene.create("Cloud Bank");
        scene.registry().get<TransformComponent>(e).position = {0, 60, 0};
        scene.registry().emplace<Spline>(e);
        scene.registry().emplace<CloudBank>(e);
        if (!scene.world().clouds.enabled) scene.world().clouds.enabled = true, scene.world().clouds.layerCount = 0; // banks need the clouds on
        ctx.selection.set(e);
    }
    ImGui::SetItemTooltip("A bank of volumetric cloud along a spline: click its points to move them, Ctrl+click to add one.\n"
                          "Turns on World Settings > Volumetric Clouds (without the sky layer) if they were off");
    if (ImGui::MenuItem("Storm Cloud")) { // a hero cumulonimbus: one tall CloudBank with an anvil, out in the distance
        const entt::entity e = scene.create("Storm Cloud");
        scene.registry().get<TransformComponent>(e).position = {0, 3000, -9000};
        scene.registry().emplace<CloudBank>(e, CloudBank{.width = 3500.0f, .height = 7000.0f, .density = 2.0f, .fill = 0.9f, .detail = 0.3f,
                                                        .flatBase = 0.8f, .anvil = 0.85f, .rain = 0.8f});
        if (!scene.world().clouds.enabled) scene.world().clouds.enabled = true, scene.world().clouds.layerCount = 0;
        ctx.selection.set(e);
    }
    ImGui::SetItemTooltip("A towering thunderstorm with a spreading anvil top, 9 km out (a CloudBank: move it, scale it,\n"
                          "or add a Spline for a whole squall line). Turns on Volumetric Clouds if they were off");
    if (ImGui::MenuItem("Camera")) {
        ctx.selection.set(scene.create("Camera"));
        auto& t = scene.registry().get<TransformComponent>(ctx.selection.primary());
        t.position = {0, 6, 14};
        t.rotation = QuaternionFromEuler(-20.0f * DEG2RAD, 0, 0);
        scene.registry().emplace<CameraComponent>(ctx.selection.primary());
    }
    if (ctx.selection.primary() != before) ctx.actions->commit();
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

namespace {
/// The row's eye (Unreal's Outliner): open = shown in the editor's view, shut = hidden (H). Drawn, no icon font.
bool eyeButton(bool hidden) {
    const float h = ImGui::GetTextLineHeight();
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - h * 1.4f);
    const bool clicked = ImGui::InvisibleButton("##eye", {h * 1.3f, h});
    const bool hovered = ImGui::IsItemHovered();
    ImGui::SetItemTooltip(hidden ? "Hidden in the editor: click (or H) to show" : "Hide in the editor (H; Ctrl+H shows everything)");
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const ImVec2 c{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
    const float w = (b.x - a.x) * 0.42f, t = h * 0.28f;
    const ImU32 col = ImGui::GetColorU32(hidden ? ImGuiCol_TextDisabled : hovered ? ImGuiCol_Text : ImGuiCol_TextDisabled, hidden || hovered ? 1.0f : 0.6f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddBezierQuadratic({c.x - w, c.y}, {c.x, c.y + (hidden ? t * 1.2f : t * 1.6f)}, {c.x + w, c.y}, col, 1.4f); // lower lid
    if (!hidden) {
        dl->AddBezierQuadratic({c.x - w, c.y}, {c.x, c.y - t * 1.6f}, {c.x + w, c.y}, col, 1.4f); // upper lid
        dl->AddCircleFilled(c, t * 0.55f, col);
    }
    return clicked;
}
} // namespace

void hierarchyContents(EditorContext& ctx) {
    auto& reg = ctx.scene.registry();
    Selection& sel = ctx.selection;
    sel.prune(reg);
    enum class Action { None, Copy, Duplicate, Group, Delete } action = Action::None;
    std::vector<entt::entity> attachList; // entities dropped onto...
    entt::entity attachTo = entt::null;   // ...this one (null: detach)
    bool doAttach = false;
    std::vector<entt::entity> order; // rows top to bottom, for Shift+click ranges
    entt::entity clicked = entt::null;
    bool clickedShift = false, clickedCtrl = false;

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
    const auto selectionRoots = [&] {
        return sel.roots([&](entt::entity a, entt::entity e) { return hierarchy::isAncestor(reg, a, e); });
    };

    // Drag entities onto another to attach them; onto empty space to detach.
    const auto acceptEntity = [&](entt::entity target) {
        if (!ImGui::BeginDragDropTarget()) return;
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(kEntityPayload)) {
            const auto* list = static_cast<const entt::entity*>(pl->Data);
            attachList.assign(list, list + pl->DataSize / static_cast<int>(sizeof(entt::entity)));
            attachTo = target;
            doAttach = true;
        }
        ImGui::EndDragDropTarget();
    };

    static std::string renameText;
    static entt::entity renameFor = entt::null;
    // Something newly selected (the viewport, the Sequencer, the palette): its row opens up (its parents expand) and
    // scrolls into view, once, as Unreal's Outliner does.
    static entt::entity revealed = entt::null;
    const entt::entity primary = reg.valid(sel.primary()) ? sel.primary() : entt::null;
    const bool reveal = primary != revealed && primary != entt::null;
    const std::function<void(entt::entity)> node = [&](entt::entity e) {
        auto& tag = reg.get<Tag>(e);
        const auto it = children.find(e);
        const bool leaf = it == children.end();
        order.push_back(e);
        ImGui::PushID(static_cast<int>(entt::to_integral(e)));
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DefaultOpen |
                                   ImGuiTreeNodeFlags_DrawLinesToNodes | ImGuiTreeNodeFlags_AllowOverlap; // the eye sits on the row
        if (leaf) flags |= ImGuiTreeNodeFlags_Leaf;
        if (sel.contains(e)) flags |= ImGuiTreeNodeFlags_Selected;
        if (primary != entt::null && e != primary && hierarchy::isAncestor(reg, e, primary)) ImGui::SetNextItemOpen(true, reveal ? ImGuiCond_Always : ImGuiCond_Once);
        const char* icon = reg.all_of<Script>(e) ? "[S] " : reg.all_of<CameraComponent>(e) ? "[C] " : "";
        const bool renaming = ctx.renaming == e;
        const bool hidden = editor::isHidden(ctx, e);
        if (hidden) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        const bool opened = renaming ? ImGui::TreeNodeEx("##node", flags, "%s", icon) : ImGui::TreeNodeEx("##node", flags, "%s%s", icon, tag.name.c_str());
        if (hidden) ImGui::PopStyleColor();
        if (reveal && e == primary && !ImGui::IsItemVisible()) ImGui::SetScrollHereY(0.4f);
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
            // A plain click on a selected row waits for the release: it may be the start of dragging them all.
            if (io.KeyCtrl || io.KeyShift || !sel.contains(e)) clicked = e, clickedShift = io.KeyShift, clickedCtrl = io.KeyCtrl;
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && io.MouseDragMaxDistanceSqr[0] < io.MouseDragThreshold * io.MouseDragThreshold &&
            !io.KeyCtrl && !io.KeyShift && sel.contains(e) && sel.size() > 1 && !ImGui::IsItemToggledOpen())
            clicked = e;
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) ctx.renaming = e;

        if (ImGui::BeginDragDropSource()) {
            std::vector<entt::entity> dragged = sel.contains(e) ? selectionRoots() : std::vector<entt::entity>{e};
            ImGui::SetDragDropPayload(kEntityPayload, dragged.data(), dragged.size() * sizeof(entt::entity));
            if (dragged.size() > 1) ImGui::Text("Attach %zu entities to...", dragged.size());
            else ImGui::Text("Attach %s to...", tag.name.c_str());
            ImGui::EndDragDropSource();
        }
        acceptEntity(e);
        if (!renaming && eyeButton(hidden)) editor::setHidden(ctx, std::span(&e, 1), !hidden);

        if (ImGui::BeginPopupContextItem()) {
            if (!sel.contains(e)) sel.set(e); // right-click outside the selection: just this one
            const bool many = sel.size() > 1;
            if (ImGui::MenuItem("Rename", "F2", false, !many)) ctx.renaming = e;
            if (ImGui::MenuItem("Copy", "Ctrl+C")) action = Action::Copy;
            if (ImGui::MenuItem("Duplicate", "Ctrl+D")) action = Action::Duplicate;
            if (ImGui::MenuItem("Group", "Ctrl+G")) action = Action::Group;
            ImGui::SetItemTooltip("Attach the selection under a new empty entity at its centre");
            const auto list = selectionRoots();
            if (ImGui::MenuItem("Detach from Parent", nullptr, false,
                                std::ranges::any_of(list, [&](entt::entity x) { return hierarchy::parentOf(reg, x) != entt::null; }))) {
                attachList = list;
                attachTo = entt::null;
                doAttach = true;
            }
            const size_t count = hierarchy::subtree(reg, e).size();
            if (ImGui::MenuItem(count > 1 ? "Save as Prefab (with children)" : "Save as Prefab", nullptr, false, !many)) {
                const auto file = ctx.prefabDir / (fileSafe(tag.name) + ".prefab.json");
                if (scene_io::savePrefab(ctx.scene, e, file)) TraceLog(LOG_INFO, "EDITOR: saved prefab %s (%zu entities)", eng::utf8(file).c_str(), count);
            }
            ImGui::Separator();
            const char* del = many ? "Delete Selected" : count > 1 ? "Delete (with children)" : "Delete";
            if (ImGui::MenuItem(del, "Del")) action = Action::Delete;
            ImGui::EndPopup();
        }
        if (renaming) { // F2 / double-click: type the new name in place; Enter or clicking away keeps it, Esc doesn't
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (renameFor != e) {
                renameFor = e;
                renameText = tag.name;
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::InputText("##rename", &renameText, ImGuiInputTextFlags_AutoSelectAll);
            if (ImGui::IsItemDeactivated()) {
                if (!ImGui::IsKeyPressed(ImGuiKey_Escape) && !renameText.empty() && renameText != tag.name) {
                    tag.name = renameText;
                    editor::noteEdit(e, Tag::kName);
                    ctx.actions->commit();
                }
                ctx.renaming = renameFor = entt::null;
            }
        }
        if (opened) {
            if (!leaf)
                for (const entt::entity c : it->second) node(c);
            ImGui::TreePop();
        }
        ImGui::PopID();
    };
    for (const entt::entity e : roots) node(e);
    if (reveal) revealed = primary;
    if (ctx.renaming != entt::null && std::ranges::find(order, ctx.renaming) == order.end()) ctx.renaming = renameFor = entt::null; // gone

    // Clicks: Ctrl toggles, Shift selects the rows between (Ctrl+Shift adds them), otherwise just it.
    if (clicked != entt::null) {
        if (clickedShift && sel.primary() != entt::null) {
            const auto a = std::ranges::find(order, sel.primary()), b = std::ranges::find(order, clicked);
            if (a != order.end() && b != order.end()) {
                if (!clickedCtrl) sel.clear();
                const auto [lo, hi] = std::minmax(a, b);
                for (auto r = lo; r <= hi; ++r) sel.add(*r);
                sel.add(clicked); // stays the primary
            }
        } else if (clickedCtrl) {
            sel.toggle(clicked);
        } else {
            sel.set(clicked);
        }
    }

    // The rest of the panel: drop here to detach, click to select nothing, right-click to create.
    const ImVec2 rest = ImGui::GetContentRegionAvail();
    ImGui::InvisibleButton("##empty", {std::max(rest.x, 1.0f), std::max(rest.y, ImGui::GetFrameHeight())});
    if (ImGui::IsItemClicked()) sel.clear();
    acceptEntity(entt::null);
    ImGui::SetItemTooltip("Drop here to detach. Drag an entity onto another to attach it (e.g. a camera onto the player).\n"
                          "Ctrl+click adds or removes, Shift+click selects a range. F2 or double-click renames.");

    if (ImGui::BeginPopupContextWindow("##create", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
        createMenu(ctx);
        ImGui::EndPopup();
    }

    // Deferred: never add or destroy entities while iterating the view.
    if (doAttach) {
        bool any = false, refused = false;
        for (const entt::entity e : attachList) {
            if (!reg.valid(e) || e == attachTo) continue;
            if (hierarchy::attach(reg, e, attachTo)) {
                if (reg.all_of<PhysicsBody>(e)) ctx.scene.invalidateBody(e);
                any = true;
            } else {
                refused = true;
            }
        }
        if (refused) TraceLog(LOG_WARNING, "EDITOR: can't attach an entity to itself or to something attached under it");
        if (any) {
            sel.setAll(attachList);
            ctx.actions->commit();
        }
    }
    switch (action) {
    case Action::Copy: ctx.actions->copy(); break;
    case Action::Duplicate: ctx.actions->duplicate(); break;
    case Action::Group: ctx.actions->group(); break;
    case Action::Delete: ctx.actions->remove(); break;
    case Action::None: break;
    }
}

} // namespace panels
