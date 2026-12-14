#include "engine/render/SceneRenderer.hpp"

#include <algorithm>

#include "engine/assets/AssetManager.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/CameraRig.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

std::optional<Camera3D> primaryCamera(const Scene& scene, float alpha) {
    const auto& reg = scene.registry();
    std::optional<Camera3D> fallback;
    for (auto [e, cam, t] : reg.view<const CameraComponent, const TransformComponent>().each()) {
        const auto pose = hierarchy::worldPose(reg, e, alpha); // a camera attached to a player follows it
        const Camera3D c{pose.position, Vector3Add(pose.position, forwardOf(pose.rotation)),
                         Vector3RotateByQuaternion({0, 1, 0}, pose.rotation), cam.fov, CAMERA_PERSPECTIVE};
        const auto* shake = reg.try_get<CameraShake>(e);
        const Camera3D view = shake ? applyShake(c, shake->trauma, GetTime()) : c;
        if (cam.primary) return view;
        if (!fallback) fallback = view;
    }
    return fallback;
}

RenderStats SceneRenderer::draw(const Scene& scene, float alpha, const Camera3D& view) {
    RenderStats stats;
    const auto& reg = scene.registry();
    const auto& assets = scene.assets();
    draws_.clear();
    // Sky first (behind everything); when it drives the light, materials see its sun/moon.
    const WorldSettings& world = scene.world();
    Environment env = world.environment;
    if (world.sky.enabled) {
        const SkyState sky = evaluateSky(world.sky, scene.skyClock());
        if (world.sky.drivesLight) env = skyEnvironment(env, sky);
        sky_.draw(view, world.sky, sky, env.exposure, static_cast<float>(GetTime()));
    }
    materials_.setEnvironment(env);
    materials_.beginFrame(view.position, static_cast<float>(GetTime()));

    for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>(entt::exclude<Inactive>).each()) {
        const Model* src = assets.get(mr.model);
        if (!src) continue;

        draws_.push_back({&mr, src, MatrixMultiply(src->transform, hierarchy::worldMatrix(reg, e, alpha))});
    }

    // Grouped by material so each instance's parameters are uploaded once per frame.
    std::ranges::sort(draws_, {}, [](const Draw& d) -> const std::string& { return d.renderer->material; });
    for (const Draw& d : draws_) {
        const Material& material = materials_.bind(d.renderer->material, d.renderer->tint);
        for (int i = 0; i < d.model->meshCount; ++i) DrawMesh(d.model->meshes[i], material, d.transform);
        stats.drawCalls += static_cast<uint32_t>(d.model->meshCount);
    }
    draws_.clear();
    return stats;
}

} // namespace eng
