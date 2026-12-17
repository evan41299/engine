#pragma once
#include <algorithm>
#include <span>
#include <vector>

#include <entt/entity/registry.hpp>

/// The editor's selection: any number of entities, in the order they were picked. The last one
/// picked is the primary: the Inspector shows its values, the gizmo sits on it, F focuses it.
class Selection {
public:
    [[nodiscard]] entt::entity primary() const noexcept { return list_.empty() ? entt::null : list_.back(); }
    [[nodiscard]] std::span<const entt::entity> all() const noexcept { return list_; }
    [[nodiscard]] bool empty() const noexcept { return list_.empty(); }
    [[nodiscard]] size_t size() const noexcept { return list_.size(); }
    [[nodiscard]] bool contains(entt::entity e) const { return std::ranges::find(list_, e) != list_.end(); }

    /// Just `e` (entt::null: nothing).
    void set(entt::entity e) {
        list_.clear();
        if (e != entt::null) list_.push_back(e);
    }
    void setAll(std::span<const entt::entity> list) { // the last becomes the primary
        list_.clear();
        for (const entt::entity e : list) add(e);
    }
    /// Adds `e` (or moves it to the end) and makes it the primary.
    void add(entt::entity e) {
        if (e == entt::null) return;
        std::erase(list_, e);
        list_.push_back(e);
    }
    void remove(entt::entity e) { std::erase(list_, e); }
    /// Ctrl+click: in or out.
    void toggle(entt::entity e) { contains(e) ? remove(e) : add(e); }
    void clear() noexcept { list_.clear(); }
    /// Drops entities that no longer exist (destroyed, scene reloaded).
    void prune(const entt::registry& reg) { std::erase_if(list_, [&](entt::entity e) { return !reg.valid(e); }); }

    /// The selected entities that aren't attached under another selected one: what moves, copies
    /// and deletes act on (the others come along with their parent).
    template <class IsAncestor>
    [[nodiscard]] std::vector<entt::entity> roots(IsAncestor&& isAncestor) const {
        std::vector<entt::entity> out;
        for (const entt::entity e : list_)
            if (std::ranges::none_of(list_, [&](entt::entity o) { return o != e && isAncestor(o, e); })) out.push_back(e);
        return out;
    }

private:
    std::vector<entt::entity> list_;
};
