#include "engine/render/RenderPipeline.hpp"

#include "engine/game/Water.hpp"
#include "engine/gfx/Gfx.hpp"

#include <cmath>
#include <cstdlib>

#include <raymath.h>

#include "engine/core/Profiler.hpp"
#include "engine/debug/DebugDraw.hpp"
#include "engine/project/Project.hpp"
#include "engine/render/MaterialParams.hpp"
#include "engine/render/PostProcessVolumes.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

RenderPipeline::RenderPipeline(MaterialLibrary& materials) : renderer_(materials), post_(materials), buffers_(materials), clouds_(materials), weather_(materials), interaction_(materials), materials_(materials) {
    gfx::useClipPlanes(); // also where there's no Application (tests, tools)
}

RenderPipeline::~RenderPipeline() {
    occlusion_.release();
    buffers_.release(); // before the targets whose depth it shares
    freeTarget(plain_);
}

void RenderPipeline::configure(const ProjectSettings& s) {
    lighting_ = s.lighting;
    applyLighting();
    renderer_.setDepthPrepass(s.depthPrepass);
    setOcclusionCulling(s.occlusionCulling);
    retro_ = {static_cast<float>(s.retro.vertexSnap), s.retro.worldSnap, s.retro.affine};
    renderer_.setLod(s.lod);
    renderer_.setInstancing(s.instancing);
    post_.setSettings(s.post);
    projectPost_ = s.post;
    resolution_ = s.resolution;
    gfx::setClipPlanes(s.nearPlane, s.farPlane);
    weather_.setSnowBuilder(static_cast<SnowBuilder>(std::clamp(s.snowCaps, 0, 2)));
    weather_.setSnowDetail({s.snowDetail, s.snowLodDistance, s.snowBudget, 4.0, s.snowMinSize});
    interaction_.configure({s.interactionResolution, s.interactionCoverage});
}

void RenderPipeline::setView(const ViewOptions& view) {
    if (view == renderer_.view()) return;
    const ViewOptions& was = renderer_.view();
    const bool lightingChanged = view.shadows != was.shadows || view.globalIllumination != was.globalIllumination ||
                                 view.contactShadows != was.contactShadows || view.reflections != was.reflections;
    renderer_.setView(view);
    if (lightingChanged) applyLighting();
}

void RenderPipeline::applyLighting() {
    LightingSettings l = lighting_;
    const ViewOptions& v = renderer_.view();
    if (!v.shadows) l.method = Illumination::None;
    l.gi.enabled &= v.globalIllumination;
    l.contactShadows.enabled &= v.contactShadows;
    l.reflections.enabled &= v.reflections;
    renderer_.setLighting(l);
}

const Texture2D& RenderPipeline::render(const Scene& scene, float alpha, const Camera3D& camera, int outW, int outH, const Overlays& overlays) {
    ENG_PROFILE("Render View");
    const auto [w, h] = resolution_.size(outW, outH);
    stats_.width = w, stats_.height = h;
    materials_.setRetro({retro_.x, retro_.y, retro_.z, static_cast<float>(w) / static_cast<float>(std::max(h, 1))});
    unsigned gbuffer = 0; // the prepass G-buffer this frame, for depth-reading post passes
    // The level's Post Process (highest priority applying at the camera) over the project's.
    const PostProcess* volume = activePostProcess(scene, camera.position);
    if (PostSettings want = volume ? applyPostProcess(projectPost_, *volume) : projectPost_; !(want == post_.settings())) post_.setSettings(want);
    const bool post = post_.settings().enabled && renderer_.view().post(); // debug views show raw values
    // Weather first: its raised snow may be rebuilt (old meshes freed) before the scene gathers this frame's draws,
    // the shelter map (what's dry under cover) before the scene reads it, the rain over it all afterwards.
    // In every view mode (the snow is white in Unlit, its raised snow shows in Wireframe); falling rain and snow in Lit only.
    const bool weatherOn = scene.world().weather.enabled && renderer_.view().weather;
    if (weatherOn) renderer_.setWeather(weather_.prepare(scene, camera));
    else weather_.release();
    // The interaction map: only the channels something asks for this frame (none: no map at all).
    InteractionRequest interact;
    if (weatherOn) interact = weather_.interactionRequest();
    interact.channels |= materials_.takeInteractionUse(); // what the materials drawn last frame read (a pond's ripples)
    if (!scene.registry().view<WaterVolume>().empty()) interact.channels |= kInteractWater; // bodies of water ripple and splash
    {
        const WeatherSettings& ws = scene.world().weather; // the ripples' settings: World Settings > Weather, weather on or off
        interact.wake = ws.rippleWake, interact.waveSpeed = ws.rippleSpeed, interact.waveFade = ws.rippleFade, interact.rippleLook = ws.rippleLook;
    }
    interaction_.update(scene, camera, interact);
    materials_.setInteraction(interaction_.frame());
    weather_.updateSpray(scene, interaction_.contacts()); // what bodies kick up moving through snow and water (a pond: weather off too)
    renderer_.setEngineDraws(&weather_.draws(weatherOn && renderer_.view().snowCaps));

    {
        ENG_PROFILE_GPU("Lighting Passes");
        renderer_.setViewHeight(h);
        // Occlusion culling with the depth of a frame or two ago (not in wireframe: everything shows through there).
        const bool occlude = occlusionOn_ && renderer_.view().mode != ViewMode::Wireframe && camera.projection == CAMERA_PERSPECTIVE;
        if (occlude) occlusion_.update(camera.position);
        renderer_.setOcclusion(occlude ? &occlusion_ : nullptr);
        renderer_.prepare(scene, alpha, camera, static_cast<float>(w) / static_cast<float>(h), h);
        renderer_.renderReflections(scene, camera, w, h);
    }

    // Volumetric clouds: their shadow first (the lit pass reads it), drawn over the scene after it.
    const bool cloudsOn = scene.world().clouds.enabled && renderer_.view().mode == ViewMode::Lit;
    CloudShadowFrame cloudShadow;
    if (cloudsOn) renderer_.setCloudShadow(cloudShadow = clouds_.shadow(scene, renderer_.environmentAboveClouds(), camera, static_cast<float>(GetTime())));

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
        const bool wire = renderer_.view().mode == ViewMode::Wireframe;
        Color bg = wire ? Color{18, 18, 22, 255} : scene.world().background;
        if (post && post_.hdr()) { // the clear color is light in HDR: undo sRGB so the tonemapper gives roughly it back
            const auto lin = [](unsigned char c) { return static_cast<unsigned char>(material::toLinear(c / 255.0f) * 255.0f + 0.5f); };
            bg = {lin(bg.r), lin(bg.g), lin(bg.b), 255};
        }
        ClearBackground(bg);
        // Depth + normal prepass into the G-buffer (sharing this target's depth), then GI at half
        // resolution from it; the lit pass below draws over that depth, shading each pixel once.
        const PostSettings& ps = post_.settings();
        const bool wantDepth = post && (dof_.has_value() || ps.reflections.enabled || ps.lightShafts.enabled);
        if ((renderer_.depthPrepass() || wantDepth) && !wire && target->depth.id && buffers_.ensure(w, h, target->depth.id)) {
            gbuffer = buffers_.gbuffer().texture.id;
            EndTextureMode();
            {
                ENG_PROFILE_GPU("Depth + Normal Prepass");
                {
                    ENG_PROFILE("Bind G-buffer");
                    releaseEngineTextureUnits(); // last frame's G-buffer may still be bound for sampling
                    BeginTextureMode(buffers_.gbuffer());
                    ClearBackground({128, 255, 128, 0}); // view depth 0: nothing drawn
                }
                BeginMode3D(camera);
                renderer_.drawPrepass(camera);
                EndMode3D();
                ENG_PROFILE("Submit G-buffer"); // the driver gets the prepass's draws here (and may finish compiling them)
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
            renderer_.setSceneDepth(gbuffer); // soft particles
            BeginTextureMode(*target); // no clear: keeps the prepass's depth
        }
        BeginMode3D(camera);
        stats_.scene = renderer_.draw(scene, camera);
        EndMode3D();
        EndTextureMode();
        if (occlusionOn_ && renderer_.view().mode != ViewMode::Wireframe && camera.projection == CAMERA_PERSPECTIVE && target->depth.id) {
            ENG_PROFILE_GPU("Occlusion Depth");
            const Matrix viewProj = MatrixMultiply(MatrixLookAt(camera.position, camera.target, camera.up),
                                                   MatrixPerspective(camera.fovy * DEG2RAD, static_cast<float>(w) / static_cast<float>(h), gfx::clipNear(), gfx::clipFar()));
            occlusion_.capture(target->depth.id, w, h, viewProj, camera.position); // what hides what, for the next frames' culling
        }
    }
    if (cloudsOn) {
        ENG_PROFILE_GPU("Clouds");
        clouds_.render(scene, renderer_.environmentAboveClouds(), camera, static_cast<float>(w) / static_cast<float>(h), *target, post && post_.hdr(),
                       static_cast<float>(GetTime()));
    } else {
        clouds_.release();
    }
    if (weatherOn && renderer_.view().mode == ViewMode::Lit)
        weather_.render(scene, renderer_.environment(), camera, static_cast<float>(w) / static_cast<float>(h), *target, post && post_.hdr(),
                        static_cast<float>(GetTime()), cloudShadow, renderer_.pointLights());

    RenderTexture2D* image = target;
    stats_.postPasses = 0;
    if (post) {
        ENG_PROFILE_GPU("Post Processing");
        // The frustum's corners for effects that rebuild world positions from depth.
        const Vector3 fwd = Vector3Normalize(Vector3Subtract(camera.target, camera.position));
        const Vector3 right = Vector3Normalize(Vector3CrossProduct(fwd, camera.up)), up = Vector3CrossProduct(right, fwd);
        const float ty = std::tan(camera.fovy * 0.5f * DEG2RAD), tx = ty * static_cast<float>(w) / static_cast<float>(std::max(h, 1));
        post_.setView({gbuffer, camera.position, fwd, Vector3Scale(right, tx), Vector3Scale(up, ty),
                       MatrixMultiply(renderer_.prepassView(), renderer_.prepassProjection()), renderer_.environment().lightDir, dof_, cloudsOn ? clouds_.result() : 0u});
        image = &post_.runRender(static_cast<float>(GetTime()), volume && volume->overrides.exposure ? volume->exposure : renderer_.environment().exposure);
    }
    // Debug drawing goes in after post processing too: its colours stay exact (not tonemapped).
    const ViewOptions& view = renderer_.view();
    const bool debugShapes = DebugDraw::kEnabled && view.debugDrawing && scene.debug().size() > 0;
    if (overlays.world || overlays.screen || debugShapes || view.collision) {
        ENG_PROFILE_GPU("Overlays");
        BeginTextureMode(*image);
        if (overlays.world || debugShapes || view.collision) {
            BeginMode3D(camera);
            if (view.collision) drawCollision(scene);
            if (debugShapes) scene.debug().draw(view.hiddenChannels);
            if (overlays.world) overlays.world();
            EndMode3D();
        }
        if (debugShapes) scene.debug().drawText(camera, w, h, view.hiddenChannels);
        if (overlays.screen) overlays.screen();
        EndTextureMode();
    }
    // Opaque: blended passes (rain, particles, transparent surfaces) leave alpha below 1, and the editor shows this
    // image with blending, so its panel would show through (dark clouds, dark rain haze).
    BeginTextureMode(*image);
    gfx::fillAlpha();
    EndTextureMode();
    const Texture2D* out = &image->texture;
    if (post) out = &post_.runOutput(*image, outW, outH, static_cast<float>(GetTime()), resolution_.pixelated);
    else SetTextureFilter(image->texture, resolution_.pixelated ? TEXTURE_FILTER_POINT : TEXTURE_FILTER_BILINEAR);
    stats_.postPasses = post ? post_.passes() : 0;
    ENG_PROFILE_COUNT("Draw calls", stats_.scene.drawCalls);
    ENG_PROFILE_COUNT("Culled meshes", stats_.scene.culled);
    ENG_PROFILE_COUNT("Occluded meshes", stats_.scene.occluded);
    ENG_PROFILE_COUNT("Shadow draw calls", stats_.scene.shadowDrawCalls);
    ENG_PROFILE_COUNT("Instanced draw calls", stats_.scene.instancedDrawCalls + stats_.scene.shadowInstancedDrawCalls);
    ENG_PROFILE_COUNT("Post passes", stats_.postPasses);
    return *out;
}

} // namespace eng
