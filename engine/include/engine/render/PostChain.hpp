#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <raylib.h>

#include "engine/render/MaterialLibrary.hpp"
#include "engine/render/PostSettings.hpp"
#include "engine/scene/CameraLens.hpp"

namespace eng {

/// A color target, optionally with a depth texture: its own (sharedDepth == 0) or one shared with
/// other targets. Null on failure.
[[nodiscard]] RenderTexture2D makeTarget(int w, int h, int format, bool withDepth, unsigned sharedDepth = 0);
/// Frees a target. Shared depth is detached first so it survives (raylib deletes attached depth).
void freeTarget(RenderTexture2D& t, bool sharedDepth = false);

/// This frame's view, for the passes that read depth: depth of field and effects using sceneDepth()
/// / sceneNormal() / sceneWorldPos() (content/shaders/post.fs).
struct PostView {
    unsigned gbuffer = 0; // the prepass G-buffer (ViewBuffers): 0 = none this frame (depth reads give "nothing")
    Vector3 position{}, forward{0, 0, -1};
    Vector3 right{1, 0, 0}, up{0, 1, 0}; // scaled by the tangent of the half field of view
    Matrix viewProj{};                  // the prepass's (world -> clip), for marching reflections
    Vector3 lightDir{0, -1, 0};         // the sun's light travels this way (light shafts)
    std::optional<lens::DepthOfField> dof;
    unsigned clouds = 0; // the volumetric clouds this frame (CloudRenderer::result: a = transmittance): light shafts only from clear sky
};

/// Post processing for one view: owns its render targets and runs
///
///   scene (HDR) -> [reflections, light shafts] -> [depth of field] -> bloom -> tonemap -> effects
///   -> [upscale -> @stage(output) effects]
///
/// Effects are .post.glsl files compiled by the MaterialLibrary (hot reload, parameters, errors).
/// Every render-stage pass writes a target that shares the scene's depth buffer, so editor
/// overlays drawn afterwards are still hidden behind geometry. Needs a GL context.
class PostChain {
public:
    explicit PostChain(MaterialLibrary& materials) noexcept : materials_(materials) {}
    ~PostChain();
    PostChain(const PostChain&) = delete;
    PostChain& operator=(const PostChain&) = delete;

    void setSettings(const PostSettings& settings);
    void setView(const PostView& view) noexcept { view_ = view; }
    [[nodiscard]] const PostView& view() const noexcept { return view_; }
    [[nodiscard]] const PostSettings& settings() const noexcept { return settings_; }

    /// The target to render the scene into (color + depth), sized w x h. Float when HDR is on
    /// and the GPU can render to it; check hdr() after calling.
    RenderTexture2D& sceneTarget(int w, int h);
    [[nodiscard]] bool hdr() const noexcept { return hdrActive_; }

    /// Bloom, tonemap and render-stage effects. Returns the result (render size, shares the scene's depth).
    RenderTexture2D& runRender(float time, float exposure);
    /// Upscales `image` to outW x outH and runs @stage(output) effects; with none enabled, returns
    /// `image` itself (filtered as asked) and costs nothing.
    const Texture2D& runOutput(const RenderTexture2D& image, int outW, int outH, float time, bool pixelated);

    /// Full-screen passes run last frame (for stats).
    [[nodiscard]] uint32_t passes() const noexcept { return passes_; }

private:
    struct Effect {
        PostEffect settings;
        MaterialInstance instance; // the parameter overrides, uploaded by the library
        bool outputStage = false;
        uint64_t stageRevision = ~0ull; // program revision the stage was read at
    };
    struct Locs { // engine uniforms of one post program, refreshed when it recompiles
        uint64_t revision = ~0ull;
        int resolution = -1, renderResolution = -1, time = -1, exposure = -1, bloomTex = -1, bloomIntensity = -1;
        int depthTex = -1, hasDepth = -1, cameraPos = -1, cameraForward = -1, cameraRight = -1, cameraUp = -1;
    };
    struct Frame { // what every pass of this frame shares
        float time, exposure;
        Vector2 render;
    };

    void syncEffect(Effect& e, const PostEffect& s);
    bool pass(Effect& e, const Texture2D& src, RenderTexture2D& dst, const Frame& f, Vector2 size);
    void bloom(const Texture2D& scene);
    bool depthOfField(const Texture2D& src); // -> dofOut_; false: not run
    bool screenEffects();                    // scene_ -> lit_ (reflections, light shafts); false: not run
    void ensureBloom(int w, int h, int format);
    bool compileBloom();
    [[nodiscard]] Shader compileInternal(const char* fs) const; // content/shaders/<fs> with post.vs; {} on failure
    void releaseTargets();

    MaterialLibrary& materials_;
    PostSettings settings_;
    Effect tonemap_;
    std::vector<std::unique_ptr<Effect>> effects_; // stable addresses: the library caches bound instances
    std::unordered_map<std::string, Locs> locs_;

    RenderTexture2D scene_{};          // owns the depth renderbuffer
    std::array<RenderTexture2D, 2> ldr_{}; // ping-pong at render size, sharing scene_'s depth
    std::array<RenderTexture2D, 2> out_{}; // ping-pong at output size (no depth)
    std::vector<RenderTexture2D> bloom_;   // half, quarter, ... resolution
    std::array<RenderTexture2D, 2> dofHalf_{}; // depth of field: prefiltered, gathered (half resolution)
    RenderTexture2D dofOut_{};             // depth of field result (render size, sharing scene_'s depth)
    RenderTexture2D reflect_{}, lit_{};    // reflections (half or render size); scene + reflections + shafts (shares depth)
    std::array<RenderTexture2D, 2> shafts_{}; // light shafts at half resolution: mask, blurs
    bool hdrActive_ = false, hdrFailed_ = false;
    int sceneFormat_ = 0;

    Shader bloomShader_{};
    bool bloomTried_ = false;
    int bloomTexel_ = -1, bloomMode_ = -1, bloomThreshold_ = -1;
    Shader fxShader_{};
    bool fxTried_ = false;
    struct FxLocs {
        int clouds = -1, cloudsOn = -1, texel = -1, mode = -1, gbuffer = -1, reflectTex = -1, shaftTex = -1, viewProj = -1, cameraPos = -1, cameraForward = -1, cameraRight = -1,
            cameraUp = -1, ssr = -1, ssrSteps = -1, shaft = -1, sun = -1, skyDistance = -1, ssrOn = -1, shaftsOn = -1;
    } fx_;
    Shader dofShader_{};
    bool dofTried_ = false;
    int dofTexel_ = -1, dofMode_ = -1, dofParams_ = -1, dofHeight_ = -1, dofGBuffer_ = -1, dofBlur_ = -1;
    PostView view_;
    uint32_t passes_ = 0;
};

} // namespace eng
