#include "Hiding.hpp"

#include <algorithm>
#include <vector>

#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>

#include "panels/Panels.hpp"

namespace editor {

bool isHidden(const EditorContext& ctx, entt::entity e) {
    return ctx.scene.registry().valid(e) && ctx.hidden.contains(ctx.scene.idOf(e).value);
}

void setHidden(EditorContext& ctx, std::span<const entt::entity> entities, bool hide) {
    const auto& reg = ctx.scene.registry();
    for (const entt::entity root : entities) {
        if (!reg.valid(root)) continue;
        for (const entt::entity e : eng::hierarchy::subtree(reg, root)) {
            const uint64_t id = ctx.scene.idOf(e).value;
            if (!id) continue;
            hide ? (void)ctx.hidden.insert(id) : (void)ctx.hidden.erase(id);
        }
    }
    if (hide) { // hidden things can't stay selected (you'd move what you can't see)
        std::vector<entt::entity> keep;
        for (const entt::entity e : ctx.selection.all())
            if (!isHidden(ctx, e)) keep.push_back(e);
        ctx.selection.clear();
        for (const entt::entity e : keep) ctx.selection.add(e);
    }
    syncHidden(ctx, false);
}

void toggleHidden(EditorContext& ctx, std::span<const entt::entity> entities) {
    const std::vector<entt::entity> list(entities.begin(), entities.end()); // the selection changes under us
    const bool anyShowing = std::ranges::any_of(list, [&](entt::entity e) { return !isHidden(ctx, e); });
    setHidden(ctx, list, anyShowing);
}

void showAll(EditorContext& ctx) {
    ctx.hidden.clear();
    syncHidden(ctx, false);
}

void syncHidden(EditorContext& ctx, bool playing) {
    auto& reg = ctx.scene.registry();
    std::vector<entt::entity> off;
    for (const entt::entity e : reg.view<eng::Hidden>())
        if (playing || !ctx.hidden.contains(ctx.scene.idOf(e).value)) off.push_back(e);
    reg.remove<eng::Hidden>(off.begin(), off.end());
    if (playing) return;
    for (const uint64_t id : ctx.hidden)
        if (const entt::entity e = ctx.scene.find(eng::EntityId{id}); e != entt::null && !reg.all_of<eng::Hidden>(e)) reg.emplace<eng::Hidden>(e);
}

} // namespace editor
