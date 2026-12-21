#include "engine/render/PostProcessVolumes.hpp"

#include <cmath>

#include <raymath.h>

#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

bool insideVolume(const Matrix& world, Vector3 eye) {
    const Vector3 p = Vector3Transform(eye, MatrixInvert(world)); // in the unit cube's space
    return std::fabs(p.x) <= 0.5f && std::fabs(p.y) <= 0.5f && std::fabs(p.z) <= 0.5f;
}

const PostProcess* activePostProcess(const Scene& scene, Vector3 eye) {
    const auto& reg = scene.registry();
    const PostProcess* best = nullptr;
    entt::entity bestEntity = entt::null;
    for (auto [e, v] : reg.view<const PostProcess>(entt::exclude<Inactive>).each()) {
        if (!v.unbound && !(reg.all_of<TransformComponent>(e) && insideVolume(hierarchy::worldMatrix(reg, e), eye))) continue;
        if (!best || v.priority > best->priority || (v.priority == best->priority && entt::to_integral(e) > entt::to_integral(bestEntity)))
            best = &v, bestEntity = e;
    }
    return best;
}

PostSettings applyPostProcess(PostSettings base, const PostProcess& v) {
    const PostSettings& s = v.settings;
    const PostProcess::Overrides& o = v.overrides;
    if (o.tonemap) base.tonemap = s.tonemap;
    if (o.bloom) base.bloom = s.bloom;
    if (o.reflections) base.reflections = s.reflections;
    if (o.lightShafts) base.lightShafts = s.lightShafts;
    if (o.effects) base.effects = s.effects;
    return base;
}

} // namespace eng
