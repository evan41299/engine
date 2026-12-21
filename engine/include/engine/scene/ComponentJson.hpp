#pragma once
#include <optional>
#include <string_view>

#include <entt/entity/fwd.hpp>
#include <nlohmann/json.hpp>

namespace eng {
class Scene;

/// A component as its scene-file JSON, without the string round trip of scene_io::componentToJson:
/// for code that reads and writes components by name many times a frame (sequences).
namespace scene_io {
[[nodiscard]] std::optional<nlohmann::json> componentJson(const Scene& scene, entt::entity e, std::string_view name);
/// Overwrites the component from `j` (as componentFromJson). False if it's missing or `j` doesn't fit.
bool setComponentJson(Scene& scene, entt::entity e, std::string_view name, const nlohmann::json& j);
/// Every component the entity saves, by name ({"Transform":{...},"Light":{...}}): Tag and Id too.
[[nodiscard]] nlohmann::json componentsJson(const Scene& scene, entt::entity e);
} // namespace scene_io
} // namespace eng
