#pragma once
// Cloud effects (<name>.cloud.json): billowing puffs of dust, smoke or steam, drawn by the weather's spray pool (one
// instanced draw for all of them, lit, carried by the wind and eddies). Usually an emitter of a particle system
// (Effect.hpp, the Particle System editor); a .cloud.json on its own opens there too. Played by
// world.effect("...cloud.json", x, y, z) from scripts, Scene::puff from C++, and by the Destruction plugin where things break.
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include <raylib.h>

#include "engine/game/Fields.hpp"

namespace eng {

class AssetManager;

struct CloudEffect {
    static constexpr const char* kExtension = ".cloud.json";
    float rate = 80.0f;          ///< puffs a second while it lasts
    float duration = 0.6f;       ///< s it keeps puffing
    float radius = 0.5f;         ///< m: puffs start within this of where it's played
    float size = 0.35f;          ///< m: a puff when it's born...
    float growTo = 1.7f;         ///< m: ...and at the end of its life
    float life = 3.5f;           ///< s a puff lives (give or take lifeSpread)
    float lifeSpread = 0.4f;     ///< 0..1 of life, at random
    float outSpeed = 1.6f;       ///< m/s it's thrown outward
    float upSpeed = 0.8f;        ///< m/s it's thrown up
    float rise = 0.15f;          ///< m/s^2 up (negative: it falls, like grit)
    float drag = 1.6f;           ///< how quickly it slows to the air's own motion (high: it hangs and drifts)
    float wind = 1.0f;           ///< 0..2: how much the wind and its eddies carry it
    float carry = 0.6f;          ///< 0..1: how much of what it was played from's motion it takes along
    Color color{120, 112, 104, 210};
    float colorSpread = 0.2f;    ///< 0..1: each puff a little lighter or darker
    void fields(Fields& f);

    [[nodiscard]] static std::optional<CloudEffect> load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file) const;
};

namespace clouds {
/// A cloud effect asset by key, read once and again when the file changes. Null when it can't be read.
[[nodiscard]] std::optional<CloudEffect> get(const AssetManager& assets, std::string_view key);
/// The engine's default dust (engine:effects/Dust.cloud.json; built-in values if that's missing).
[[nodiscard]] CloudEffect dust(const AssetManager& assets);
} // namespace clouds

} // namespace eng
