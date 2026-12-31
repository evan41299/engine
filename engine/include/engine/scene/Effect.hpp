#pragma once
// Particle systems (<name>.fx.json): a stack of emitters played together, as Unreal's Niagara systems. Each emitter
// is either sprite particles (a ParticleEmitter's settings: sparks, fire, debris flecks) or a cloud (a CloudEffect:
// billowing dust or smoke drawn by the weather's spray pool), with its own offset and start delay. Made and tuned in
// the editor's Particle System editor, played by world.effect("effects/Boom.fx.json", x, y, z) from scripts and
// effects::play from C++. A .cloud.json reads as a system of one cloud emitter.
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <entt/entity/fwd.hpp>
#include <raylib.h>

#include "engine/scene/Cloud.hpp"
#include "engine/scene/Components.hpp"

namespace eng {

class AssetManager;
class Scene;

struct EffectEmitter {
    enum class Kind : uint8_t { Particles, Cloud };
    std::string name = "Emitter";
    Kind kind = Kind::Particles;
    bool enabled = true;
    Vector3 offset{};   ///< m from where the system plays
    float delay = 0.0f; ///< s after the system starts
    ParticleEmitter particles; ///< Particles
    CloudEffect cloud;         ///< Cloud
    /// Seconds from the system's start until it has played out (its last particle or puff gone); INFINITY if it
    /// emits forever.
    [[nodiscard]] float end() const;
    [[nodiscard]] static EffectEmitter sprites(std::string name, const ParticleEmitter& settings);
    [[nodiscard]] static EffectEmitter puffs(std::string name, const CloudEffect& settings);
};

struct Effect {
    static constexpr const char* kExtension = ".fx.json";
    std::vector<EffectEmitter> emitters;
    /// Seconds until every enabled emitter has played out (INFINITY: one emits forever).
    [[nodiscard]] float length() const;

    [[nodiscard]] static Effect fromCloud(const CloudEffect& cloud, std::string name = "Cloud");
    [[nodiscard]] static std::optional<Effect> fromJson(std::string_view text);
    [[nodiscard]] std::string toJson() const;
    /// A .fx.json, or a .cloud.json as one cloud emitter.
    [[nodiscard]] static std::optional<Effect> load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file) const;
};

/// A system playing (runtime only, on the entity effects::play makes, its particle emitters children of it).
struct EffectPlayer {
    std::shared_ptr<const Effect> effect;
    float age = 0.0f;
    float speed = 1.0f;
    bool loop = false; ///< starts over once it has played out (the editor's preview)
    struct Emitting {
        bool started = false;
        entt::entity entity = entt::null; ///< a particles emitter's (a child of the player)
    };
    std::vector<Emitting> emitters; ///< per emitter of the effect
};

namespace effects {
/// A system asset by key (.fx.json or .cloud.json), read once and again when the file changes.
[[nodiscard]] std::shared_ptr<const Effect> get(const AssetManager& assets, std::string_view key);
/// Plays it at `at`: a Transient entity that starts each enabled emitter at its delay and goes once all have played
/// out (unless `loop`). Move or attach the entity to carry its particles (clouds stay where they were puffed).
entt::entity play(Scene& scene, std::shared_ptr<const Effect> effect, Vector3 at, bool loop = false);
/// Starts the emitters that are due and ends the systems that are done. Every frame, after particles::update.
void update(Scene& scene, float dt);
/// Starts it over (its particles gone).
void restart(Scene& scene, entt::entity player);
} // namespace effects

} // namespace eng
