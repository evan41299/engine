#pragma once
#include <engine/game/Registry.hpp>

namespace eng {
class Scene;
}

namespace editor {

/// Inspector widgets for a game component, from its fields() list. True when a value changed.
bool drawFields(const eng::game::ComponentType& type, void* component, const eng::Scene& scene);

} // namespace editor
