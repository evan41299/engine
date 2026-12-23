#include "CoopHistory.hpp"

#include <algorithm>
#include <functional>
#include <unordered_map>

#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>

using namespace eng;

namespace editor {

std::string CoopHistory::capture(const Scene& scene, entt::entity root) {
    return scene.registry().valid(root) ? scene_io::entitiesToJson(scene, std::span(&root, 1), -1) : std::string{};
}

EntityEdit CoopHistory::change(const Scene& scene, entt::entity root, std::string before) {
    const entt::entity up = scene.registry().valid(root) ? hierarchy::parentOf(scene.registry(), root) : entt::null;
    return {scene.idOf(root), up != entt::null ? scene.idOf(up) : EntityId{}, std::move(before), capture(scene, root)};
}

entt::entity CoopHistory::apply(Scene& scene, EntityId id, EntityId parent, const std::string& state) {
    if (const entt::entity old = scene.find(id); old != entt::null) scene.destroy(old);
    if (state.empty()) return entt::null;
    const auto made = scene_io::restore(scene, state);
    if (made.empty()) return entt::null;
    auto& reg = scene.registry();
    if (const entt::entity up = parent ? scene.find(parent) : entt::null; up != entt::null) reg.emplace_or_replace<Parent>(made.front(), up); // local pose as saved
    if (scene.simulating())
        for (const entt::entity e : hierarchy::subtree(reg, made.front())) scene.invalidateBody(e); // bodies where it is now
    return made.front();
}

void CoopHistory::record(int member, EditStep step) {
    std::erase_if(step.edits, [](const EntityEdit& e) { return e.before == e.after; });
    if (step.edits.empty()) return;
    step.simulated = simulating_;
    auto s = std::make_shared<EditStep>(std::move(step));
    for (size_t i = 0; i < s->edits.size(); ++i) log(s, i, true, s->edits[i].after);
    Stacks& st = members_[member];
    st.undo.push_back(std::move(s));
    if (st.undo.size() > kMaxSteps) st.undo.erase(st.undo.begin());
    st.redo.clear();
}

std::string CoopHistory::undo(int member, Scene& scene, const std::function<bool(EntityId)>& blocked) { return move(member, scene, true, blocked); }
std::string CoopHistory::redo(int member, Scene& scene, const std::function<bool(EntityId)>& blocked) { return move(member, scene, false, blocked); }

std::string CoopHistory::move(int member, Scene& scene, bool undoing, const std::function<bool(EntityId)>& blocked) {
    const auto it = members_.find(member);
    if (it == members_.end()) return {};
    auto& from = undoing ? it->second.undo : it->second.redo;
    auto& to = undoing ? it->second.redo : it->second.undo;
    if (from.empty()) return {};
    const std::shared_ptr<EditStep> s = from.back();
    if (blocked && std::ranges::any_of(s->edits, [&](const EntityEdit& e) { return blocked(e.id); })) return {}; // someone's holding it: not now
    from.pop_back();
    const auto put = [&](size_t i) {
        const EntityEdit& e = s->edits[i];
        const std::string& state = undoing ? e.before : e.after;
        apply(scene, e.id, e.parent, state);
        log(s, i, false, state);
    };
    if (undoing)
        for (size_t i = s->edits.size(); i-- > 0;) put(i); // children made after parents go first
    else
        for (size_t i = 0; i < s->edits.size(); ++i) put(i);
    to.push_back(s);
    return s->label.empty() ? "edit" : s->label;
}

size_t CoopHistory::undoCount(int member) const {
    const auto it = members_.find(member);
    return it == members_.end() ? 0 : it->second.undo.size();
}

size_t CoopHistory::redoCount(int member) const {
    const auto it = members_.find(member);
    return it == members_.end() ? 0 : it->second.redo.size();
}

void CoopHistory::log(const std::shared_ptr<EditStep>& step, size_t index, bool made, const std::string& state) {
    if (simulating_) journal_.push_back({step, index, made, state});
}

void CoopHistory::beginSimulation() {
    simulating_ = true;
    journal_.clear();
}

int CoopHistory::endSimulation(Scene& restored) {
    simulating_ = false;
    // Replay in order. A step made during it gets its "before" from the level as it is now, not as the
    // simulation had it (where the crate had rolled to), so undo puts things where they were in the level.
    std::unordered_map<uint64_t, std::string> now;
    const auto known = [&](EntityId id) -> std::string& {
        auto [at, fresh] = now.try_emplace(id.value);
        if (fresh) at->second = capture(restored, restored.find(id));
        return at->second;
    };
    for (Applied& a : journal_) {
        EntityEdit& e = a.step->edits[a.index];
        if (a.made) e.before = known(e.id);
        apply(restored, e.id, e.parent, a.state);
        known(e.id) = a.state;
    }
    const int n = static_cast<int>(journal_.size());
    journal_.clear();
    for (auto& [_, st] : members_) { // steps undone during it never happened to the level
        std::erase_if(st.redo, [](const auto& s) { return s->simulated; });
        for (auto& s : st.undo) s->simulated = false;
        std::erase_if(st.undo, [](const auto& s) { return std::ranges::all_of(s->edits, [](const EntityEdit& e) { return e.before == e.after; }); });
    }
    return n;
}

void CoopHistory::clear() {
    members_.clear();
    journal_.clear();
    simulating_ = false;
}

} // namespace editor
