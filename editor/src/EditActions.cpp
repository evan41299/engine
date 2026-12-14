#include "EditActions.hpp"

#include <algorithm>

#include <raylib.h>

#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/script/ScriptSystem.hpp>

#include "panels/Panels.hpp"

using namespace eng;

namespace {

/// Entities in id order: the order scene_io writes them, so the n-th entity survives a reload.
std::vector<entt::entity> ordered(const entt::registry& reg) {
    auto view = reg.view<const Tag>();
    std::vector<entt::entity> out(view.begin(), view.end());
    std::ranges::sort(out, {}, [](entt::entity e) { return entt::to_integral(e); });
    return out;
}

} // namespace

bool EditActions::editing() const { return !ctx_.scene.simulating(); }

void EditActions::reset(bool saved) {
    undo_.clear();
    redo_.clear();
    current_ = scene_io::toJson(ctx_.scene);
    saved_ = saved ? current_ : std::string{};
}

void EditActions::markSaved() { saved_ = current_; }

void EditActions::commit() {
    if (!editing()) return;
    std::string state = scene_io::toJson(ctx_.scene);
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
    // Entity ids change on reload; keep the selection by position instead.
    const auto before = ordered(ctx_.scene.registry());
    const auto it = std::ranges::find(before, ctx_.selected);
    const auto index = it == before.end() ? std::string::npos : static_cast<size_t>(it - before.begin());

    scene_io::fromJson(ctx_.scene, state);

    const auto after = ordered(ctx_.scene.registry());
    ctx_.selected = index < after.size() ? after[index] : entt::null;
    ctx_.scripts.validate(ctx_.scene);
}

bool EditActions::hasSelection() const { return ctx_.scene.registry().valid(ctx_.selected); }

void EditActions::copy() {
    if (hasSelection()) SetClipboardText(scene_io::entityToJson(ctx_.scene, ctx_.selected).c_str());
}

void EditActions::cut() {
    copy();
    remove();
}

void EditActions::paste() {
    if (const char* text = GetClipboardText(); text && *text == '{') pasteText(text, entt::null);
}

void EditActions::duplicate() {
    if (!hasSelection()) return;
    const entt::entity parent = hierarchy::parentOf(ctx_.scene.registry(), ctx_.selected);
    pasteText(scene_io::entityToJson(ctx_.scene, ctx_.selected), parent); // a copy next to the original
}

void EditActions::pasteText(const std::string& json, entt::entity parent) {
    try {
        const entt::entity e = scene_io::instantiate(ctx_.scene, json);
        if (parent != entt::null) ctx_.scene.registry().emplace<Parent>(e, parent); // local pose copied as-is
        if (auto* t = ctx_.scene.registry().try_get<TransformComponent>(e)) t->position.x += 1.0f; // visibly a copy
        ctx_.selected = e;
        commit();
    } catch (const std::exception&) {
        // Clipboard held text that isn't an entity: nothing to paste.
    }
}

void EditActions::remove() {
    if (!hasSelection()) return;
    ctx_.scene.destroy(ctx_.selected);
    ctx_.selected = entt::null;
    commit();
}
