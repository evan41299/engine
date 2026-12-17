// The Demo's own C++. Every .cpp in a project's code/ folder is compiled into its editor and player
// (cmake/GameModule.cmake). Components show up under Add Component > Game (C++), save with the level
// and are readable from Swag (me.readField("Follow", "speed")); systems run during Play.
#include <engine/game/Registry.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>

#include <algorithm>

#include <raymath.h>

namespace {

using namespace eng;

/// Turns the entity steadily: the smallest possible component + system.
struct Spin {
    static constexpr const char* kName = "Spin";
    Vector3 axis{0, 1, 0};
    float degreesPerSecond = 90.0f;

    void fields(Fields& f) {
        f("axis", axis, {.tip = "Local axis it turns around"});
        f("degreesPerSecond", degreesPerSecond, {.min = -720, .max = 720});
    }
};
ENGINE_COMPONENT(Spin);

void spin(game::Context& ctx) {
    for (auto [e, s, t] : ctx.registry().view<const Spin, TransformComponent>().each()) {
        if (Vector3Length(s.axis) < 1e-4f) continue;
        const Quaternion step = QuaternionFromAxisAngle(Vector3Normalize(s.axis), s.degreesPerSecond * DEG2RAD * ctx.dt);
        t.rotation = QuaternionNormalize(QuaternionMultiply(t.rotation, step));
    }
}
ENGINE_SYSTEM("Spin", Tick, spin);

/// Glides after another entity and stops short of it. The target is an EntityRef: pick it in the
/// Inspector or drag it in from the Hierarchy; it stays pointed at the same entity across saves.
struct Follow {
    static constexpr const char* kName = "Follow";
    EntityRef target;
    float speed = 3.0f;
    float stopDistance = 1.5f;
    float height = 1.0f;

    void fields(Fields& f) {
        f("target", target);
        f("speed", speed, {.min = 0, .max = 20, .tip = "Meters per second"});
        f("stopDistance", stopDistance, {.min = 0, .max = 10});
        f("height", height, {.min = -5, .max = 5, .tip = "Hovers this far above the target's position"});
    }
};
ENGINE_COMPONENT(Follow);

void follow(game::Context& ctx) {
    auto& reg = ctx.registry();
    for (auto [e, f] : reg.view<const Follow>().each()) {
        const entt::entity target = ctx.scene.find(f.target.id);
        if (target == entt::null || target == e) continue;
        const Vector3 here = hierarchy::worldPose(reg, e).position;
        Vector3 goal = hierarchy::worldPose(reg, target).position;
        goal.y += f.height;
        const Vector3 to = Vector3Subtract(goal, here);
        const float distance = Vector3Length(to);
        if (distance <= f.stopDistance) continue;
        const float step = std::min(f.speed * ctx.dt, distance - f.stopDistance);
        hierarchy::setWorldPosition(reg, e, Vector3Add(here, Vector3Scale(to, step / distance)));
        if (reg.all_of<PhysicsBody>(e)) ctx.scene.syncBodyToTransform(e); // a kinematic body rides along
    }
}
ENGINE_SYSTEM("Follow", Tick, follow);

} // namespace
