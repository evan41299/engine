#pragma once
#include <filesystem>
#include <string>
#include <string_view>

#include <entt/entity/fwd.hpp>

namespace eng {

class Scene;

/// JSON scene files: {"version":2,"world":{...},"entities":[{"Id":"00f3...","Tag":...,"Transform":{...},"Parent":"9a1c..."}]}.
/// Every entity has its EntityId; "Parent" is the parent's id. Older files are upgraded on load
/// (Migration.hpp). Runtime-only components (PhysicsBody, PreviousPose) are never written.
namespace scene_io {

[[nodiscard]] std::string toJson(const Scene& scene);
/// Replaces the scene's contents. Throws std::runtime_error on malformed input.
void fromJson(Scene& scene, std::string_view text);

bool save(const Scene& scene, const std::filesystem::path& file);

// --- Prefabs: an entity and everything attached under it ------------------------------
// {"version":2,"entities":[root, children...]}, like a scene without "world". Copy/paste and
// duplicate use the same format. Instances get fresh EntityIds (the file's link the tree up).
[[nodiscard]] std::string entityToJson(const Scene& scene, entt::entity e);
/// Creates the entity (tree) from entityToJson output; returns the root, unattached.
/// Throws std::runtime_error on malformed input.
entt::entity instantiate(Scene& scene, std::string_view text);
bool savePrefab(const Scene& scene, entt::entity e, const std::filesystem::path& file);
/// A new instance of assets/prefabs/<name>.prefab.json (the file is read once, and again after it
/// changes): the root, or entt::null (logged) when there's no such prefab or it doesn't parse.
entt::entity spawn(Scene& scene, std::string_view prefab);
bool load(Scene& scene, const std::filesystem::path& file);

} // namespace scene_io
} // namespace eng
