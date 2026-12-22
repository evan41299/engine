#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <variant>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <entt/entity/fwd.hpp>

#include "engine/core/Players.hpp"
#include "engine/script/Hud.hpp"
#include "engine/script/ScriptApi.hpp"
#include "engine/script/ScriptValue.hpp"

namespace eng {

class AudioEngine;
class Input;
class Interactions;
class Scene;

/// Where a name is defined (Ctrl+click in the code editor). No file = a built-in (described in `what`).
struct ScriptLocation {
    std::filesystem::path file;
    int line = 0;
    std::string what;
};

struct ScriptMessage {
    enum class Kind : uint8_t { Print, Info, Warning, Error };
    Kind kind;
    std::string text;
    std::string file; // in-game path ("/player.swag"), empty for engine messages
    int line = 0;
};

/// What ScriptSystem::call gave back.
struct ScriptCallResult {
    bool found = false; ///< the entity runs a script with that function
    bool ok = false;    ///< it ran without an error
    ScriptValue value;  ///< what it returned (false for nothing)
    std::string error;
};

/// What a command device's function gives back: nothing, a value, or a list of entities (an array in Swag).
using CommandResult = std::variant<std::monostate, ScriptValue, std::vector<EntityRef>>;

/// A function of a device a host adds for commands (the editor's `editor`). Types are Swag's names:
/// params "name:string" / "int" / "float" / "bool" / "color" / "Entity"; returns "" (nothing), one of
/// those, or "entities" (an array of entities). `getX`/`setX` pairs read like properties (editor.snap).
struct CommandFunction {
    std::string name;
    std::vector<std::string> params;
    std::string returns;
    std::string tooltip;
    /// Fill `error` to fail the command.
    std::function<CommandResult(std::span<const ScriptValue> args, std::string& error)> call;
};
struct CommandDevice {
    std::string name;
    std::vector<CommandFunction> functions;
};
struct CommandOutcome {
    bool ok = false;
    std::vector<ScriptMessage> messages; // what it printed, and any errors
};

/// Runs Swag scripts for a Scene. Each entity with a Script component gets its own runner, where `me`
/// is that entity. Entities are Swag handle devices (their EntityId): scripts reach them through `me`,
/// entity args (`arg Door door`, picked in the inspector), event values, queries and find("name").
/// A script is a type of device named after its file (door.swag is Door): its functions can be called
/// on its entity by other scripts (`door.open(me)`, synchronously, with a result), and it announces
/// the events it declares (`event opened(Entity by)` / `emit opened(by)`). Global devices: input,
/// world, audio, math, hud, save, time, debug.
///
/// Per fixed step (after Scene::fixedUpdate): runners for new scripts start, physics events go to the
/// scripts listening (`when me.hit(other)`, `when me.enter(other)`, `when me.exit(other)`), runners tick
/// in entity order, then spawns/destroys are applied. Only bodies someone listens to report contacts.
/// Swag headers are private to the implementation (its shim defines global macros).
class ScriptSystem {
public:
    /// Uses <assetRoot>/scripts (.swag), <assetRoot>/prefabs (.prefab.json for world.spawn)
    /// and <assetRoot>/audio (audio.play).
    ScriptSystem(const std::filesystem::path& assetRoot, Input& input, AudioEngine& audio);
    ~ScriptSystem();
    ScriptSystem(const ScriptSystem&) = delete;
    ScriptSystem& operator=(const ScriptSystem&) = delete;

    /// Switch to another project's assets (stops scripts, forgets compiled programs and prefabs).
    void setAssetRoot(const std::filesystem::path& assetRoot);

    /// Compile every script the scene uses and start running them (scene should be simulating).
    /// Call stop() before the scene is destroyed.
    void start(Scene& scene);
    void stop();
    [[nodiscard]] bool running() const noexcept;

    void fixedUpdate(float dt);
    /// Call after every physics step when scripts tick at a different rate than physics, so no
    /// collision or trigger event between two script ticks is lost. (At equal rates it's automatic.)
    void collectPhysicsEvents();
    /// A player joined (GameSession): `when world.playerJoined` runs; world.joined is their number.
    void playerJoined(PlayerId player);
    /// `when world.playerLeft(n)` (1..4): a player dropped out; their character goes right after.
    void playerLeft(PlayerId player);
    /// An entity's own event: `when me.<event>` / `when thing.<event>(values)` (sequenceEnd, interacted).
    void entityEvent(entt::entity e, std::string_view event, std::span<const ScriptValue> values = {});
    /// Calls a function of the script running on `e` (as `thing.fn(args)` would), with as many of
    /// `args` as it takes (open(), open(by), open(by, label)). found = false: no such script function.
    ScriptCallResult call(entt::entity e, std::string_view function, std::span<const ScriptValue> args = {});
    /// The functions of a script other scripts (and Interactable options) can call, for the inspector.
    [[nodiscard]] std::vector<std::string> functions(const std::string& path);
    /// The interaction system scripts reach through me.focus / me.interact() (GameSession's).
    void setInteractions(Interactions* interactions) noexcept;

    /// Runs Swag `source` once against `scene`, outside Play (the editor's quick menu and commands):
    /// `world` and the other devices, plus `devices` (the editor's own). Each source compiles once and
    /// is cached. Its messages also go to messages(). While scripts run, only for the scene they run.
    CommandOutcome runCommand(Scene& scene, std::string_view source, std::span<const CommandDevice> devices = {});
    /// Compiles `source` as a command without running it: its errors, for a settings field.
    [[nodiscard]] std::vector<ScriptMessage> checkCommand(std::string_view source, std::span<const CommandDevice> devices = {});

    /// Compile without running: reports errors for the scene's scripts (editor edit mode).
    void validate(const Scene& scene);

    /// Compiles `source` as the script at `path` (relative to the scripts folder) without running,
    /// caching or logging anything: live errors for a text editor. Uses the devices of the last
    /// validate()/start(), so entity names resolve like they will at Play.
    [[nodiscard]] std::vector<ScriptMessage> diagnose(const std::string& path, std::string_view source);

    /// Where `word` is defined, seen from the script at `path` with text `source`: its own top-level
    /// functions, structs, enums, args and variables, then its imports/includes (engine libraries
    /// too), then built-in device functions (`moveTo`, `x` -> getX...). nullopt if nothing matches.
    [[nodiscard]] std::optional<ScriptLocation> findDefinition(const std::string& path, std::string_view source, const std::string& word);
    /// Every built-in a script can use (Entity, the global devices, builtins), with docs. Built once.
    [[nodiscard]] const ScriptApi& api() const;
    /// The declarations of `source` (in-game `path`) and of the libraries it includes or imports.
    [[nodiscard]] std::vector<ScriptSymbol> symbols(const std::string& path, std::string_view source);
    /// What a script type offers (door.swag is Door): for `Door d` and its members. Empty if there's no such script.
    [[nodiscard]] std::vector<ScriptSymbol> typeMembers(std::string_view type);

    /// The `arg`s of a script (path relative to the scripts folder), for the inspector. Compiled
    /// quietly and cached until the file changes; empty if it doesn't compile or has no args.
    [[nodiscard]] const std::vector<ScriptArgInfo>& args(const std::string& path);
    /// While running: pushes the entity's Script arg values into its script now (live tuning).
    void applyArgs(entt::entity e);

    /// What scripts drew with the `hud` device in the last step: drawHud() it over the game view.
    [[nodiscard]] std::span<const HudCommand> hud() const noexcept;
    /// The game view's size in pixels (hud.width / hud.height in scripts).
    void setScreenSize(int width, int height) noexcept;
    /// Split screen: the size of a player's view, which their scripts' HUD (hud.width/height) fills.
    /// setScreenSize() sets the whole picture (the shared HUD) and clears these.
    void setViewSize(PlayerId player, int width, int height) noexcept;
    /// Where the `save` device keeps its data (default <project>/.engine/save.json, so editor Play
    /// doesn't touch a shipped game's saves). Written by save.write() and when scripts stop.
    void setSavePath(std::filesystem::path file);

    /// Watches script files; changed ones are recompiled and, while running, restarted.
    /// Cheap to call every frame (polls the disk twice a second).
    void pollHotReload(float dt);

    [[nodiscard]] std::span<const ScriptMessage> messages() const noexcept;
    void clearMessages();
    [[nodiscard]] uint32_t errorCount() const noexcept;

    /// The device type a script is ("door_heavy.swag" -> "DoorHeavy"): what other scripts write in `arg DoorHeavy x`.
    [[nodiscard]] static std::string typeName(std::string_view scriptPath);
    /// .swag files under the script root, relative ("player.swag", "lib/math.swag").
    [[nodiscard]] std::vector<std::string> listScripts() const;
    [[nodiscard]] const std::filesystem::path& scriptRoot() const noexcept;

    /// Instructions all runners used in the last fixed step (Swag's cost model).
    [[nodiscard]] uint32_t instructionsLastStep() const noexcept;

    /// Per-runner budget for one fixed step; a script over budget continues next step.
    static constexpr int kBudgetPerStep = 20'000;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace eng
