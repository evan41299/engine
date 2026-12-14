#pragma once
#include <filesystem>
#include <string>
#include <string_view>

#include <entt/entity/fwd.hpp>

namespace eng {

class Scene;

/// JSON scene files: {"version":1,"world":{...},"entities":[{"Tag":...,"Transform":{...},"Parent":0,...}]}.
/// "Parent" is an index into "entities". Runtime-only components (PhysicsBody, PreviousPose) are
/// never written.
namespace scene_io {

[[nodiscard]] std::string toJson(const Scene& scene);
/// Replaces the scene's contents. Throws std::runtime_error on malformed input.
void fromJson(Scene& scene, std::string_view text);

bool save(const Scene& scene, const std::filesystem::path& file);

// --- Prefabs: an entity and everything attached under it ------------------------------
// One entity: a JSON object of components. A tree: {"entities":[root, children...]} with
// "Parent" indices, like a scene. Copy/paste and duplicate use the same format.
[[nodiscard]] std::string entityToJson(const Scene& scene, entt::entity e);
/// Creates the entity (tree) from entityToJson output; returns the root, unattached.
/// Throws std::runtime_error on malformed input.
entt::entity instantiate(Scene& scene, std::string_view text);
bool savePrefab(const Scene& scene, entt::entity e, const std::filesystem::path& file);
bool load(Scene& scene, const std::filesystem::path& file);

} // namespace scene_io
} // namespace eng
