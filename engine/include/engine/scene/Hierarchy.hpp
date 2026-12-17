#pragma once
#include <vector>
#include "engine/core/Players.hpp"

#include <entt/entity/registry.hpp>
#include <raylib.h>

/// Parent/child attachments (the Parent component). A child's TransformComponent is relative to
/// its parent; these helpers convert between that and world space.
namespace eng::hierarchy {

struct Pose {
    Vector3 position{};
    Quaternion rotation{0, 0, 0, 1};
    Vector3 scale{1, 1, 1};
};

/// The parent, or entt::null (also when the parent no longer exists).
[[nodiscard]] entt::entity parentOf(const entt::registry& reg, entt::entity e);
/// The player controlling `e`: the nearest Owner on it or above it, else kAnyPlayer (shared: reads
/// every player's input, draws its HUD over the whole screen).
[[nodiscard]] PlayerId ownerOf(const entt::registry& reg, entt::entity e);
/// True if `ancestor` is e's parent, grandparent...
[[nodiscard]] bool isAncestor(const entt::registry& reg, entt::entity ancestor, entt::entity e);
/// `root` then every descendant, depth first, children in id order.
[[nodiscard]] std::vector<entt::entity> subtree(const entt::registry& reg, entt::entity root);
/// Direct children in id order (scans: build a map yourself when walking a whole scene).
[[nodiscard]] std::vector<entt::entity> childrenOf(const entt::registry& reg, entt::entity e);

/// Local -> world. `alpha` in [0,1] blends from PreviousPose (render interpolation); 1 = current.
[[nodiscard]] Matrix worldMatrix(const entt::registry& reg, entt::entity e, float alpha = 1.0f);
[[nodiscard]] Pose worldPose(const entt::registry& reg, entt::entity e, float alpha = 1.0f);
/// Sets the local transform so the entity lands at this world pose (local scale kept).
void setWorldPose(entt::registry& reg, entt::entity e, Vector3 position, Quaternion rotation);
void setWorldPosition(entt::registry& reg, entt::entity e, Vector3 position);
void setWorldRotation(entt::registry& reg, entt::entity e, Quaternion rotation);
/// Sets the local transform from a full world matrix (e.g. a gizmo's result).
void setWorldMatrix(entt::registry& reg, entt::entity e, const Matrix& world);

/// Attaches `child` to `parent` (entt::null = detach), keeping where it is in the world.
/// Returns false (and changes nothing) for self-attachment or a cycle.
bool attach(entt::registry& reg, entt::entity child, entt::entity parent);

} // namespace eng::hierarchy
