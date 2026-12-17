#pragma once
#include <array>
#include <filesystem>
#include <vector>

#include <raylib.h>

#include "engine/render/Environment.hpp"
#include "engine/render/GIFrame.hpp"
#include <swaggi/settings.h>

namespace eng {

class MaterialLibrary;

/// The depth+normal prepass's targets and the half-resolution GI built from them, for one view.
///
///     buffers.ensure(w, h, sceneTarget.depth.id);          // the scene target's depth texture, shared
///     BeginTextureMode(buffers.gbuffer()); ... renderer.drawPrepass(camera) ...
///     if (buffers.resolveGI(gi, env, view, proj, eye, forward)) renderer.setGIBuffer(buffers.giBuffer());
///
/// The G-buffer's depth is the scene target's own depth texture, so the lit pass draws over the
/// prepass's depth without redrawing it, and the normals sit beside it.
class ViewBuffers {
public:
    explicit ViewBuffers(MaterialLibrary& materials) noexcept : materials_(materials) {}
    ~ViewBuffers();
    ViewBuffers(const ViewBuffers&) = delete;
    ViewBuffers& operator=(const ViewBuffers&) = delete;

    /// Targets for a w x h scene whose depth texture is `depth`. False if they can't be made.
    bool ensure(int w, int h, unsigned depth);
    [[nodiscard]] RenderTexture2D& gbuffer() noexcept { return gbuffer_; }

    /// One GI lookup per 2x2 pixels from the prepass (content/shaders/gi_resolve.fs): `view` and
    /// `projection` are the matrices the prepass drew with. Call outside any render target.
    bool resolveGI(const GIFrame& gi, const Environment& env, const Matrix& view, const Matrix& projection, Vector3 eye, Vector3 forward);
    /// Contact shadows from the prepass: SwaGI's GTAO (swaggi_gtao.fs) then its depth-aware blur, both
    /// reading our G-buffer through include/gtao_gbuffer.glsl. Call outside any render target.
    bool resolveContactShadows(const SwagGI::AOSettings& settings, const Matrix& view, const Matrix& projection);
    [[nodiscard]] AOFrame aoFrame() const noexcept { return {ao_.texture.id, aoScale_, aoMultiBounce_}; }

    [[nodiscard]] GIBuffer giBuffer() const noexcept { return {{half_.texture.id, extra_[0], extra_[1]}, gbuffer_.texture.id}; }
    // G-buffer: rgb = 0.5 + 0.5 world normal, a = view depth (0 = nothing drawn); depth shared with the scene target.

    void release();

private:
    void compile();
    struct Pass { // a full-screen shader built from SwaGI's file with our G-buffer adapter, hot reloaded
        Shader shader{};
        std::vector<std::filesystem::path> files;
        std::vector<std::filesystem::file_time_type> stamps;
        bool tried = false;
    };
    void build(Pass& pass, const char* swaggiFile);
    bool ready(Pass& pass, const char* swaggiFile);

    MaterialLibrary& materials_;
    RenderTexture2D gbuffer_{}, half_{}, aoRaw_{}, ao_{};
    Pass gtao_, blur_;
    int aoScale_ = 1;
    bool aoMultiBounce_ = true;
    double nextAOPoll_ = 0;
    unsigned depth_ = 0;
    std::array<unsigned, 2> extra_{}; // half_'s second and third color targets
    Shader shader_{};
    bool tried_ = false;
    std::vector<std::filesystem::path> files_;
    std::vector<std::filesystem::file_time_type> stamps_;
    double nextPoll_ = 0;
    struct Locs {
        int normals = -1, atlas = -1, fullSize = -1, viewPos = -1, viewForward = -1, viewRight = -1, viewUp = -1;
        int sky = -1, ground = -1;
        int focus = -1, intensity = -1, levelCount = -1, probeDim = -1, spacing = -1, base = -1, offset = -1, fade = -1, normalBias = -1, visMargin = -1;
    } locs_;
};

} // namespace eng
