#include "engine/render/Shadows.hpp"

#include <algorithm>
#include <cmath>

#include <raymath.h>
#include <rlgl.h>

namespace eng {

ShadowRenderer::~ShadowRenderer() {
    release();
    if (valid_) UnloadShader(shader_);
    if (material_.maps) MemFree(material_.maps);
}

void ShadowRenderer::release() {
    if (fbo_) rlUnloadFramebuffer(fbo_); // also frees the attached depth texture
    fbo_ = 0;
    depth_ = {};
    frame_.count = 0;
}

void ShadowRenderer::compile(const shader::Reader& read) {
    tried_ = true;
    const auto vs = shader::preprocess("engine:shaders/shadow.vs", read, shader::native());
    const auto fs = shader::preprocess("engine:shaders/shadow.fs", read, shader::native());
    if (!vs.problems.empty() || !fs.problems.empty()) {
        TraceLog(LOG_WARNING, "SHADOWS: content/shaders/shadow.vs/.fs missing: no shadows");
        return;
    }
    shader_ = LoadShaderFromMemory(vs.code.c_str(), fs.code.c_str());
    valid_ = shader_.id != 0 && shader_.id != rlGetShaderIdDefault();
    if (!valid_) return TraceLog(LOG_WARNING, "SHADOWS: depth shader failed to compile: no shadows");
    material_ = LoadMaterialDefault();
    material_.shader = shader_;
}

bool ShadowRenderer::ensureTarget(int width, int height) {
    if (fbo_ && depth_.width == width && depth_.height == height) return true;
    release();
    fbo_ = rlLoadFramebuffer();
    if (!fbo_) return false;
    depth_ = {rlLoadTextureDepth(width, height, false), width, height, 1, 19 /* depth */};
    rlFramebufferAttach(fbo_, depth_.id, RL_ATTACHMENT_DEPTH, RL_ATTACHMENT_TEXTURE2D, 0);
    if (!depth_.id || !rlFramebufferComplete(fbo_)) {
        TraceLog(LOG_WARNING, "SHADOWS: couldn't create a %dx%d shadow map", width, height);
        release();
        return false;
    }
    TraceLog(LOG_INFO, "SHADOWS: %dx%d shadow atlas", width, height);
    return true;
}

Vector4 ShadowRenderer::bounds(const Model& m) {
    const void* key = m.meshCount ? static_cast<const void*>(m.meshes[0].vertices) : &m;
    if (const auto it = bounds_.find(key); it != bounds_.end()) return it->second;
    BoundingBox b{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    for (int i = 0; i < m.meshCount; ++i) {
        const BoundingBox mb = GetMeshBoundingBox(m.meshes[i]);
        b = {Vector3Min(b.min, mb.min), Vector3Max(b.max, mb.max)};
    }
    if (m.meshCount == 0) b = {};
    const Vector3 c = Vector3Scale(Vector3Add(b.min, b.max), 0.5f);
    return bounds_[key] = {c.x, c.y, c.z, Vector3Distance(c, b.max)};
}

const ShadowFrame& ShadowRenderer::render(std::span<const Caster> casters, const Camera3D& view, float aspect, Vector3 lightDir,
                                          const ShadowSettings& s, const shader::Reader& read) {
    if (!tried_) compile(read);
    frame_.count = 0;
    drawCalls_ = 0;
    const Vector3 dir = Vector3Normalize(lightDir);
    if (!valid_ || dir.y > -0.02f) return frame_; // light at or under the horizon: nothing sensible to cast

    const int n = fitCascades(view, aspect, dir, s, cascades_);
    const int res = std::clamp(s.resolution, 256, 8192);
    const auto [cols, rows] = atlasGrid(n);
    if (!ensureTarget(res * cols, res * rows)) return frame_;

    // World-space bounding sphere of every caster, once (not per cascade).
    placed_.clear();
    for (const Caster& c : casters) {
        const Vector4 b = bounds(*c.model);
        const Matrix& t = c.transform;
        const float scale = std::sqrt(std::max({t.m0 * t.m0 + t.m1 * t.m1 + t.m2 * t.m2, t.m4 * t.m4 + t.m5 * t.m5 + t.m6 * t.m6,
                                                t.m8 * t.m8 + t.m9 * t.m9 + t.m10 * t.m10}));
        placed_.push_back({&c, Vector3Transform({b.x, b.y, b.z}, t), b.w * scale});
    }

    rlDrawRenderBatchActive();
    const Matrix proj0 = rlGetMatrixProjection(), view0 = rlGetMatrixModelview();
    rlEnableFramebuffer(fbo_);
    rlViewport(0, 0, depth_.width, depth_.height);
    rlClearScreenBuffers();
    rlEnableDepthTest();
    rlDisableBackfaceCulling(); // single-sided meshes (planes, leaves) still cast
    const auto [right, up] = lightBasis(dir);
    for (int i = 0; i < n; ++i) {
        const Cascade& cs = cascades_[static_cast<size_t>(i)];
        const Vector4 tile = atlasTile(i, n);
        rlViewport(static_cast<int>(tile.x * static_cast<float>(depth_.width)), static_cast<int>(tile.y * static_cast<float>(depth_.height)), res, res);
        rlSetMatrixProjection(cs.proj);
        rlSetMatrixModelview(cs.view);
        for (const Placed& p : placed_) {
            // Outside the map's square sideways: can't shadow anything in this slice. (Anything in
            // front along the light can, so depth isn't culled.)
            const Vector3 d = Vector3Subtract(p.center, cs.center);
            const float reach = cs.radius + p.radius;
            if (std::fabs(Vector3DotProduct(d, right)) > reach || std::fabs(Vector3DotProduct(d, up)) > reach) continue;
            const Model& m = *p.caster->model;
            for (int k = 0; k < m.meshCount; ++k) DrawMesh(m.meshes[k], material_, p.caster->transform);
            drawCalls_ += static_cast<uint32_t>(m.meshCount);
        }
    }
    rlDrawRenderBatchActive();
    rlEnableBackfaceCulling();
    rlDisableFramebuffer();
    rlViewport(0, 0, GetRenderWidth(), GetRenderHeight());
    rlSetMatrixProjection(proj0);
    rlSetMatrixModelview(view0);

    frame_.count = n;
    frame_.map = depth_;
    for (int i = 0; i < n; ++i) {
        const Cascade& cs = cascades_[static_cast<size_t>(i)];
        frame_.matrices[static_cast<size_t>(i)] = cs.receiver;
        frame_.atlas[static_cast<size_t>(i)] = atlasTile(i, n);
        frame_.splits[static_cast<size_t>(i)] = cs.splitFar;
        frame_.texels[static_cast<size_t>(i)] = cs.texel;
    }
    frame_.params = {std::clamp(s.blend, 0.0f, 0.5f), s.normalBias, static_cast<float>(std::clamp(s.softness, 0, 3)), std::clamp(s.strength, 0.0f, 1.0f)};
    return frame_;
}

} // namespace eng
