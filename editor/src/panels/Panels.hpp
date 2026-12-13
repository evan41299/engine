#pragma once
#include <filesystem>

#include <entt/entity/entity.hpp>

namespace eng {
class Scene;
class ScriptSystem;
} // namespace eng

/// What every editor panel can see and change. Owned by EditorLayer.
struct EditorContext {
    eng::Scene& scene;
    eng::ScriptSystem& scripts;
    entt::entity selected = entt::null;
    std::filesystem::path prefabDir;
};

namespace panels {

/// Entity list: select, create, delete, save as prefab.
void hierarchy(EditorContext& ctx);

/// Component editors for the selection, plus Add/Remove Component.
void inspector(EditorContext& ctx);

/// Script prints, warnings and errors (with file:line).
void console(EditorContext& ctx);

} // namespace panels
