#pragma once
#include <array>
#include <deque>
#include <optional>
#include <utility>

#include <raylib.h>

#include <entt/entity/entity.hpp>

#include "engine/core/Input.hpp"
#include "engine/core/Players.hpp"
#include "engine/game/Interaction.hpp"
#include "engine/game/Registry.hpp"
#include "engine/scene/WorldPartition.hpp"

namespace eng {

class AudioEngine;
class GameView;
class Input;
class Scene;
class ScriptSystem;
struct ProjectSettings;

/// Play, the same in the editor and the shipped game: what runs in which order, and local players
/// coming and going.
///
///   start()        players from Project Settings, C++ Start systems, scripts start
///   fixedUpdate()  physics step -> PhysicsStep systems -> each game tick (Script Rate):
///                  input step, leaves, one pending join, Tick systems, scripts
///   frame()        Frame systems (presentation)
///   stop()         Stop systems, scripts stop
///
/// Every player joins, the starting ones on the first ticks: the level's player prefab (World
/// Settings) spawns at a PlayerStart, owned by them; Join systems run (ctx.player); scripts get
/// `when world.playerJoined` (world.joined says who). One join per tick, so that's never ambiguous.
/// With leaving allowed, a player who drops out loses their character (and everything else they
/// own), Leave systems run and scripts get `when world.playerLeft`; their number is free again.
/// Project Settings with the level's own player setup on top (World Settings > Players > Override).
[[nodiscard]] ProjectSettings playSettings(ProjectSettings settings, const Scene& scene);

/// How Play starts, when not the level's own way (the editor's simulate and co-op modes).
struct PlayStart {
    int players = -1; ///< local players: -1 the level's (or project's); 0 nobody: the world runs with no one in it (simulate)
    /// Where player p appears instead of a PlayerStart (co-op editing: where they were looking from), and facing.
    std::array<std::optional<std::pair<Vector3, Quaternion>>, kMaxPlayers> at{};
};

class GameSession {
public:
    GameSession(Scene& scene, ScriptSystem& scripts, Input& input);
    ~GameSession();
    GameSession(const GameSession&) = delete;
    GameSession& operator=(const GameSession&) = delete;

    using StartOptions = PlayStart;
    void start(const ProjectSettings& settings, const StartOptions& how = {});
    void fixedUpdate(float dt);
    void frame(float dt);
    void stop();
    [[nodiscard]] bool running() const noexcept { return running_; }

    /// After the game was drawn: each view's size for the scripts' HUD (hud.width/height) and, with
    /// `audio`, where the game is heard from (one listener per view).
    void viewsDrawn(const GameView& view, int width, int height, AudioEngine* audio);

    /// The character spawned for a player (entt::null: none, or it was destroyed).
    [[nodiscard]] entt::entity character(PlayerId p) const;

    /// Places a player's character at the PlayerStart meant for them: one for exactly that player,
    /// else a free "anyone" one, else any; false if the level has none. Used by joins; exposed for tools.
    bool placeAtStart(entt::entity character, PlayerId p);

    /// The level's world partition streaming (World Settings > Partition): what's put away right now.
    [[nodiscard]] const WorldPartition& partition() const noexcept { return partition_; }
    /// Interactors and interactables (game/Interaction.hpp): ticked after scripts each game tick.
    [[nodiscard]] Interactions& interactions() noexcept { return interactions_; }
    /// Tools (co-op editing): a player joins now with these devices, appearing at `at` (else at a
    /// PlayerStart). Returns their number, or -1 (not running, full).
    int addPlayer(PlayerDevices devices, std::optional<std::pair<Vector3, Quaternion>> at = {});
    /// Takes a player out now: their character and what they own go. The last one too (the world goes on).
    void dropPlayer(PlayerId p);

    /// Where streaming loads around: every player's character, else every camera.
    [[nodiscard]] std::vector<Vector3> streamingSources() const;

private:
    void join(PlayerId p);
    void leave(PlayerId p);
    void run(game::Phase phase, float dt, PlayerId player = kAnyPlayer);

    Scene& scene_;
    ScriptSystem& scripts_;
    Input& input_;
    bool running_ = false;
    float tickDt_ = 1.0f / 60.0f;
    float clock_ = 0.0f;
    std::deque<PlayerId> pending_;
    std::array<EntityId, kMaxPlayers> characters_{};
    std::array<bool, kMaxPlayers> joined_{}; // in the game (joined, not left yet)
    std::vector<EntityId> usedStarts_;
    std::array<EntityId, kMaxPlayers> startOf_{}; // the PlayerStart each player took (freed when they leave)
    StartOptions how_;
    WorldPartition partition_;
    Interactions interactions_;
};

} // namespace eng
