#include "engine/render/Occlusion.hpp"

#include <algorithm>
#include <cmath>

#include <raymath.h>

#include "engine/core/Profiler.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/render/PostChain.hpp"
#include "engine/render/ShaderBuild.hpp"

namespace eng {

namespace {
constexpr int kDepthUnit = 9;
} // namespace

OcclusionCuller::~OcclusionCuller() { release(); }

void OcclusionCuller::release() {
    for (Slot& s : slots_) gfx::freeReadback(s.readback), s.pending = false;
    if (grid_.id) freeTarget(grid_);
    grid_ = {};
    if (shader_.id) gfx::unloadProgram(shader_);
    if (compute_) gfx::unloadComputeProgram(compute_);
    shader_ = {}, compute_ = 0, tried_ = false, ready_ = false;
}

bool OcclusionCuller::compile() {
    tried_ = true;
    const shader::Reader read = [this](const std::string& key) { return materials_.read(key); };
    if (gfx::caps().compute) { // preferred: no render target, no pixel readback
        const auto cs = shader::preprocess("engine:shaders/occlusion_hiz.comp", read, shader::Dialect::Compute);
        if (cs.problems.empty()) compute_ = gfx::loadComputeProgram(cs.code.c_str());
        if (compute_) {
            locComputeDepth_ = gfx::uniformLocation(compute_, "depthTexture");
            const char* names[4] = {"sourceW", "sourceH", "targetW", "targetH"};
            for (int i = 0; i < 4; ++i) locComputeSize_[i] = gfx::uniformLocation(compute_, names[i]);
            return true;
        }
    }
    const auto vs = shader::preprocess("engine:shaders/post.vs", read, shader::native());
    const auto fs = shader::preprocess("engine:shaders/occlusion_hiz.fs", read, shader::native());
    if (!vs.problems.empty() || !fs.problems.empty()) return false;
    const Shader s = gfx::loadProgram(vs.code.c_str(), fs.code.c_str(), shader::bindings(vs, fs));
    if (!s.id || gfx::isDefault(s)) {
        TraceLog(LOG_WARNING, "RENDER: occlusion_hiz.fs failed to compile: no occlusion culling");
        return false;
    }
    shader_ = s;
    locDepth_ = GetShaderLocation(s, "depthTexture"), locSource_ = GetShaderLocation(s, "sourceSize"), locTarget_ = GetShaderLocation(s, "targetSize");
    return true;
}

bool OcclusionCuller::shrinkOnCompute(unsigned depthTexture, int width, int height, int w, int h, gfx::Readback& into) {
    const size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * sizeof(float);
    if (into.buffer && (into.width != w || into.height != h)) gfx::freeReadback(into);
    if (!into.buffer) into.buffer = gfx::createStorageBuffer(nullptr, bytes), into.width = w, into.height = h;
    if (!into.buffer) return false;
    gfx::bindTexture(kDepthUnit, depthTexture);
    gfx::useProgram(compute_);
    gfx::setUniformInt(compute_, locComputeDepth_, kDepthUnit);
    const int sizes[4] = {width, height, w, h};
    for (int i = 0; i < 4; ++i) gfx::setUniformInt(compute_, locComputeSize_[i], sizes[i]);
    gfx::bindStorageBuffer(7, into.buffer);
    gfx::dispatchCompute(static_cast<unsigned>((w + 7) / 8), static_cast<unsigned>((h + 7) / 8));
    gfx::memoryBarrier(gfx::Barrier::BufferUpdate); // the map sees what it wrote
    gfx::bindStorageBuffer(7, 0);
    gfx::useProgram(0);
    gfx::unbindTexture(kDepthUnit);
    return gfx::startBufferReadback(into);
}

void OcclusionCuller::capture(unsigned depthTexture, int width, int height, const Matrix& viewProj, Vector3 eye) {
    if (!depthTexture || width < 16 || height < 16) return;
    if (!shader_.id && !compute_ && (tried_ || !compile())) return;
    Slot& slot = slots_[next_];
    if (slot.pending) return; // the GPU is three frames behind: skip this one
    const int w = std::min(kWidth, width), h = std::max(8, static_cast<int>(std::lround(static_cast<float>(w) * static_cast<float>(height) / static_cast<float>(width))));
    if (compute_) {
        if (!shrinkOnCompute(depthTexture, width, height, w, h, slot.readback)) return;
        slot.viewProj = viewProj, slot.eye = eye, slot.pending = true;
        next_ = (next_ + 1) % slots_.size();
        return;
    }
    if (grid_.texture.width != w || grid_.texture.height != h) {
        if (grid_.id) freeTarget(grid_);
        grid_ = makeTarget(w, h, PIXELFORMAT_UNCOMPRESSED_R32, false);
        if (!grid_.id) return;
        SetTextureFilter(grid_.texture, TEXTURE_FILTER_POINT);
    }
    const int source[2] = {width, height}, target[2] = {w, h};
    BeginTextureMode(grid_);
    gfx::setBlending(false);
    gfx::bindTexture(kDepthUnit, depthTexture);
    gfx::setUniform(shader_, locDepth_, &kDepthUnit, gfx::Uniform::Int);
    gfx::setUniform(shader_, locSource_, source, gfx::Uniform::IVec2);
    gfx::setUniform(shader_, locTarget_, target, gfx::Uniform::IVec2);
    BeginShaderMode(shader_);
    DrawRectangle(0, 0, w, h, WHITE); // every cell: the shader reads gl_FragCoord
    EndShaderMode();
    gfx::unbindTexture(kDepthUnit);
    gfx::setBlending(true);
    EndTextureMode();
    if (!gfx::startReadback(slot.readback, grid_.id, w, h)) return;
    slot.viewProj = viewProj, slot.eye = eye, slot.pending = true;
    next_ = (next_ + 1) % slots_.size();
}

void OcclusionCuller::update(Vector3 eye) {
    ENG_PROFILE("Occlusion Readback");
    // The newest readback that's done (older ones too, oldest first, so the newest wins).
    for (size_t k = 0; k < slots_.size(); ++k) {
        Slot& s = slots_[(next_ + k) % slots_.size()];
        if (!s.pending) continue;
        if (mips_.empty() || sizes_[0][0] != s.readback.width || sizes_[0][1] != s.readback.height) {
            mips_.assign(1, std::vector<float>(static_cast<size_t>(s.readback.width) * static_cast<size_t>(s.readback.height)));
            sizes_.assign(1, {s.readback.width, s.readback.height});
        }
        if (!gfx::finishReadback(s.readback, mips_[0])) continue;
        s.pending = false;
        viewProj_ = s.viewProj, eye_ = s.eye, ready_ = true;
        // The mips: each cell the farthest of the (up to) four under it.
        mips_.resize(1), sizes_.resize(1);
        while (sizes_.back()[0] > 1 || sizes_.back()[1] > 1) {
            const auto [pw, ph] = sizes_.back();
            const int w = std::max(1, (pw + 1) / 2), h = std::max(1, (ph + 1) / 2);
            std::vector<float> m(static_cast<size_t>(w) * static_cast<size_t>(h));
            const std::vector<float>& p = mips_.back();
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    float far = 0.0f;
                    for (int dy = 0; dy < 2; ++dy)
                        for (int dx = 0; dx < 2; ++dx)
                            far = std::max(far, p[static_cast<size_t>(std::min(2 * y + dy, ph - 1) * pw + std::min(2 * x + dx, pw - 1))]);
                    m[static_cast<size_t>(y * w + x)] = far;
                }
            mips_.push_back(std::move(m)), sizes_.push_back({w, h});
        }
    }
    jumped_ = Vector3Distance(eye, eye_) > kMaxJump; // seen from too far away: parallax could uncover anything
}

bool OcclusionCuller::hidden(Vector3 c, Vector3 e) const {
    if (!ready_ || jumped_ || mips_.empty()) return false;
    const Matrix& m = viewProj_;
    float x0 = INFINITY, x1 = -INFINITY, y0 = INFINITY, y1 = -INFINITY, nearest = INFINITY;
    for (int i = 0; i < 8; ++i) {
        const Vector3 p{c.x + ((i & 1) ? e.x : -e.x), c.y + ((i & 2) ? e.y : -e.y), c.z + ((i & 4) ? e.z : -e.z)};
        const float cw = m.m3 * p.x + m.m7 * p.y + m.m11 * p.z + m.m15;
        if (cw <= 1e-3f) return false; // reaches behind the camera
        const float cx = (m.m0 * p.x + m.m4 * p.y + m.m8 * p.z + m.m12) / cw, cy = (m.m1 * p.x + m.m5 * p.y + m.m9 * p.z + m.m13) / cw,
                    cz = (m.m2 * p.x + m.m6 * p.y + m.m10 * p.z + m.m14) / cw;
        x0 = std::min(x0, cx), x1 = std::max(x1, cx), y0 = std::min(y0, cy), y1 = std::max(y1, cy);
        nearest = std::min(nearest, cz * 0.5f + 0.5f); // as the depth buffer stores it
    }
    if (x1 < -1.0f || x0 > 1.0f || y1 < -1.0f || y0 > 1.0f) return false; // outside the view that was seen: unknown
    if (nearest <= 0.0f) return false;
    // Its rectangle in cells, at the mip where it spans at most 4 across (a handful of lookups whatever its size).
    const auto [w, h] = sizes_[0];
    int cx0 = static_cast<int>(std::floor((std::max(x0, -1.0f) * 0.5f + 0.5f) * static_cast<float>(w)));
    int cx1 = static_cast<int>(std::floor((std::min(x1, 1.0f) * 0.5f + 0.5f) * static_cast<float>(w)));
    int cy0 = static_cast<int>(std::floor((std::max(y0, -1.0f) * 0.5f + 0.5f) * static_cast<float>(h)));
    int cy1 = static_cast<int>(std::floor((std::min(y1, 1.0f) * 0.5f + 0.5f) * static_cast<float>(h)));
    cx0 = std::clamp(cx0, 0, w - 1), cx1 = std::clamp(cx1, 0, w - 1), cy0 = std::clamp(cy0, 0, h - 1), cy1 = std::clamp(cy1, 0, h - 1);
    size_t level = 0;
    while (level + 1 < mips_.size() && std::max(cx1 - cx0, cy1 - cy0) > 3) cx0 >>= 1, cx1 >>= 1, cy0 >>= 1, cy1 >>= 1, ++level;
    const auto [lw, lh] = sizes_[level];
    const std::vector<float>& grid = mips_[level];
    for (int y = cy0; y <= std::min(cy1, lh - 1); ++y)
        for (int x = cx0; x <= std::min(cx1, lw - 1); ++x)
            if (nearest <= grid[static_cast<size_t>(y * lw + x)]) return false; // in front of what's there somewhere
    return true;
}

} // namespace eng
