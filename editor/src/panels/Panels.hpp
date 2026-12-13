#pragma once
#include <entt/entity/fwd.hpp>

namespace eng { class Scene; }

namespace panels {

/// Entity list with create/delete context menus. Updates `selected`.
void hierarchy(eng::Scene& scene, entt::entity& selected);

/// Component editors for the selected entity, plus Add/Remove Component.
void inspector(eng::Scene& scene, entt::entity selected);

} // namespace panels
