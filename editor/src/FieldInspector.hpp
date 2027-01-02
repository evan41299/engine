#pragma once
#include <functional>
#include <string>
#include <vector>

#include <entt/entity/entity.hpp>
#include <string>
#include <vector>

#include <engine/game/Registry.hpp>

namespace eng {
class Scene;
}

namespace editor {

/// Inspector widgets for a game component, from its fields() list (on `self`). True when a value changed.
bool drawFields(const eng::game::ComponentType& type, void* component, const eng::Scene& scene, entt::entity self = entt::null);

/// What a "call:<ref>" string field offers for an entity: its script's functions and its components'
/// interaction actions. The editor sets it (it has the script system).
using CallSuggestions = std::function<std::vector<std::string>(const eng::Scene&, entt::entity target)>;
CallSuggestions& callSuggestions();

/// A "choices:<name>" string field: a list to pick from, made for the entity being inspected (its value may still be
/// something else, shown as is). Register more (plugins) by name; built in: "clip" (the clips its Animator can play).
using Choices = std::function<std::vector<std::string>(const eng::Scene&, entt::entity self)>;
void registerChoices(std::string name, Choices list);

/// A combo of the scene's entities by name (only those `allowed` says, if given), and a drop target for
/// one dragged from the Hierarchy. True when it changed. For EntityRef fields and entity script args.
bool entityPicker(const char* label, eng::EntityRef& ref, const eng::Scene& scene, const std::function<bool(entt::entity)>& allowed = {},
                  const char* tooltip = nullptr);

} // namespace editor
