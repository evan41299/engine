#include "engine/render/RenderPipeline.hpp"

#include "engine/core/Profiler.hpp"
#include "engine/project/Project.hpp"
#include "engine/render/MaterialParams.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

RenderPipeline::RenderPipeline(MaterialLibrary& materials) : renderer_(materials), post_(materials) {}

RenderPipeline::~RenderPipeline() {
    if (plain_.id) UnloadRenderTexture(plain_);
}

void RenderPipeline::configure(const ProjectSettings& s) {
    renderer_.setLighting(s.lighting);
    renderer_.setDepthPrepass(s.depthPrepass);
    post_.setSettings(s.post);
    resolution_ = s.resolution;
}

const Texture2D& RenderPipeline::render(const Scene& scene, float alpha, const Camera3D& camera, int outW, int outH, const Overlays& overlays) {
    ENG_PROFILE("Render View");
    const auto [w, h] = resolution_.size(outW, outH);
    stats_.width = w, stats_.height = h;
    const bool post = post_.settings().enabled;
    {
        ENG_PROFILE_GPU("Lighting Passes");
        renderer_.prepare(scene, alpha, camera, static_cast<float>(w) / static_cast<float>(h));
    }

    RenderTexture2D* target = &plain_;
    if (post) {
        if (plain_.id) UnloadRenderTexture(plain_), plain_ = {};
        target = &post_.sceneTarget(w, h);
    } else if (plain_.texture.width != w || plain_.texture.height != h) {
        if (plain_.id) UnloadRenderTexture(plain_);
        plain_ = LoadRenderTexture(w, h);
    }
    renderer_.setHdrOutput(post && post_.hdr());

    {
        ENG_PROFILE_GPU("Scene");
        BeginTextureMode(*target);
        Color bg = scene.world().background;
        if (post && post_.hdr()) { // the clear color is light in HDR: undo sRGB so the tonemapper gives roughly it back
            const auto lin = [](unsigned char c) { return static_cast<unsigned char>(material::toLinear(c / 255.0f) * 255.0f + 0.5f); };
            bg = {lin(bg.r), lin(bg.g), lin(bg.b), 255};
        }
        ClearBackground(bg);
        BeginMode3D(camera);
        stats_.scene = renderer_.draw(scene, camera);
        EndMode3D();
        EndTextureMode();
    }

    RenderTexture2D* image = target;
    stats_.postPasses = 0;
    if (post) {
        ENG_PROFILE_GPU("Post Processing");
        image = &post_.runRender(static_cast<float>(GetTime()), renderer_.environment().exposure);
    }
    if (overlays.world || overlays.screen) {
        ENG_PROFILE_GPU("Overlays");
        BeginTextureMode(*image);
        if (overlays.world) {
            BeginMode3D(camera);
            overlays.world();
            EndMode3D();
        }
        if (overlays.screen) overlays.screen();
        EndTextureMode();
    }
    const Texture2D* out = &image->texture;
    if (post) out = &post_.runOutput(*image, outW, outH, static_cast<float>(GetTime()), resolution_.pixelated);
    else SetTextureFilter(image->texture, resolution_.pixelated ? TEXTURE_FILTER_POINT : TEXTURE_FILTER_BILINEAR);
    stats_.postPasses = post ? post_.passes() : 0;
    ENG_PROFILE_COUNT("Draw calls", stats_.scene.drawCalls);
    ENG_PROFILE_COUNT("Shadow draw calls", stats_.scene.shadowDrawCalls);
    ENG_PROFILE_COUNT("Post passes", stats_.postPasses);
    return *out;
}

} // namespace eng
