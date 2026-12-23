#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <entt/entity/entity.hpp>
#include <nlohmann/json.hpp>

#include "engine/scene/EntityId.hpp"

namespace eng {
class AssetManager;
class Scene;

/// Sequences (Unreal's Level Sequences): keyframed tracks that animate any component property by
/// its scene-file name ("Light" "intensity", "Camera" "depthOfField.focusDistance", "Transform"
/// "position"), a camera cut track, and clip sections (other animations played on an entity: the
/// hook skeletal clips plug into). Files: assets/sequences/<name>.sequence.json. A SequencePlayer
/// component plays one in the game; the editor's Sequencer panel edits and previews them.
namespace seq {

/// The segment after a key: hold its value, straight to the next, or smooth (auto tangents that
/// never overshoot: Unreal's "auto" keys).
enum class Interp : uint8_t { Constant, Linear, Smooth };
/// What a track animates, from the property's JSON: numbers, whole numbers (rounded), on/off
/// (held), 3 / 4 numbers, colors (0..255) and rotations (Transform rotation: slerped).
enum class Kind : uint8_t { Float, Int, Bool, Vec3, Vec4, Color, Quat };

struct Value {
    std::array<float, 4> v{};
    friend bool operator==(const Value&, const Value&) = default;
};

struct Key {
    float time = 0.0f;
    Value value;
    Interp interp = Interp::Smooth;
};

/// Who a track animates: an entity by id (in a level), or by names down from a root ("" the root
/// itself, "Arm/Hand"): what a baked, reusable animation uses so it plays on any copy (prefab
/// instance). `name` is the entity's name when it was bound: shown, and used to re-find it.
struct Binding {
    EntityId id{};
    std::string path;
    std::string name;
    [[nodiscard]] bool relative() const noexcept { return !id; }
    [[nodiscard]] bool same(const Binding& o) const noexcept { return id == o.id && path == o.path; }
};

struct Track {
    Binding target;
    std::string component; // its scene-file name: "Transform", "Light", "PostProcess"...
    std::string property;  // dotted path in its JSON: "intensity", "settings.bloom.intensity"
    Kind kind = Kind::Float;
    std::vector<Key> keys; // sorted by time
    bool muted = false;
};

struct CameraCut {
    float time = 0.0f;
    Binding camera;
};

/// Another animation played on an entity for a stretch: a skeletal clip later. The sequence only
/// times it; a registered evaluator (setClipEvaluator) does the playing.
struct ClipSection {
    Binding target;
    std::string clip;  // asset key
    float start = 0.0f, end = 1.0f;
    float offset = 0.0f;  // seconds into the clip at `start`
    float rate = 1.0f;
    bool loop = false;
};

struct Sequence {
    float length = 5.0f; // seconds
    float fps = 30.0f;   // the editor's frame grid (keys snap to it); playback is continuous
    std::vector<Binding> bindings; // the entities in it, in the Sequencer's order (each track's target is one)
    std::vector<Track> tracks;
    std::vector<CameraCut> cuts; // sorted by time
    std::vector<ClipSection> clips;
};

/// The index of `b` in s.bindings, adding it at the end if it isn't there.
size_t bind(Sequence& s, const Binding& b);

// ---- values ----
[[nodiscard]] Value sample(const Track& track, float time);
/// Adds a key at `time` (or replaces the one within half a frame of it). Returns its index.
size_t setKey(Track& track, float time, const Value& value, float frame = 1.0f / 30.0f, std::optional<Interp> interp = std::nullopt);
[[nodiscard]] std::optional<Kind> kindOf(std::string_view component, std::string_view property, const nlohmann::json& value);
[[nodiscard]] Value fromJson(Kind kind, const nlohmann::json& j);
/// `like`: the property's JSON now, so a whole number stays one.
[[nodiscard]] nlohmann::json toJson(Kind kind, const Value& v, const nlohmann::json& like = {});
/// The JSON at a dotted path in a component's JSON (null if absent), and setting it.
[[nodiscard]] const nlohmann::json* at(const nlohmann::json& j, std::string_view path);
void set(nlohmann::json& j, std::string_view path, nlohmann::json value);

// ---- applying ----
/// Where bindings resolve: ids in `scene`, paths from `root`.
struct Context {
    Scene& scene;
    entt::entity root = entt::null;
};
[[nodiscard]] entt::entity resolve(const Context& ctx, const Binding& b);
/// A track's property as its Value now (auto-key, new tracks). nullopt: no such entity/component/property.
[[nodiscard]] std::optional<Value> read(const Context& ctx, const Track& track);
/// Sets every unmuted track (and clip section) to its value at `time`.
void apply(const Context& ctx, const Sequence& s, float time);
/// The camera the cut track shows at `time` (entt::null: none / no cut track).
[[nodiscard]] entt::entity cutCamera(const Context& ctx, const Sequence& s, float time);

/// Plays a clip on an entity (skeletal animation, later): called by apply() for clip sections.
using ClipEvaluator = void (*)(Scene& scene, entt::entity target, const std::string& clip, float clipTime);
void setClipEvaluator(ClipEvaluator evaluator);

// ---- files ----
[[nodiscard]] nlohmann::json toJson(const Sequence& s);
[[nodiscard]] Sequence fromJson(const nlohmann::json& j);
bool save(const Sequence& s, const std::filesystem::path& file);
[[nodiscard]] std::optional<Sequence> load(const std::filesystem::path& file);
/// A sequence by asset key, cached and re-read when its file changes. Null if missing / broken.
[[nodiscard]] const Sequence* cached(const AssetManager& assets, const std::string& key);

// ---- players (the game) ----
/// Starts players that play on start, advances the playing ones, applies them, puts the camera
/// cut on screen (SequenceCamera). `ended(e)`: a player that reached its end (not looping).
template <class Ended> void update(Scene& scene, float dt, Ended&& ended);
void updatePlayers(Scene& scene, float dt, void (*ended)(void* user, entt::entity e), void* user);
/// Starts (or restarts) the entity's SequencePlayer from `time`; a new sequence key if not empty.
bool play(Scene& scene, entt::entity e, const std::string& sequence = {}, float time = 0.0f);
void stop(Scene& scene, entt::entity e);

template <class Ended> void update(Scene& scene, float dt, Ended&& ended) {
    updatePlayers(scene, dt, [](void* u, entt::entity e) { (*static_cast<std::remove_reference_t<Ended>*>(u))(e); }, &ended);
}

} // namespace seq
} // namespace eng
