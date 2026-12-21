#include "EditActions.hpp"

#include <algorithm>

#include <raylib.h>
#include <raymath.h>

#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/script/ScriptSystem.hpp>

#include "panels/Panels.hpp"

using namespace eng;


bool EditActions::editing() const { return !ctx_.scene.simulating(); }

void EditActions::reset(bool saved) {
    undo_.clear();
    redo_.clear();
    if (afterRestore) afterRestore(); // a new / loaded scene: what it holds is its own
    current_ = scene_io::toJson(ctx_.scene);
    saved_ = saved ? current_ : std::string{};
}

void EditActions::markSaved() { saved_ = current_; }

void EditActions::commit() {
    if (!editing()) return;
    if (beforeSnapshot) beforeSnapshot();
    std::string state = scene_io::toJson(ctx_.scene);
    if (afterSnapshot) afterSnapshot();
    if (state == current_) return;
    undo_.push_back(std::move(current_));
    if (undo_.size() > kMaxSteps) undo_.erase(undo_.begin());
    current_ = std::move(state);
    redo_.clear();
}

bool EditActions::canUndo() const noexcept { return !undo_.empty() && !ctx_.scene.simulating(); }
bool EditActions::canRedo() const noexcept { return !redo_.empty() && !ctx_.scene.simulating(); }

void EditActions::undo() {
    if (!canUndo()) return;
    commit(); // an edit still in flight becomes its own step first
    redo_.push_back(std::move(current_));
    current_ = std::move(undo_.back());
    undo_.pop_back();
    restore(current_);
}

void EditActions::redo() {
    if (!canRedo()) return;
    undo_.push_back(std::move(current_));
    current_ = std::move(redo_.back());
    redo_.pop_back();
    restore(current_);
}

void EditActions::restore(const std::string& state) {
    // Handles change on reload, EntityIds don't: the selection follows its ids (primary last).
    std::vector<EntityId> ids;
    for (const entt::entity e : ctx_.selection.all()) ids.push_back(ctx_.scene.idOf(e));
    scene_io::fromJson(ctx_.scene, state);
    if (afterRestore) afterRestore();
    ctx_.selection.clear();
    for (const EntityId id : ids) ctx_.selection.add(ctx_.scene.find(id));
    ctx_.scripts.validate(ctx_.scene);
}

std::vector<entt::entity> EditActions::roots() const {
    const auto& reg = ctx_.scene.registry();
    return ctx_.selection.roots([&](entt::entity a, entt::entity e) { return reg.valid(a) && reg.valid(e) && hierarchy::isAncestor(reg, a, e); });
}

bool EditActions::hasSelection() const {
    const auto& reg = ctx_.scene.registry();
    return std::ranges::any_of(ctx_.selection.all(), [&](entt::entity e) { return reg.valid(e); });
}

void EditActions::copy() {
    if (!hasSelection()) return;
    ctx_.selection.prune(ctx_.scene.registry());
    const auto list = roots();
    SetClipboardText(scene_io::entitiesToJson(ctx_.scene, list).c_str());
}

void EditActions::cut() {
    copy();
    remove();
}

void EditActions::paste() {
    const char* text = GetClipboardText();
    if (!text || *text != '{') return;
    try {
        const auto made = scene_io::instantiateAll(ctx_.scene, text);
        for (const entt::entity e : made)
            if (auto* t = ctx_.scene.registry().try_get<TransformComponent>(e)) t->position.x += 1.0f; // visibly a copy
        ctx_.selection.setAll(made);
        commit();
    } catch (const std::exception&) {
        // Clipboard held text that isn't an entity: nothing to paste.
    }
}

void EditActions::duplicate(bool offset) {
    if (!hasSelection()) return;
    auto& reg = ctx_.scene.registry();
    ctx_.selection.prune(reg);
    std::vector<entt::entity> made;
    for (const entt::entity root : roots()) { // one at a time: each copy keeps its own parent
        const entt::entity copy = scene_io::instantiate(ctx_.scene, scene_io::entityToJson(ctx_.scene, root));
        if (const entt::entity parent = hierarchy::parentOf(reg, root); parent != entt::null) reg.emplace<Parent>(copy, parent); // local pose copied as-is
        if (auto* t = reg.try_get<TransformComponent>(copy); t && offset) t->position.x += 1.0f;
        made.push_back(copy);
    }
    ctx_.selection.setAll(made);
    commit();
}

void EditActions::remove() {
    if (!hasSelection()) return;
    for (const entt::entity e : roots())
        if (ctx_.scene.registry().valid(e)) ctx_.scene.destroy(e);
    ctx_.selection.clear();
    commit();
}

void EditActions::group() {
    if (!hasSelection() || !editing()) return;
    auto& reg = ctx_.scene.registry();
    ctx_.selection.prune(reg);
    const auto list = roots();
    Vector3 centre{};
    for (const entt::entity e : list) centre = Vector3Add(centre, hierarchy::worldPose(reg, e).position);
    centre = Vector3Scale(centre, 1.0f / static_cast<float>(list.size()));
    const entt::entity shared = hierarchy::parentOf(reg, list.front());
    const bool same = std::ranges::all_of(list, [&](entt::entity e) { return hierarchy::parentOf(reg, e) == shared; });
    const entt::entity g = ctx_.scene.create("Group");
    if (same && shared != entt::null) hierarchy::attach(reg, g, shared);
    hierarchy::setWorldPosition(reg, g, centre);
    for (const entt::entity e : list) {
        hierarchy::attach(reg, e, g); // keeps its world pose
        if (reg.all_of<PhysicsBody>(e)) ctx_.scene.invalidateBody(e);
    }
    ctx_.selection.set(g);
    commit();
}
