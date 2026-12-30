#pragma once
#include <map>
#include <memory>
#include <optional>
#include <vector>
#include <string>
#include <unordered_map>

#include <entt/entity/registry.hpp>

#include "engine/debug/DebugDraw.hpp"
#include "engine/physics/PhysicsWorld.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/WorldSettings.hpp"

namespace eng {

class AssetManager;
class SceneSubsystem;

/// An ECS world plus its physics world. Systems run in fixedUpdate while simulating;
/// when not simulating (editor edit mode) no physics bodies exist.
class Scene {
public:
    explicit Scene(AssetManager& assets);
    ~Scene();
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    /// New entity with Tag, TransformComponent and an EntityId: `id` if it's free, else a fresh one.
    /// (Any EntityId added to the registry is made unique the same way.)
    entt::entity create(std::string name = "Entity", EntityId id = {});
    /// The entity with this id, or entt::null.
    [[nodiscard]] entt::entity find(EntityId id) const;
    /// The entity's id ({} for an invalid entity).
    [[nodiscard]] EntityId idOf(entt::entity e) const;
    /// Destroys the entity and everything attached under it.
    void destroy(entt::entity e);
    /// Removes everything, resets World Settings and starts numbering entities from scratch
    /// (stop scripts first: observers others connected to the registry are dropped).
    void clear();

    /// This level's World Settings. Call applyWorld() after changing gravity.
    /// Debug drawing for this scene (engine/debug/DebugDraw.hpp): C++ systems and the `debug` script device.
    [[nodiscard]] DebugDraw& debug() const noexcept { return debug_; }
    [[nodiscard]] WorldSettings& world() noexcept { return world_; }
    [[nodiscard]] const WorldSettings& world() const noexcept { return world_; }
    void applyWorld();

    /// Slow motion / fast forward for the simulation (1 = normal). Owners pass it to
    /// Application::setTimeScale; scripts set it with time.scale. Runtime only.
    [[nodiscard]] float timeScale() const noexcept { return timeScale_; }
    void setTimeScale(float s) noexcept { timeScale_ = s < 0.0f ? 0.0f : s; }

    /// Solver sub-steps per physics step (project setting).
    void setSubSteps(int n) noexcept { subSteps_ = n; }
    /// Physics steps taken since the scene started simulating (lets others notice new steps).
    [[nodiscard]] uint64_t physicsSteps() const noexcept { return physicsSteps_; }

    /// Hours the sky has moved past WorldSettings::sky.timeOfDay (runtime, never saved). While
    /// simulating, fixedUpdate moves it (game state); the editor's preview moves it per frame.
    [[nodiscard]] double skyClock() const noexcept { return skyClock_; }
    void setSkyClock(double hours) noexcept { skyClock_ = hours; }
    void advanceSky(float realSeconds) noexcept { skyClock_ += static_cast<double>(realSeconds) * world_.sky.timeScale / 3600.0; }
    /// Editor preview of passing time (the viewport's play button). Runtime only.
    [[nodiscard]] bool skyPreview() const noexcept { return skyPreview_; }
    void setSkyPreview(bool on) noexcept { skyPreview_ = on; }

    void fixedUpdate(float dt);

    void setSimulating(bool on);
    [[nodiscard]] bool simulating() const noexcept { return simulating_; }

    /// Rebuild an entity's physics body after editing its RigidBody/Collider/TransformComponent.
    void invalidateBody(entt::entity e);
    /// A blast at `at`: scene subsystems react first (Destruction breaks things), then every dynamic body within
    /// `radius` is thrown away from it with its share of `energy` joules (all of it at the middle, none at the edge).
    /// Returns how many bodies it pushed.
    int explode(Vector3 at, float radius, float energy);

    /// A cloud of dust (crumbling, a blast): billowing puffs drawn with the weather's spray (lit, carried by the wind
    /// and eddies), `rate` a second for `duration` seconds within `radius` of `at`, drifting with `velocity`.
    struct DustCloud {
        Vector3 at{};
        float radius = 0.5f;
        float rate = 80.0f;     // puffs a second
        float duration = 0.6f;  // s it keeps puffing
        float size = 1.0f;      // times a puff's size (about 0.4 m born, 1.6 m at its end)
        Color color{120, 112, 104, 210};
        Vector3 velocity{};     // m/s: it moves (with what's crumbling)
        float age = 0.0f;
    };
    void dust(const DustCloud& cloud);
    /// The clouds still puffing (the renderer spawns from them).
    [[nodiscard]] const std::vector<DustCloud>& dustClouds() const noexcept { return dust_; }
    /// The entity's physics body, made now if it has RigidBody + Collider but none yet (spawned this
    /// tick: bodies are otherwise made at the next physics step). Null: not a physics entity / not simulating.
    const PhysicsBody* ensureBody(entt::entity e);

    [[nodiscard]] entt::registry& registry() noexcept { return registry_; }
    [[nodiscard]] const entt::registry& registry() const noexcept { return registry_; }
    [[nodiscard]] AssetManager& assets() noexcept { return assets_; }
    [[nodiscard]] const AssetManager& assets() const noexcept { return assets_; }
    [[nodiscard]] PhysicsWorld& physics() noexcept { return physics_; }
    [[nodiscard]] const PhysicsWorld& physics() const noexcept { return physics_; }

    // ---- Plugins' scene subsystems (SceneSubsystem.hpp: the terrain, ...) ----
    /// This scene's subsystems, made for every registered one (caught up on each call). They hold
    /// runtime caches, so const code (the renderer) may use them.
    [[nodiscard]] const std::vector<std::unique_ptr<SceneSubsystem>>& subsystems() const;
    /// The subsystem of type T, or null (its plugin is off).
    template <class T> [[nodiscard]] T* subsystem() const {
        for (const auto& s : subsystems())
            if (auto* t = dynamic_cast<T*>(s.get())) return t;
        return nullptr;
    }
    /// Ground height at (x, z) from the first subsystem with ground there (the terrain); 0 without.
    [[nodiscard]] float groundHeight(float x, float z) const;
    /// Where a ray first meets any subsystem's ground.
    [[nodiscard]] std::optional<Vector3> raycastGround(Vector3 from, Vector3 direction, float maxDistance = 10000.0f) const;
    /// Plugin settings in the scene file's "world" (key -> JSON text): the subsystems' own, and those
    /// kept for plugins that are off. The scene serializer uses these.
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> pluginSettings() const;
    void setPluginSettings(const std::string& key, const std::string& json);

    /// Moves an entity's body to match its world pose (keeps velocity).
    void syncBodyToTransform(entt::entity e);

private:
    mutable DebugDraw debug_; // drawing is allowed from const code (debug.* from anywhere)
    std::vector<DustCloud> dust_;
    void createPendingBodies();
    void createBody(entt::entity e);
    /// A Hull collider's points: its mesh's vertices, scaled (body space).
    [[nodiscard]] std::vector<Vec3f> hullPoints(entt::entity e, Vector3 scale) const;
    void updateCameraArms(float dt);
    void syncSubsystems() const;
    void onBodyDestroyed(entt::registry& reg, entt::entity e);
    void connectSignals();
    void onIdAdded(entt::registry& reg, entt::entity e);
    void onIdRemoved(entt::registry& reg, entt::entity e);

    AssetManager& assets_;
    PhysicsWorld physics_;    // declared before registry_: outlives it
    entt::registry registry_;
    WorldSettings world_;
    std::unordered_map<uint64_t, entt::entity> byId_;
    double skyClock_ = 0.0;
    bool skyPreview_ = false;
    int subSteps_ = 4;
    float timeScale_ = 1.0f;
    uint64_t physicsSteps_ = 0;
    bool simulating_ = false;
    // Last: they go first (they may still hold bodies in physics_).
    mutable std::vector<std::unique_ptr<SceneSubsystem>> subsystems_;
    mutable std::vector<std::string> subsystemNames_;              // the registration each came from
    mutable std::map<std::string, std::string> pluginSettings_;    // settings of subsystems not here (key -> JSON)
    mutable uint64_t subsystemGeneration_ = 0;
};

} // namespace eng
