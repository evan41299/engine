#pragma once
#include <functional>
#include <memory>

#include <raylib.h>

#include "engine/render/Clouds.hpp"
#include "engine/render/Lighting.hpp"
#include "engine/render/Occlusion.hpp"
#include "engine/render/PostChain.hpp"
#include "engine/render/PostSettings.hpp"
#include "engine/render/SceneRenderer.hpp"
#include "engine/render/ViewBuffers.hpp"
#include "engine/render/weather/Weather.hpp"
#include "engine/render/InteractionMap.hpp"

namespace eng {

struct ProjectSettings;

struct FrameStats {
    RenderStats scene;
    uint32_t postPasses = 0;
    int width = 0, height = 0; // render resolution
};

/// One view's whole frame: lighting passes, the scene at the project's render resolution, post
/// processing, and the upscale to the output size. The editor viewport and the game both use it.
///
///     const Texture2D& image = pipeline.render(scene, alpha, cam, outW, outH);
///     DrawTexturePro(image, {0, 0, w, -h}, ...);   // render textures are stored upside down
class RenderPipeline {
public:
    /// Drawn into the finished image at render resolution with the scene's depth (gizmos, grids
    /// inside BeginMode3D) and after it (2D: a HUD), before any @stage(output) effects.
    struct Overlays {
        std::function<void()> world;
        std::function<void()> screen;
    };

    explicit RenderPipeline(MaterialLibrary& materials);
    ~RenderPipeline();
    RenderPipeline(const RenderPipeline&) = delete;
    RenderPipeline& operator=(const RenderPipeline&) = delete;

    /// Lighting, post processing and resolution from the project.
    void configure(const ProjectSettings& settings);
    /// This view's debug view mode and show flags (the editor's View Mode and Show menus): its
    /// lighting flags switch features off on top of the project's lighting, for this view only.
    void setView(const ViewOptions& view);
    [[nodiscard]] const ViewOptions& view() const noexcept { return renderer_.view(); }
    /// Depth of field for the next frames (the camera's: lens::depthOfField); nullopt = off.
    /// Runs the depth prepass for it even when the project turned the prepass off.
    void setDepthOfField(const std::optional<lens::DepthOfField>& dof) noexcept { dof_ = dof; }
    [[nodiscard]] const std::optional<lens::DepthOfField>& depthOfField() const noexcept { return dof_; }

    /// Renders and returns the image to show (outW x outH, or the render size when nothing runs
    /// at output resolution: stretch it, its filter is set for the upscale). Call outside
    /// BeginTextureMode. Valid until the next render().
    const Texture2D& render(const Scene& scene, float alpha, const Camera3D& camera, int outW, int outH, const Overlays& overlays = {});

    [[nodiscard]] const FrameStats& stats() const noexcept { return stats_; }
    [[nodiscard]] SceneRenderer& scene() noexcept { return renderer_; }
    [[nodiscard]] const WeatherRenderer& weather() const noexcept { return weather_; }
    [[nodiscard]] WeatherRenderer& weather() noexcept { return weather_; }
    /// What moving bodies did around the camera (tracks, ripples): written for what's asked of it this frame.
    [[nodiscard]] const InteractionMap& interaction() const noexcept { return interaction_; }
    [[nodiscard]] const Resolution& resolution() const noexcept { return resolution_; }
    /// Occlusion culling for this view (Project Settings' Occlusion Culling sets it; off for one-off views of other cameras).
    void setOcclusionCulling(bool on) noexcept { occlusionOn_ = on; if (!on) occlusion_.reset(); }

private:
    SceneRenderer renderer_;
    PostChain post_;
    ViewBuffers buffers_;
    CloudRenderer clouds_;
    WeatherRenderer weather_;
    InteractionMap interaction_; // after weather_: it asks what to write
    MaterialLibrary& materials_;
    OcclusionCuller occlusion_{materials_}; // this view's: what was hidden behind what a frame or two ago
    bool occlusionOn_ = true;
    Vector3 retro_{}; // Retro Precision: vertex snap, world snap, affine (MaterialLibrary::setRetro, with the view's aspect)
    Resolution resolution_;
    RenderTexture2D plain_{}; // when post processing is off
    LightingSettings lighting_; // the project's, before the view's show flags
    std::optional<lens::DepthOfField> dof_;
    PostSettings projectPost_; // the project's: Post Process components change it per frame
    void applyLighting();
    FrameStats stats_;
};

} // namespace eng
