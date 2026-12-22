#pragma once
#include <concepts>
#include <deque>
#include <source_location>
#include <filesystem>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include <entt/entity/registry.hpp>

#include "engine/game/Fields.hpp"

namespace eng {

class Input;
class Scene;

/// Game code: components and systems written in C++, in a project's code/ folder (compiled into its
/// editor and player) or anywhere else linked in. Everything registers itself at start-up:
///
///     ENGINE_COMPONENT(Health);                       // a struct with kName and fields()
///     ENGINE_SYSTEM("Regen", Tick, regenerate);       // void regenerate(eng::game::Context&)
namespace game {

/// A struct the engine can save, show and script: default-constructible, a kName (its name in scene
/// files, the Inspector and scripts) and a fields() list. A struct with no fields is a tag
/// (`struct Enemy { kName; void fields(Fields&) {} }`): it's there or it isn't.
template <class C>
concept Component = std::default_initializable<C> && requires(C c, Fields& f) {
    { C::kName } -> std::convertible_to<const char*>;
    c.fields(f);
};

/// A registered component type, type-erased.
struct ComponentType {
    std::string name;
    void* (*get)(entt::registry&, entt::entity);     ///< the component, or nullptr
    void (*emplace)(entt::registry&, entt::entity);  ///< default-constructed (replaces one there)
    void (*remove)(entt::registry&, entt::entity);
    void (*fields)(void* component, Fields&);
    const char* sourceFile = ""; ///< where it was registered (the API reference links there)
    int sourceLine = 0;
};

/// When a system runs. Tick and PhysicsStep are the simulation (game state changes here only);
/// Frame is presentation (cameras, effects, UI). See core/Layer.hpp.
enum class Phase {
    Start,       ///< once when Play starts (after the scene loads, before scripts start)
    Tick,        ///< each game tick, before scripts: same rate and same InputFrame (Project Settings > Game > Simulation > Script Rate)
    PhysicsStep, ///< after each physics step (Physics Rate); no input
    Frame,       ///< once per rendered frame: presentation only
    Stop,        ///< once when Play stops (before scripts stop)
    Join,        ///< a player joined (every starting player too), after their character spawned: ctx.player
    Leave,       ///< a player left (drop out), before their character goes: ctx.player
};

/// What a system gets.
struct Context {
    Scene& scene;
    Input& input; ///< this tick's input, per player: input.pressed("jump", ctx.ownerOf(e))
    float dt;     ///< seconds this phase covers (0 for Start/Stop/Join)
    PlayerId player = kAnyPlayer; ///< Join: who joined
    [[nodiscard]] entt::registry& registry() const;
    /// The player controlling `e` (its Owner, or the nearest above it; else player one).
    [[nodiscard]] PlayerId ownerOf(entt::entity e) const;
};

struct SystemType {
    std::string name;
    Phase phase;
    void (*run)(Context&);
    int order = 0; ///< lower first; ties by name (registration order across files is unspecified)
};

class Registry {
public:
    template <Component C>
    bool addComponent(std::source_location where = std::source_location::current()) {
        return addComponent({C::kName,
                             [](entt::registry& r, entt::entity e) -> void* {
                                 if constexpr (std::is_empty_v<C>) { // a tag: EnTT stores no instance, so hand out a shared one
                                     static C tag;
                                     return r.all_of<C>(e) ? &tag : nullptr;
                                 } else {
                                     return r.try_get<C>(e);
                                 }
                             },
                             [](entt::registry& r, entt::entity e) { r.emplace_or_replace<C>(e); },
                             [](entt::registry& r, entt::entity e) { r.remove<C>(e); },
                             [](void* c, Fields& f) { static_cast<C*>(c)->fields(f); },
                             where.file_name(), static_cast<int>(where.line())});
    }
    /// False (and logged) for a name already taken, by the engine's own components or another type.
    bool addComponent(ComponentType type);
    bool addSystem(SystemType system);
    /// A plugin module taking its system back when the plugin is turned off.
    bool removeSystem(std::string_view name);

    [[nodiscard]] const ComponentType* component(std::string_view name) const;
    [[nodiscard]] const std::deque<ComponentType>& components() const noexcept { return components_; }
    /// Systems in run order.
    [[nodiscard]] const std::vector<SystemType>& systems() const noexcept { return systems_; }
    /// Component names the engine itself saves (Transform, Script...): not available to game code.
    [[nodiscard]] static bool reserved(std::string_view name);

private:
    std::deque<ComponentType> components_; // deque: pointers stay valid as types are added
    std::vector<SystemType> systems_;
};

/// The one registry (created on first use, so registering from static initializers is safe).
[[nodiscard]] Registry& registry();

/// The project whose code/ folder this program was built with, and how many .cpp files it had.
/// Defined in game_module (cmake/GameModule.cmake): only programs linking eng::game have them.
[[nodiscard]] std::filesystem::path builtInProject();
[[nodiscard]] int builtInSourceCount();

/// Runs every system of a phase, in order. A system that throws is reported and switched off until
/// the next Start, so one broken system can't take the editor down.
void run(Phase phase, Context& ctx);

} // namespace game
} // namespace eng

#define ENG_GAME_CAT2(a, b) a##b
#define ENG_GAME_CAT(a, b) ENG_GAME_CAT2(a, b)
/// Registers a game component (at namespace scope, in a .cpp).
#define ENGINE_COMPONENT(Type) \
    [[maybe_unused]] static const bool ENG_GAME_CAT(engGameComponent_, __COUNTER__) = ::eng::game::registry().addComponent<Type>()
/// Registers a system: ENGINE_SYSTEM("Name", Tick, function). Phases: Start, Tick, PhysicsStep, Frame, Stop.
#define ENGINE_SYSTEM(name, phase, fn) ENGINE_SYSTEM_ORDERED(name, phase, 0, fn)
/// The same with an order: lower runs first within the phase.
#define ENGINE_SYSTEM_ORDERED(name, phase, order, fn)                                                                      \
    [[maybe_unused]] static const bool ENG_GAME_CAT(engGameSystem_, __COUNTER__) =                                        \
        ::eng::game::registry().addSystem({name, ::eng::game::Phase::phase, fn, order})
