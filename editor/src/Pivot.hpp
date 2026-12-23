#pragma once
// A MeshRenderer's pivot (the model point that is the entity's origin), moved without moving the mesh.
#include <optional>
#include <string_view>

#include <entt/entity/entity.hpp>
#include <raylib.h>

namespace eng {
class Scene;
}

namespace editor {

/// "center" / "bottom" / "top" of the model's bounds (its own space, with its transform), else nullopt.
[[nodiscard]] std::optional<Vector3> pivotOf(const Model& model, std::string_view where);

/// Sets e's MeshRenderer pivot to `p`: its position moves to keep the mesh in place, its children
/// back so they stay too. False when there's nothing to change.
bool movePivot(eng::Scene& scene, entt::entity e, Vector3 p);

} // namespace editor
