#pragma once
#include <filesystem>
#include <functional>
#include <string>
#include <span>
#include <string_view>
#include <vector>

#include <entt/entity/fwd.hpp>

namespace eng {

class Scene;
class Fields;
struct ParticleEmitter;

/// JSON scene files: {"version":2,"world":{...},"entities":[{"Id":"00f3...","Tag":...,"Transform":{...},"Parent":"9a1c..."}]}.
/// Every entity has its EntityId; "Parent" is the parent's id. Older files are upgraded on load
/// (Migration.hpp). Runtime-only components (PhysicsBody, PreviousPose) are never written.
namespace scene_io {

[[nodiscard]] std::string toJson(const Scene& scene);
/// Replaces the scene's contents. Throws std::runtime_error on malformed input.
void fromJson(Scene& scene, std::string_view text);

bool save(const Scene& scene, const std::filesystem::path& file);

/// The level's World Settings alone (a scene file's "world"), every section written (clouds, weather and
/// players even when off), plugins' settings included; and back (sections missing go to their defaults).
[[nodiscard]] std::string worldToJson(const Scene& scene);
/// Throws std::runtime_error on malformed input.
void worldFromJson(Scene& scene, std::string_view text);

// --- Prefabs: an entity and everything attached under it ------------------------------
// {"version":2,"entities":[root, children...]}, like a scene without "world". Copy/paste and
// duplicate use the same format. Instances get fresh EntityIds (the file's link the tree up).
[[nodiscard]] std::string entityToJson(const Scene& scene, entt::entity e);
/// Creates the entity (tree) from entityToJson output; returns the root, unattached.
/// Throws std::runtime_error on malformed input.
entt::entity instantiate(Scene& scene, std::string_view text);
/// Several entities (each with everything attached under it) in one document, for copying a
/// multi-selection. An entity attached under another in the list goes along with that one.
/// `indent` < 0: compact (in-memory copies such as the world partition's).
[[nodiscard]] std::string entitiesToJson(const Scene& scene, std::span<const entt::entity> entities, int indent = 2);
/// Creates every tree of an entitiesToJson (or entityToJson) document; returns their roots, in order.
/// Throws std::runtime_error on malformed input.
std::vector<entt::entity> instantiateAll(Scene& scene, std::string_view text);
/// Like instantiateAll, but the entities come back as themselves: with their saved EntityIds (when
/// free), so references to them work again (the world partition putting a cell back).
std::vector<entt::entity> restore(Scene& scene, std::string_view text);

// --- One component as JSON: the editor's multi-edit, per-property reset and copy/paste ---------
// `name` is the component's file name (Transform, MeshRenderer, a C++ component's name...).
/// The component as it's saved, or "" when the entity doesn't have it (or there's no such component).
[[nodiscard]] std::string componentToJson(const Scene& scene, entt::entity e, std::string_view name);
/// Overwrites the entity's component from JSON (keys missing from it keep their values). False if
/// the entity doesn't have the component or the JSON doesn't fit it.
bool componentFromJson(Scene& scene, entt::entity e, std::string_view name, std::string_view text);
/// A freshly added component's JSON: what "Reset to Default" goes back to. "" for unknown names.
[[nodiscard]] std::string defaultComponentJson(const Scene& scene, std::string_view name);
bool savePrefab(const Scene& scene, entt::entity e, const std::filesystem::path& file);
/// A new instance of assets/prefabs/<name>.prefab.json (the file is read once, and again after it
/// changes): the root, or entt::null (logged) when there's no such prefab or it doesn't parse.
entt::entity spawn(Scene& scene, std::string_view prefab);
bool load(Scene& scene, const std::filesystem::path& file);

/// Anything with a fields() list as a JSON object (enums by name), and back (missing keys keep their values): the
/// same rules as game components in scenes, for small assets (cloud effects...).
[[nodiscard]] std::string fieldsToJson(const std::function<void(Fields&)>& fields);
bool fieldsFromJson(std::string_view text, const std::function<void(Fields&)>& fields);
/// A ParticleEmitter's settings as in scenes, and back (missing keys keep their values; false: not a JSON object).
[[nodiscard]] std::string emitterToJson(const ParticleEmitter& emitter);
bool emitterFromJson(std::string_view text, ParticleEmitter& emitter);

} // namespace scene_io
} // namespace eng
