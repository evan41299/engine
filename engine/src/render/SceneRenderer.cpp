#include "engine/render/SceneRenderer.hpp"

#include <algorithm>

#include "engine/assets/AssetManager.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

std::optional<Camera3D> primaryCamera(const Scene& scene, float alpha) {
    const auto& reg = scene.registry();
    std::optional<Camera3D> fallback;
    for (auto [e, cam, t] : reg.view<const CameraComponent, const TransformComponent>().each()) {
        TransformComponent pose = t;
        if (const auto* prev = reg.try_get<PreviousPose>(e)) {
            pose.position = Vector3Lerp(prev->position, t.position, alpha);
            pose.rotation = QuaternionNlerp(prev->rotation, t.rotation, alpha);
        }
        const Camera3D c{pose.position, Vector3Add(pose.position, forwardOf(pose)),
                         Vector3RotateByQuaternion({0, 1, 0}, pose.rotation), cam.fov, CAMERA_PERSPECTIVE};
        if (cam.primary) return c;
        if (!fallback) fallback = c;
    }
    return fallback;
}

RenderStats SceneRenderer::draw(const Scene& scene, float alpha, const Camera3D& view) {
    RenderStats stats;
    const auto& reg = scene.registry();
    const auto& assets = scene.assets();
    draws_.clear();
    materials_.beginFrame(view.position, static_cast<float>(GetTime()));

    for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>().each()) {
        const Model* src = assets.get(mr.model);
        if (!src) continue;

        TransformComponent pose = t;
        if (const auto* prev = reg.try_get<PreviousPose>(e)) {
            pose.position = Vector3Lerp(prev->position, t.position, alpha);
            pose.rotation = QuaternionNlerp(prev->rotation, t.rotation, alpha);
        }

        draws_.push_back({&mr, src, MatrixMultiply(src->transform, pose.matrix())});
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
