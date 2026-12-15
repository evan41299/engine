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
///   - Moving MeshRenderers whose material glows are boxes that light their surroundings.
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
    void update(const Scene& scene, const Environment& env, const SkyState* sky, const SkySettings& skySettings, Vector3 focus);

    /// For MaterialLibrary::setGI. Inactive until the first probes arrive (or when off).
    [[nodiscard]] const GIFrame& frame() const noexcept { return frame_; }
    /// The last finished update (zeros when off).
    [[nodiscard]] GIWorker::Stats stats() const noexcept { return worker_ ? worker_->stats() : GIWorker::Stats{}; }
    /// The probes (tests, debug views). Null when off; read only between frames.
    [[nodiscard]] const GIWorker* worker() const noexcept { return worker_.get(); }

    /// Frees the worker, its probes and the atlas (GI turned off).
    void release();

private:
    void upload(const GIPacked& packed);
    void gatherStatic(const Scene& scene);
    void gatherEmitters(const Scene& scene);
    void gatherSky(const Environment& env, const SkyState* sky, const SkySettings& skySettings);
    [[nodiscard]] const material::GISurface& surfaceOf(const std::string& material);

    MaterialLibrary& materials_;
    GlobalIlluminationSettings settings_;
    std::unique_ptr<GIWorker> worker_;
    SkyCapture capture_;
    Texture2D atlas_{};
    GIFrame frame_;
    uint64_t uploaded_ = 0, geometryHash_ = 0;
    double nextGeometryCheck_ = 0, lastUpdate_ = -1;
    struct SkyKey {
        uint64_t capture = 0;
        Vector3 sky{}, ground{};
        bool set = false;
    } skyKey_;
    struct CachedSurface {
        material::GISurface surface;
        double at = 0;
    };
    std::unordered_map<std::string, CachedSurface> surfaces_;
    std::unordered_map<const Model*, BoundingBox> bounds_;
    std::vector<GIEmitter> emitters_; // reused
};

} // namespace eng
