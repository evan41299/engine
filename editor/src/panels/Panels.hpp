#pragma once
#include <filesystem>

#include <entt/entity/entity.hpp>

namespace eng {
class Scene;
class ScriptSystem;
} // namespace eng

class EditActions;

/// What every editor panel can see and change. Owned by EditorLayer.
struct EditorContext {
    eng::Scene& scene;
    eng::ScriptSystem& scripts;
    entt::entity selected = entt::null;
    std::filesystem::path prefabDir;
    EditActions* actions = nullptr;
};

namespace panels {

// Each panel is a dockable window; `open` is its visibility (the tab's close button clears it).

/// Entity list: select, create, copy/duplicate/delete, save as prefab.
void hierarchy(EditorContext& ctx, bool* open);

/// Component editors for the selection, plus Add/Remove Component.
void inspector(EditorContext& ctx, bool* open);

/// Script prints, warnings and errors (with file:line).
void console(EditorContext& ctx, bool* open);

} // namespace panels
