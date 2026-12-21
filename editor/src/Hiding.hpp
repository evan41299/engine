#pragma once
#include <span>

#include <entt/entity/entity.hpp>

struct EditorContext;

/// Hiding things in the editor's view (Unreal's H / the Outliner's eye): EditorContext::hidden holds
/// them by EntityId, so they stay hidden across undo and reloads; syncHidden() puts the Hidden
/// component on exactly those (none during Play). Hiding something hides what's attached under it.
namespace editor {

[[nodiscard]] bool isHidden(const EditorContext& ctx, entt::entity e);
void setHidden(EditorContext& ctx, std::span<const entt::entity> entities, bool hide);
/// H: hides them if any is showing, else shows them all. Hidden ones leave the selection.
void toggleHidden(EditorContext& ctx, std::span<const entt::entity> entities);
/// Ctrl+H: shows everything again.
void showAll(EditorContext& ctx);
/// Every frame: the Hidden components follow ctx.hidden (and come off while playing).
void syncHidden(EditorContext& ctx, bool playing);

} // namespace editor
