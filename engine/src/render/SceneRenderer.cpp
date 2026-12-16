#include "engine/render/SceneRenderer.hpp"
#include "engine/render/ShaderBuild.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <rlgl.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/core/Profiler.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/CameraRig.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

std::optional<Camera3D> playerCamera(const Scene& scene, PlayerId player, float alpha) {
    const auto& reg = scene.registry();
    entt::entity best = entt::null;
    int bestRank = 1 << 30;
    for (auto [e, cam] : reg.view<const CameraComponent>().each()) {
        if (!reg.all_of<TransformComponent>(e)) continue;
        const PlayerId owner = hierarchy::ownerOf(reg, e);
        // theirs, then shared, then anyone's; primary first within each; then the oldest entity
        const int rank = (owner == player ? 0 : owner == kAnyPlayer ? 2 : 4) + (cam.primary ? 0 : 1);
        if (rank < bestRank || (rank == bestRank && entt::to_integral(e) < entt::to_integral(best))) best = e, bestRank = rank;
    }
    if (best == entt::null) return std::nullopt;
    const auto pose = hierarchy::worldPose(reg, best, alpha); // a camera attached to a player follows it
    const Camera3D c{pose.position, Vector3Add(pose.position, forwardOf(pose.rotation)),
                     Vector3RotateByQuaternion({0, 1, 0}, pose.rotation), reg.get<CameraComponent>(best).fov, CAMERA_PERSPECTIVE};
    const auto* shake = reg.try_get<CameraShake>(best);
    return shake ? applyShake(c, shake->trauma, GetTime()) : c;
}

std::optional<Camera3D> primaryCamera(const Scene& scene, float alpha) { return playerCamera(scene, 0, alpha); }

SceneRenderer::~SceneRenderer() {
    if (depthShader_.id && depthShader_.id != rlGetShaderIdDefault()) UnloadShader(depthShader_);
    if (depthMaterial_.maps) MemFree(depthMaterial_.maps);
}

void SceneRenderer::drawDepth() {
    if (!depthTried_) {
        depthTried_ = true;
        const shader::Reader read = [this](const std::string& key) { return materials_.read(key); };
        const auto vs = materials_.read("engine:shaders/depth.vs");
        const auto fs = shader::preprocess("engine:shaders/depth.fs", read, shader::native());
        if (vs && fs.problems.empty()) depthShader_ = LoadShaderFromMemory(vs->c_str(), fs.code.c_str());
        if (!depthShader_.id || depthShader_.id == rlGetShaderIdDefault()) {
            TraceLog(LOG_WARNING, "RENDER: no depth prepass shader (content/shaders/depth.vs/.fs): drawing without one");
            depthShader_ = {};
        }
        depthMaterial_ = LoadMaterialDefault();
    }
    if (!depthShader_.id) return;
    depthMaterial_.shader = depthShader_;
    const std::string* last = nullptr;
    bool opaque = true;
    for (const Draw& d : draws_) { // sorted by material: one lookup per material
        if (!d.visible) continue;
        if (!last || *last != d.renderer->material) last = &d.renderer->material, opaque = materials_.opaque(*last);
        if (!opaque) continue;
        for (int i = 0; i < d.model->meshCount; ++i) DrawMesh(d.model->meshes[i], depthMaterial_, d.transform);
    }
    rlDrawRenderBatchActive();
}

void SceneRenderer::depthOnlyPrepass() { // depth only, into the target draw() is drawing to
    ENG_PROFILE_GPU("Depth Prepass");
    rlColorMask(false, false, false, false);
    drawDepth();
    rlColorMask(true, true, true, true);
}

void SceneRenderer::drawPrepass(const Camera3D& view) {
    (void)view;
    prepassView_ = rlGetMatrixModelview(); // what BeginMode3D(view) set: positions rebuilt from depth must match exactly
    prepassProjection_ = rlGetMatrixProjection();
    rlDisableColorBlend(); // the G-buffer holds data (normal, depth in alpha): raylib's default alpha blending would mix it
    drawDepth();
    rlEnableColorBlend();
    prepassDone_ = true;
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
            draws_.push_back({&mr, src, MatrixMultiply(src->transform, hierarchy::worldMatrix(reg, e, alpha)), true, e});
    // Frustum culling: a mesh whose world box is outside any plane of the view isn't drawn (or prepassed).
    {
        const Matrix vp = MatrixMultiply(MatrixLookAt(view.position, view.target, view.up),
                                         MatrixPerspective(view.fovy * DEG2RAD, aspect, RL_CULL_DISTANCE_NEAR, RL_CULL_DISTANCE_FAR));
        const std::array<float, 4> r0{vp.m0, vp.m4, vp.m8, vp.m12}, r1{vp.m1, vp.m5, vp.m9, vp.m13}, r2{vp.m2, vp.m6, vp.m10, vp.m14},
            r3{vp.m3, vp.m7, vp.m11, vp.m15};
        std::array<std::array<float, 4>, 6> planes{}; // clip = vp * p: inside when -w <= x, y, z <= w
        for (size_t i = 0; i < 4; ++i) {
            planes[0][i] = r3[i] + r0[i], planes[1][i] = r3[i] - r0[i];
            planes[2][i] = r3[i] + r1[i], planes[3][i] = r3[i] - r1[i];
            planes[4][i] = r3[i] + r2[i], planes[5][i] = r3[i] - r2[i];
        }
        culled_ = 0;
        for (Draw& d : draws_) {
            auto [it, fresh] = bounds_.try_emplace(d.model);
            if (fresh) it->second = GetModelBoundingBox(*d.model);
            const BoundingBox& b = it->second;
            const Vector3 c = Vector3Scale(Vector3Add(b.min, b.max), 0.5f), e = Vector3Scale(Vector3Subtract(b.max, b.min), 0.5f);
            const Vector3 wc = Vector3Transform(c, d.transform); // world box: centre + |matrix| * extent
            const Matrix& m = d.transform;
            const Vector3 we{std::abs(m.m0) * e.x + std::abs(m.m4) * e.y + std::abs(m.m8) * e.z,
                             std::abs(m.m1) * e.x + std::abs(m.m5) * e.y + std::abs(m.m9) * e.z,
                             std::abs(m.m2) * e.x + std::abs(m.m6) * e.y + std::abs(m.m10) * e.z};
            d.visible = true;
            for (const auto& p : planes)
                if (p[0] * wc.x + p[1] * wc.y + p[2] * wc.z + p[3] + std::abs(p[0]) * we.x + std::abs(p[1]) * we.y + std::abs(p[2]) * we.z < 0) {
                    d.visible = false;
                    ++culled_;
                    break;
                }
        }
    }
    // Per-player visibility (split screen): hidden like culled meshes, so they still cast shadows.
    if (viewer_ != kAnyPlayer)
        for (Draw& d : draws_) {
            if (!d.visible || d.renderer->visibleTo == Visibility::Everyone) continue;
            const bool mine = hierarchy::ownerOf(reg, d.entity) == viewer_;
            d.visible = d.renderer->visibleTo == Visibility::Owner ? mine : !mine;
        }
    // Grouped by material so each instance's parameters are uploaded once per frame.
    std::ranges::sort(draws_, {}, [](const Draw& d) -> const std::string& { return d.renderer->material; });

    // Global illumination: takes the probes re-lit during the last frame, starts the next round on the workers.
    static const std::vector<PointLight> kNone;
    const std::vector<PointLight>& glow = lighting_.emitters.enabled ? emitters_.collect(scene, lighting_.emitters.range) : kNone;
    if (!borrowedGI_) // a view borrowing another's GI reads what that view updated this frame
        gi_.update(scene, env_, skyState_ ? &*skyState_ : nullptr, world.sky, giFocus_.value_or(view.position), glow, lighting_.emitters.range);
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
    if (gi().frame().active()) materials_.setGI(gi().frame());
    materials_.setPointLights(pointLights_);
    if (giBuffer_.active() && gi().frame().active()) materials_.setGIBuffer(giBuffer_);
    giBuffer_ = {};
    if (ao_.active()) materials_.setContactShadows(ao_);
    ao_ = {};
    if (prepass_ && !prepassDone_) depthOnlyPrepass();
    prepassDone_ = false;

    for (const Draw& d : draws_) {
        if (!d.visible) continue;
        const Material& material = materials_.bind(d.renderer->material, d.renderer->tint);
        for (int i = 0; i < d.model->meshCount; ++i) DrawMesh(d.model->meshes[i], material, d.transform);
        stats.drawCalls += static_cast<uint32_t>(d.model->meshCount);
    }
    stats.shadowDrawCalls = shadowed_ ? shadows_.drawCalls() : 0;
    stats.culled = culled_;
    return stats;
}

} // namespace eng
