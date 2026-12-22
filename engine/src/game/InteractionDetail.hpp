#pragma once
// Shared by Interaction.cpp and Hands.cpp.
#include <initializer_list>
#include <string_view>

#include <raymath.h>

#include "engine/core/Input.hpp"
#include "engine/core/InputMap.hpp"
#include "engine/game/Interaction.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"

namespace eng::interaction_detail {

/// What `e` looks with: the camera under it (first person), else itself.
inline entt::entity eyeOf(const entt::registry& reg, entt::entity e) {
    for (const entt::entity x : hierarchy::subtree(reg, e))
        if (reg.all_of<CameraComponent>(x) && !reg.all_of<Inactive>(x)) return x;
    return e;
}

/// Where `e` looks from and which way: its camera, else its eye height and facing.
inline Ray aimOf(const entt::registry& reg, entt::entity e, const Interactor& who) {
    const entt::entity eye = eyeOf(reg, e);
    const auto pose = hierarchy::worldPose(reg, eye);
    const Vector3 from = eye == e ? Vector3Add(pose.position, {0, who.eyeHeight, 0}) : pose.position;
    return {from, Vector3RotateByQuaternion({0, 0, -1}, pose.rotation)};
}

inline entt::entity rootOf(const entt::registry& reg, entt::entity e) {
    for (entt::entity p = hierarchy::parentOf(reg, e); p != entt::null; p = hierarchy::parentOf(reg, p)) e = p;
    return e;
}

/// The project's action if it binds one, else these controls ("e", "pad_x").
inline bool controlDown(const Input& input, const char* action, std::initializer_list<std::string_view> defaults, PlayerId p) {
    if (input.map().find(action)) return input.down(action, p);
    for (const std::string_view name : defaults)
        if (const auto c = parseControl(name); c && input.down(*c, p)) return true;
    return false;
}

inline const char* handName(Hand h) { return h == Hand::Left ? "left" : "right"; }

} // namespace eng::interaction_detail
