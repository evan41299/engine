#pragma once
#include <string>

#include <entt/entity/registry.hpp>

#include "engine/physics/PhysicsWorld.hpp"

namespace eng {

class AssetManager;

/// An ECS world plus its physics world. Systems run in fixedUpdate while simulating;
/// when not simulating (editor edit mode) no physics bodies exist.
class Scene {
public:
    explicit Scene(AssetManager& assets);
    ~Scene();
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    /// New entity with Tag + TransformComponent.
    entt::entity create(std::string name = "Entity");
    void destroy(entt::entity e);
    /// Removes everything and starts numbering entities from scratch (stop scripts first:
    /// observers others connected to the registry are dropped).
    void clear();

    void fixedUpdate(float dt);

    void setSimulating(bool on);
    [[nodiscard]] bool simulating() const noexcept { return simulating_; }

    /// Rebuild an entity's physics body after editing its RigidBody/Collider/TransformComponent.
    void invalidateBody(entt::entity e);

    [[nodiscard]] entt::registry& registry() noexcept { return registry_; }
    [[nodiscard]] const entt::registry& registry() const noexcept { return registry_; }
    [[nodiscard]] AssetManager& assets() noexcept { return assets_; }
    [[nodiscard]] const AssetManager& assets() const noexcept { return assets_; }
    [[nodiscard]] PhysicsWorld& physics() noexcept { return physics_; }
    [[nodiscard]] const PhysicsWorld& physics() const noexcept { return physics_; }

    /// Moves an entity's body to match its TransformComponent (keeps velocity).
    void syncBodyToTransform(entt::entity e);

private:
    void createPendingBodies();
    void onBodyDestroyed(entt::registry& reg, entt::entity e);

    AssetManager& assets_;
    PhysicsWorld physics_;    // declared before registry_: outlives it
    entt::registry registry_;
    bool simulating_ = false;
};

} // namespace eng
