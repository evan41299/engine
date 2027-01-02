#pragma once
#include <memory>
#include <string>
#include <unordered_map>

#include <raylib.h>

#include "engine/render/Environment.hpp"
#include "engine/render/GIFrame.hpp"
#include "engine/render/GIWorker.hpp"
#include "engine/render/Lighting.hpp"
#include "engine/render/MaterialParams.hpp"
#include "engine/render/PointLights.hpp"
#include "engine/render/SkyCapture.hpp"

namespace eng {

class Jobs;
class MaterialLibrary;
class Scene;

/// Global illumination for one view: feeds a GIWorker from the scene and puts its probes on the GPU.
///
///     gi.configure(settings.lighting.gi);
///     gi.update(scene, env, skyState, world.sky, camera.position); // once a frame, before drawing
///     materials.setGI(gi.frame());
///
/// update() first takes the probes the workers re-lit during the last frame (uploading them),
/// then hands over this frame's inputs and starts the next round. So GI runs a frame behind,
/// on the job system, while the main thread renders and simulates.
///   - Static MeshRenderers are what rays hit (re-collected when staticGeometryHash changes).
///   - Moving glowing objects (EmitterLights) are point lights, so their light bounces.
///   - The sun or moon is a directional light; the sky (SkyCapture) lights escaped rays, scaled
///     so open ground gets the same light as the plain ambient, which keeps the World Settings
///     (Day Intensity, Night Sky and Moon Brightness) in charge of the overall level.
class GlobalIllumination {
public:
    explicit GlobalIllumination(MaterialLibrary& materials);
    ~GlobalIllumination();
    GlobalIllumination(const GlobalIllumination&) = delete;
    GlobalIllumination& operator=(const GlobalIllumination&) = delete;

    /// The workers GI updates run on (Application sets its own). Null: on the calling thread.
    static void setDefaultJobs(Jobs* jobs) noexcept;

    void configure(const GlobalIlluminationSettings& settings);
    [[nodiscard]] bool enabled() const noexcept { return settings_.enabled; }

    /// Main thread, once per frame before drawing; outside any render target (it may capture the sky).
    /// `emitters`: moving glowing objects' lights (EmitterLights), bounced when the settings say so.
    /// Waits for an update still running on the workers (tools and tests; update() never waits).
    void waitForUpdate() { if (worker_) worker_->finish(); }
    void update(const Scene& scene, const Environment& env, const SkyState* sky, const SkySettings& skySettings, Vector3 focus,
                const std::vector<PointLight>& emitters, float emitterRange);

    /// For MaterialLibrary::setGI. Inactive until the first probes arrive (or when off).
    [[nodiscard]] const GIFrame& frame() const noexcept { return frame_; }
    /// The last finished update (zeros when off).
    [[nodiscard]] GIWorker::Stats stats() const noexcept { return worker_ ? worker_->stats() : GIWorker::Stats{}; }
    /// The probes (tests, debug views). Null when off; read only between frames.
    [[nodiscard]] const GIWorker* worker() const noexcept { return worker_.get(); }

    /// Frees the worker, its probes and the atlas (GI turned off).
    void release();
    /// Split screen with players far apart: `ways` GIs update at once, so each re-lights 1/ways of
    /// the probes a frame and together they cost about one. 1 = the full budget (single player).
    void setBudgetShare(int ways) noexcept { share_ = ways < 1 ? 1 : ways; }

private:
    void upload(const GIPacked& packed);
    void gatherStatic(const Scene& scene);
    void gatherSky(const Environment& env, const SkyState* sky, const SkySettings& skySettings);

    MaterialLibrary& materials_;
    GlobalIlluminationSettings settings_;
    std::unique_ptr<GIWorker> worker_;
    SkyCapture capture_;
    Texture2D atlas_{};
    GIFrame frame_;
    uint64_t uploaded_ = 0, geometryHash_ = 0, subsystemHash_ = 0;
    struct CachedStatic { // a static entity as GI last saw it: only what changed is collected again
        uint64_t key = 0;
        std::shared_ptr<const GIMesh> mesh; // null: it has no triangles
        GIWorker::Box box{};
    };
    std::unordered_map<entt::entity, CachedStatic> statics_;
    std::unordered_map<uint64_t, CachedStatic> parts_; // subsystems' (SceneSubsystem::visitStaticParts)
    std::vector<std::shared_ptr<const GIMesh>> subsystemMeshes_;
    int share_ = 1, appliedShare_ = 1;
    double nextGeometryCheck_ = 0, lastUpdate_ = -1;
    struct SkyKey {
        uint64_t capture = 0;
        Vector3 sky{}, ground{};
        bool set = false;
    } skyKey_;
};

} // namespace eng
