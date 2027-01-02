#include "engine/render/Shadows.hpp"
#include "engine/render/Pieces.hpp"
#include "engine/core/Profiler.hpp"
#include "engine/gfx/Gfx.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <tuple>

#include <raymath.h>

namespace eng {

ShadowRenderer::~ShadowRenderer() {
    release();
    if (valid_) gfx::unloadProgram(shader_);
    if (material_.maps) MemFree(material_.maps);
    if (instancedShader_.id) gfx::unloadProgram(instancedShader_);
    if (instancedMaterial_.maps) MemFree(instancedMaterial_.maps);
    if (piecesShader_.id) gfx::unloadProgram(piecesShader_);
    if (piecesMaterial_.maps) MemFree(piecesMaterial_.maps);
}

void ShadowRenderer::release() {
    if (fbo_) gfx::destroyFramebuffer(fbo_); // also frees the attached depth texture
    fbo_ = 0;
    depth_ = {};
    frame_.count = frame_.far = 0;
    far_.valid = false; // its tile went with the atlas
}

void ShadowRenderer::compile(const shader::Reader& read) {
    tried_ = true;
    const auto vs = shader::preprocess("engine:shaders/shadow.vs", read, shader::native());
    const auto fs = shader::preprocess("engine:shaders/shadow.fs", read, shader::native());
    if (!vs.problems.empty() || !fs.problems.empty()) {
        TraceLog(LOG_WARNING, "SHADOWS: content/shaders/shadow.vs/.fs missing: no shadows");
        return;
    }
    shader_ = gfx::loadProgram(vs.code.c_str(), fs.code.c_str(), shader::bindings(vs, fs));
    valid_ = shader_.id != 0 && !gfx::isDefault(shader_);
    if (!valid_) return TraceLog(LOG_WARNING, "SHADOWS: depth shader failed to compile: no shadows");
    material_ = LoadMaterialDefault();
    material_.shader = shader_;
    // The variants (include/instancing.glsl): instanced runs and broken things' pieces. One that fails: ordinary draws only
    // (instanced) or no shadows from pieces.
    const auto variant = [&](const char* define, Shader& s, Material& m) {
        s = gfx::loadProgram(withDefine(vs.code, define).c_str(), fs.code.c_str(), shader::bindings(vs, fs));
        if (gfx::isDefault(s)) s = {};
        m = LoadMaterialDefault(), m.shader = s;
    };
    variant("INSTANCED", instancedShader_, instancedMaterial_);
    variant("PIECES", piecesShader_, piecesMaterial_);
}

bool ShadowRenderer::ensureTarget(int width, int height) {
    if (fbo_ && depth_.width == width && depth_.height == height) return true;
    release();
    fbo_ = gfx::createFramebuffer();
    if (!fbo_) return false;
    depth_ = {gfx::createDepthTexture(width, height), width, height, 1, 19 /* depth */};
    gfx::attach(fbo_, depth_.id, -1);
    if (!depth_.id || !gfx::framebufferComplete(fbo_)) {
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

namespace {

/// The Static casters (what the far map draws of each, where, and its revision), whatever order they come in: the
/// draw list is re-sorted as the camera moves, and the view's level of detail changes with distance, neither of which
/// changes the far map. Changes when one moves, appears or goes.
uint64_t staticSignature(std::span<const ShadowRenderer::Caster> casters) {
    uint64_t sum = 0, count = 0;
    for (const ShadowRenderer::Caster& c : casters) {
        if (!c.isStatic) continue;
        uint64_t h = 1469598103934665603ULL;
        const auto mix = [&](const void* data, size_t n) {
            const auto* b = static_cast<const unsigned char*>(data);
            for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ULL;
        };
        const Model* drawn = c.farModel ? c.farModel : c.model;
        mix(&drawn, sizeof drawn);
        mix(&c.transform, sizeof c.transform);
        mix(&c.revision, sizeof c.revision);
        mix(c.material.data(), c.material.size()); // only set for materials that move vertices: their shape
        h ^= h >> 33, h *= 0xff51afd7ed558ccdULL, h ^= h >> 33; // spread before summing: order-free, duplicates still count
        sum += h, ++count;
    }
    return sum ^ (count * 0x9e3779b97f4a7c15ULL);
}

} // namespace

void ShadowRenderer::gather(int tile, const Cascade& cs, bool staticOnly, Vector3 dir) {
    const auto [right, up] = lightBasis(dir);
    picked_.clear();
    for (const Placed& p : placed_) {
        if (staticOnly ? !p.caster->isStatic : tile >= p.caster->cascades) continue;
        // Outside the map's square sideways: can't shadow anything in it. (Anything in front along the
        // light can, so depth isn't culled.)
        const Vector3 d = Vector3Subtract(p.center, cs.center);
        const float reach = cs.radius + p.radius;
        if (std::fabs(Vector3DotProduct(d, right)) > reach || std::fabs(Vector3DotProduct(d, up)) > reach) continue;
        picked_.push_back({staticOnly && p.caster->farModel ? p.caster->farModel : p.caster->model, &p.caster->transform, p.caster->material, p.caster->pieceBase});
    }
    // Identical models (and depth materials) side by side
    std::ranges::sort(picked_, [](const Picked& a, const Picked& b) { return std::tie(a.model, a.material) < std::tie(b.model, b.material); });
    for (size_t k = 0; k < picked_.size();) {
        const Picked& head = picked_[k];
        const uint32_t first = instances_.size();
        if (head.pieceBase >= 0) { // its own draw
            instances_.add(Instance::make(*head.transform));
            runs_.push_back({tile, head.model, first, 1, {}, head.pieceBase});
            ++k;
            continue;
        }
        for (; k < picked_.size() && picked_[k].model == head.model && picked_[k].material == head.material && picked_[k].pieceBase < 0; ++k)
            instances_.add(Instance::make(*picked_[k].transform));
        runs_.push_back({tile, head.model, first, instances_.size() - first, head.material});
    }
}

void ShadowRenderer::drawRuns(std::span<const Cascade* const> tiles, int tileCount, int res, const DepthMaterials& depthMaterials) {
    const bool instancing = instancing_.enabled && instancedShader_.id;
    if (instancing) {
        ENG_PROFILE("Shadows: Upload Instances");
        instances_.upload();
    }
    ENG_PROFILE("Shadows: Draws");
    int bound = -1;
    for (const Run& r : runs_) {
        if (r.tile != bound) {
            bound = r.tile;
            const Cascade& cs = *tiles[static_cast<size_t>(r.tile)];
            const Vector4 t = atlasTile(r.tile, tileCount);
            gfx::viewport(static_cast<int>(t.x * static_cast<float>(depth_.width)), static_cast<int>(t.y * static_cast<float>(depth_.height)), res, res);
            gfx::setProjectionMatrix(cs.proj);
            gfx::setViewMatrix(cs.view);
        }
        const Model& m = *r.model;
        if (r.pieceBase >= 0) {
            if (piecesShader_.id) drawPieces(m, piecesMaterial_, instances_.items()[r.first].matrix(), r.pieceBase), drawCalls_ += static_cast<uint32_t>(m.meshCount);
            continue;
        }
        if (!r.material.empty() && depthMaterials) { // its vertices move: one by one with its own depth variant
            const Material* dm = depthMaterials(r.material);
            for (uint32_t i = r.first; i < r.first + r.count; ++i)
                for (int k = 0; k < m.meshCount; ++k) gfx::drawMesh(m.meshes[k], dm ? *dm : material_, instances_.items()[i].matrix());
            drawCalls_ += r.count * static_cast<uint32_t>(m.meshCount);
            continue;
        }
        if (instancing && static_cast<int>(r.count) >= std::max(instancing_.minBatch, 2)) {
            for (int k = 0; k < m.meshCount; ++k) instances_.draw(m.meshes[k], instancedMaterial_, r.first, r.count);
            drawCalls_ += static_cast<uint32_t>(m.meshCount), instancedDrawCalls_ += static_cast<uint32_t>(m.meshCount);
            continue;
        }
        for (uint32_t i = r.first; i < r.first + r.count; ++i)
            for (int k = 0; k < m.meshCount; ++k) gfx::drawMesh(m.meshes[k], material_, instances_.items()[i].matrix());
        drawCalls_ += r.count * static_cast<uint32_t>(m.meshCount);
    }
}

const ShadowFrame& ShadowRenderer::render(std::span<const Caster> casters, const Camera3D& view, float aspect, Vector3 lightDir,
                                          const ShadowSettings& s, const shader::Reader& read, const DepthMaterials& depthMaterials) {
    if (!tried_) compile(read);
    frame_.count = frame_.far = 0;
    drawCalls_ = instancedDrawCalls_ = 0;
    const Vector3 dir = Vector3Normalize(lightDir);
    if (!valid_ || dir.y > -0.02f) return frame_; // light at or under the horizon: nothing sensible to cast

    const int n = fitCascades(view, aspect, dir, s, cascades_);
    const int res = std::clamp(s.resolution, 256, 8192);
    const int tiles = n + (s.farShadows ? 1 : 0);
    const auto [cols, rows] = atlasGrid(tiles);
    if (!ensureTarget(res * cols, res * rows)) return frame_; // a new atlas drops the far cache (release)

    // The far map is cached: redrawn only when it no longer fits what it's for.
    const float farRadius = std::max(s.farDistance, s.distance * 1.5f);
    const uint64_t statics = s.farShadows ? staticSignature(casters) : 0;
    const Vector3 moved = Vector3Subtract(view.position, far_.focus);
    const bool farRedraw = s.farShadows &&
                           (!far_.valid || far_.tile != n || far_.resolution != res || far_.radius != farRadius || far_.statics != statics ||
                            Vector3DotProduct(dir, far_.dir) < std::cos(0.25f * DEG2RAD) || // the light turned (time of day)
                            Vector3Length(moved) > farRadius * 0.25f);                       // the camera left the middle

    // World-space bounding sphere of every caster, once (not per cascade).
    placed_.clear();
    for (const Caster& c : casters) {
        const Vector4 b = c.sphere.w >= 0.0f ? c.sphere : bounds(*c.model);
        const Matrix& t = c.transform;
        const float scale = std::sqrt(std::max({t.m0 * t.m0 + t.m1 * t.m1 + t.m2 * t.m2, t.m4 * t.m4 + t.m5 * t.m5 + t.m6 * t.m6,
                                                t.m8 * t.m8 + t.m9 * t.m9 + t.m10 * t.m10}));
        placed_.push_back({&c, Vector3Transform({b.x, b.y, b.z}, t), b.w * scale});
    }

    gfx::flush();
    const Matrix proj0 = gfx::projectionMatrix(), view0 = gfx::viewMatrix();
    gfx::bindFramebuffer(fbo_);
    gfx::setDepthTest(true);
    gfx::setCulling(false); // single-sided meshes (planes, leaves) still cast
    const auto tilePixels = [&](int i) {
        const Vector4 t = atlasTile(i, tiles);
        return std::array<int, 2>{static_cast<int>(t.x * static_cast<float>(depth_.width)), static_cast<int>(t.y * static_cast<float>(depth_.height))};
    };
    ENG_PROFILE_COUNT("Shadow casters", casters.size());
    ENG_PROFILE_COUNT("Far shadow map redrawn", farRedraw ? 1 : 0);
    {
        ENG_PROFILE("Shadows: Clear"); // a driver that's behind may wait here
        if (!s.farShadows || farRedraw) { // everything
            gfx::viewport(0, 0, depth_.width, depth_.height);
            gfx::clearColorAndDepth();
        } else { // just the cascades' tiles: the far map stays
            gfx::setScissor(true);
            for (int i = 0; i < n; ++i) {
                const auto [x, y] = tilePixels(i);
                gfx::viewport(x, y, res, res);
                gfx::setScissor(true, x, y, res, res);
                gfx::clearColorAndDepth();
            }
            gfx::setScissor(false);
        }
    }
    // Every map's casters first, so the instances go to the GPU in one upload; then the draws.
    instances_.clear();
    runs_.clear();
    std::array<const Cascade*, kMaxShadowTiles> maps{};
    {
        ENG_PROFILE("Shadows: Pick Casters");
        for (int i = 0; i < n; ++i) gather(i, *(maps[static_cast<size_t>(i)] = &cascades_[static_cast<size_t>(i)]), false, dir);
        if (farRedraw) {
            far_ = {true, fitFar(view.position, dir, farRadius, res, s.bias), view.position, dir, farRadius, n, res, statics};
            gather(n, *(maps[static_cast<size_t>(n)] = &far_.cascade), true, dir);
            ++farRedraws_;
        }
    }
    drawRuns(maps, tiles, res, depthMaterials);
    if (!s.farShadows) far_.valid = false;
    gfx::flush();
    gfx::setCulling(true);
    gfx::bindFramebuffer(0);
    gfx::viewport(0, 0, GetRenderWidth(), GetRenderHeight());
    gfx::setProjectionMatrix(proj0);
    gfx::setViewMatrix(view0);

    frame_.count = n;
    frame_.map = depth_;
    for (int i = 0; i < n; ++i) {
        const Cascade& cs = cascades_[static_cast<size_t>(i)];
        frame_.matrices[static_cast<size_t>(i)] = cs.receiver;
        frame_.atlas[static_cast<size_t>(i)] = atlasTile(i, tiles);
        frame_.splits[static_cast<size_t>(i)] = cs.splitFar;
        frame_.texels[static_cast<size_t>(i)] = cs.texel;
    }
    frame_.params = {std::clamp(s.blend, 0.0f, 0.5f), s.normalBias, static_cast<float>(std::clamp(s.softness, 0, 3)), std::clamp(s.strength, 0.0f, 1.0f)};
    frame_.farParams = {};
    if (s.farShadows && far_.valid) {
        // Fade out before the map's edge: it's centred on where the camera was, which may be up to a
        // quarter of its range away by now.
        frame_.far = 1;
        frame_.matrices[static_cast<size_t>(n)] = far_.cascade.receiver;
        frame_.atlas[static_cast<size_t>(n)] = atlasTile(n, tiles);
        frame_.farParams = {1.0f, farRadius * 0.55f, far_.cascade.texel, farRadius * 0.7f};
    }
    return frame_;
}

} // namespace eng
