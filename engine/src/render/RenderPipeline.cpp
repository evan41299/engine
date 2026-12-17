#include "engine/render/RenderPipeline.hpp"

#include <raymath.h>

#include "engine/core/Profiler.hpp"
#include "engine/project/Project.hpp"
#include "engine/render/MaterialParams.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

RenderPipeline::RenderPipeline(MaterialLibrary& materials) : renderer_(materials), post_(materials), buffers_(materials) {}

RenderPipeline::~RenderPipeline() {
    buffers_.release(); // before the targets whose depth it shares
    freeTarget(plain_);
}

void RenderPipeline::configure(const ProjectSettings& s) {
    renderer_.setLighting(s.lighting);
    renderer_.setDepthPrepass(s.depthPrepass);
    renderer_.setLod(s.lod);
    renderer_.setInstancing(s.instancing);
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
        renderer_.setViewHeight(h);
        renderer_.prepare(scene, alpha, camera, static_cast<float>(w) / static_cast<float>(h));
        renderer_.renderReflections(scene, camera, w, h);
    }

    RenderTexture2D* target = &plain_;
    if (post) {
        if (plain_.id) buffers_.release(), freeTarget(plain_);
        target = &post_.sceneTarget(w, h);
    } else if (plain_.texture.width != w || plain_.texture.height != h) {
        buffers_.release();
        freeTarget(plain_);
        plain_ = makeTarget(w, h, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, true); // depth as a texture: the prepass shares it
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
        // Depth + normal prepass into the G-buffer (sharing this target's depth), then GI at half
        // resolution from it; the lit pass below draws over that depth, shading each pixel once.
        if (renderer_.depthPrepass() && target->depth.id && buffers_.ensure(w, h, target->depth.id)) {
            EndTextureMode();
            {
                ENG_PROFILE_GPU("Depth + Normal Prepass");
                releaseEngineTextureUnits(); // last frame's G-buffer may still be bound for sampling
                BeginTextureMode(buffers_.gbuffer());
                ClearBackground({128, 255, 128, 0}); // view depth 0: nothing drawn
                BeginMode3D(camera);
                renderer_.drawPrepass(camera);
                EndMode3D();
                EndTextureMode();
            }
            if (renderer_.lighting().contactShadows.enabled) {
                ENG_PROFILE_GPU("Contact Shadows");
                if (buffers_.resolveContactShadows(renderer_.lighting().contactShadows, renderer_.prepassView(), renderer_.prepassProjection()))
                    renderer_.setContactShadows(buffers_.aoFrame());
            }
            if (renderer_.gi().frame().active()) {
                ENG_PROFILE_GPU("GI (half res)");
                if (buffers_.resolveGI(renderer_.gi().frame(), renderer_.environment(), renderer_.prepassView(), renderer_.prepassProjection(),
                                       camera.position, Vector3Subtract(camera.target, camera.position)))
                    renderer_.setGIBuffer(buffers_.giBuffer());
            }
            BeginTextureMode(*target); // no clear: keeps the prepass's depth
        }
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
    ENG_PROFILE_COUNT("Culled meshes", stats_.scene.culled);
    ENG_PROFILE_COUNT("Shadow draw calls", stats_.scene.shadowDrawCalls);
    ENG_PROFILE_COUNT("Instanced draw calls", stats_.scene.instancedDrawCalls + stats_.scene.shadowInstancedDrawCalls);
    ENG_PROFILE_COUNT("Post passes", stats_.postPasses);
    return *out;
}

} // namespace eng
