#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <raylib.h>

#include "engine/render/MaterialLibrary.hpp"
#include "engine/render/PostSettings.hpp"

namespace eng {

/// A color target, optionally with a depth texture: its own (sharedDepth == 0) or one shared with
/// other targets. Null on failure.
[[nodiscard]] RenderTexture2D makeTarget(int w, int h, int format, bool withDepth, unsigned sharedDepth = 0);
/// Frees a target. Shared depth is detached first so it survives (raylib deletes attached depth).
void freeTarget(RenderTexture2D& t, bool sharedDepth = false);

/// Post processing for one view: owns its render targets and runs
///
///   scene (HDR) -> bloom -> tonemap -> effects -> [upscale -> @stage(output) effects]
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
    };
    struct Frame { // what every pass of this frame shares
        float time, exposure;
        Vector2 render;
    };

    void syncEffect(Effect& e, const PostEffect& s);
    bool pass(Effect& e, const Texture2D& src, RenderTexture2D& dst, const Frame& f, Vector2 size);
    void bloom(const Texture2D& scene);
    void ensureBloom(int w, int h, int format);
    bool compileBloom();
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
    bool hdrActive_ = false, hdrFailed_ = false;
    int sceneFormat_ = 0;

    Shader bloomShader_{};
    bool bloomTried_ = false;
    int bloomTexel_ = -1, bloomMode_ = -1, bloomThreshold_ = -1;
    uint32_t passes_ = 0;
};

} // namespace eng
