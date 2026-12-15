#include "engine/render/SceneRenderer.hpp"

#include <algorithm>

#include <rlgl.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/core/Profiler.hpp"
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

SceneRenderer::~SceneRenderer() {
    if (depthShader_.id && depthShader_.id != rlGetShaderIdDefault()) UnloadShader(depthShader_);
    if (depthMaterial_.maps) MemFree(depthMaterial_.maps);
}

void SceneRenderer::depthPrepass() {
    if (!depthTried_) {
        depthTried_ = true;
        const auto vs = materials_.read("engine:shaders/depth.vs"), fs = materials_.read("engine:shaders/depth.fs");
        if (vs && fs) depthShader_ = LoadShaderFromMemory(vs->c_str(), fs->c_str());
        if (!depthShader_.id || depthShader_.id == rlGetShaderIdDefault()) {
            TraceLog(LOG_WARNING, "RENDER: no depth prepass shader (content/shaders/depth.vs/.fs): drawing without one");
            depthShader_ = {};
        }
        depthMaterial_ = LoadMaterialDefault();
    }
    if (!depthShader_.id) return;
    ENG_PROFILE_GPU("Depth Prepass");
    depthMaterial_.shader = depthShader_;
    rlColorMask(false, false, false, false);
    const std::string* last = nullptr;
    bool opaque = true;
    for (const Draw& d : draws_) { // sorted by material: one lookup per material
        if (!last || *last != d.renderer->material) last = &d.renderer->material, opaque = materials_.opaque(*last);
        if (!opaque) continue;
        for (int i = 0; i < d.model->meshCount; ++i) DrawMesh(d.model->meshes[i], depthMaterial_, d.transform);
    }
    rlDrawRenderBatchActive();
    rlColorMask(true, true, true, true);
}

void SceneRenderer::setLighting(const LightingSettings& lighting) {
    lighting_ = lighting;
    if (lighting_.method != Illumination::CascadedShadows) shadows_.release(); // give the atlas back
    gi_.configure(lighting_.gi);
}

void SceneRenderer::prepare(const Scene& scene, float alpha, const Camera3D& view, float aspect) {
    const auto& reg = scene.registry();
    const auto& assets = scene.assets();
    // Lighting first: when the sky drives the light, materials (and shadows) follow its sun/moon.
    const WorldSettings& world = scene.world();
    env_ = world.environment;
    skyState_.reset();
    if (world.sky.enabled) {
        skyState_ = evaluateSky(world.sky, scene.skyClock());
        if (world.sky.drivesLight) env_ = skyEnvironment(env_, *skyState_, world.sky);
    }

    ENG_PROFILE("Collect Draws");
    draws_.clear();
    for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>(entt::exclude<Inactive>).each())
        if (const Model* src = assets.get(mr.model))
            draws_.push_back({&mr, src, MatrixMultiply(src->transform, hierarchy::worldMatrix(reg, e, alpha))});
    // Grouped by material so each instance's parameters are uploaded once per frame.
    std::ranges::sort(draws_, {}, [](const Draw& d) -> const std::string& { return d.renderer->material; });

    // Global illumination: takes the probes re-lit during the last frame, starts the next round on the workers.
    static const std::vector<PointLight> kNone;
    const std::vector<PointLight>& glow = lighting_.emitters.enabled ? emitters_.collect(scene, lighting_.emitters.range) : kNone;
    gi_.update(scene, env_, skyState_ ? &*skyState_ : nullptr, world.sky, view.position, glow, lighting_.emitters.range);
    pickPointLights(glow, view.position, pointLights_);

    shadowed_ = false;
    switch (lighting_.method) {
    case Illumination::None: break;
    case Illumination::CascadedShadows: {
        if (env_.lightIntensity <= 0.0f) break; // nothing to block
        ENG_PROFILE_GPU("Shadow Maps");
        casters_.clear();
        for (const Draw& d : draws_) casters_.push_back({d.model, d.transform});
        const shader::Reader read = [this](const std::string& key) { return materials_.read(key); };
        shadowed_ = shadows_.render(casters_, view, aspect, env_.lightDir, lighting_.shadows, read).count > 0;
        break;
    }
    }
}

RenderStats SceneRenderer::draw(const Scene& scene, const Camera3D& view) {
    ENG_PROFILE("Draw Scene");
    RenderStats stats;
    if (skyState_) sky_.draw(view, scene.world().sky, *skyState_, env_.exposure, static_cast<float>(GetTime()), hdr_); // behind everything
    materials_.setEnvironment(env_);
    materials_.beginFrame(view.position, Vector3Subtract(view.target, view.position), static_cast<float>(GetTime()));
    materials_.setHdrOutput(hdr_);
    if (shadowed_) materials_.setShadows(shadows_.frame());
    if (gi_.frame().active()) materials_.setGI(gi_.frame());
    materials_.setPointLights(pointLights_);
    if (prepass_) depthPrepass();

    for (const Draw& d : draws_) {
        const Material& material = materials_.bind(d.renderer->material, d.renderer->tint);
        for (int i = 0; i < d.model->meshCount; ++i) DrawMesh(d.model->meshes[i], material, d.transform);
        stats.drawCalls += static_cast<uint32_t>(d.model->meshCount);
    }
    stats.shadowDrawCalls = shadowed_ ? shadows_.drawCalls() : 0;
    return stats;
}

} // namespace eng
