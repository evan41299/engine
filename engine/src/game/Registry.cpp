#include "engine/game/Registry.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <tuple>
#include <unordered_set>

#include "engine/anim/Animator.hpp"
#include "engine/game/Fields.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

namespace eng::game {

namespace {

/// The engine's own components: SceneSerializer writes these itself (keep in step with its list).
constexpr std::array<std::string_view, 19> kReserved{"Id",       "Parent", "Tag",    "Transform", "MeshRenderer", "RigidBody",       "Collider",
                                                     "Script",   "Camera", "CameraArm", "Owner",  "PlayerStart",  "PlanarReflection", "Streaming",
                                                     "ParticleEmitter", "Light", "PostProcess", "SequencePlayer", "BonePose"};

/// Systems switched off after throwing (until the next Start).
std::unordered_set<std::string>& broken() {
    static std::unordered_set<std::string> set;
    return set;
}

} // namespace

entt::registry& Context::registry() const { return scene.registry(); }
PlayerId Context::ownerOf(entt::entity e) const { return hierarchy::ownerOf(scene.registry(), e); }

Registry& registry() {
    static Registry r;
    static const bool engineComponents = r.addComponent<Animator>(); // the engine's own, saved through fields() like game components
    (void)engineComponents;
    return r;
}

bool Registry::reserved(std::string_view name) { return std::ranges::contains(kReserved, name); }

bool Registry::addComponent(ComponentType type) {
    if (type.name.empty() || reserved(type.name) || component(type.name)) {
        TraceLog(LOG_ERROR, "GAME: component name '%s' is %s", type.name.c_str(), reserved(type.name) ? "the engine's own" : "taken or empty");
        return false;
    }
    components_.push_back(std::move(type));
    return true;
}

bool Registry::addSystem(SystemType system) {
    if (!system.run || system.name.empty()) return false;
    const auto at = std::ranges::upper_bound(systems_, system, [](const SystemType& a, const SystemType& b) {
        return std::tie(a.phase, a.order, a.name) < std::tie(b.phase, b.order, b.name);
    });
    systems_.insert(at, std::move(system));
    return true;
}

bool Registry::removeSystem(std::string_view name) {
    return std::erase_if(systems_, [&](const SystemType& s) { return s.name == name; }) > 0;
}

const ComponentType* Registry::component(std::string_view name) const {
    const auto it = std::ranges::find(components_, name, &ComponentType::name);
    return it == components_.end() ? nullptr : &*it;
}

void run(Phase phase, Context& ctx) {
    if (phase == Phase::Start) broken().clear();
    for (const SystemType& s : registry().systems()) {
        if (s.phase != phase || broken().contains(s.name)) continue;
        try {
            s.run(ctx);
        } catch (const std::exception& e) {
            TraceLog(LOG_ERROR, "GAME: system '%s' threw: %s (off until the next Play)", s.name.c_str(), e.what());
            broken().insert(s.name);
        }
    }
}

} // namespace eng::game
