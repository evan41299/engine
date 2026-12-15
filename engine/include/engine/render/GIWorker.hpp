#pragma once
#include <atomic>
#include <cstdint>
#include <vector>

#include <quilt.h>
#include <swaggi/atlas.h>
#include <swaggi/bvh_scene.h>
#include <swaggi/probe_grid.h>

namespace eng {

class Jobs;

/// Geometry GI rays hit: world space, closed, outward (counter-clockwise) winding.
struct GIMesh {
    std::vector<SwagGI::Vec3> vertices;
    std::vector<unsigned> indices;
    SwagGI::Material material;
    bool occludes = true; // casts shadows for the lights
};

/// A moving glowing object, a box in the ray scene (it lights, it doesn't shadow).
struct GIEmitter {
    SwagGI::Vec3 min, max;
    SwagGI::Material material;
};

/// One update's result for the GPU: the probe atlas and the clipmap window it was packed with
/// (the two must match, so they travel together).
struct GIPacked {
    std::vector<float> atlas; // RGBA32F, size.width x size.height
    SwagGI::AtlasInfo size;
    SwagGI::GpuLevels levels;
    float normalBias = 0.25f, visMargin = 0.0f; // visMargin 0: no leak weighting
    uint64_t version = 0;                       // bumps whenever atlas changes
};

/// The CPU half of global illumination: SwaGI's probe grid and its ray scene (tinybvh), updated
/// in the background on the engine's quilt workers. No raylib, so it runs in headless tests.
///
///     worker.finish();                      // frame start: wait for the last update (helps run it)
///     if (worker.packed().version != seen) upload(worker.packed());
///     worker.setLights(...); ...            // inputs: only between finish() and start()
///     worker.start(dt, cameraPos);          // the next update runs while this frame renders
///
/// The update is a LOW priority quilt job whose probes are resolved by a nested parallel_for.
/// The job only runs on a worker thread, so a main thread helping out while it waits for
/// physics never gets stuck with a whole GI update (it can still pick up a few probes).
/// Without running workers, start() does the update right there.
class GIWorker {
public:
    explicit GIWorker(const SwagGI::GIConfig& config = {});
    ~GIWorker();
    GIWorker(const GIWorker&) = delete;
    GIWorker& operator=(const GIWorker&) = delete;

    void setJobs(Jobs* jobs) noexcept { jobs_ = jobs; }
    /// New settings. True if the probe layout changed (every probe starts over).
    bool configure(const SwagGI::GIConfig& config);

    /// The static scene. Rebuilds the ray scene and re-lights every probe.
    void setStatic(std::vector<GIMesh> meshes);
    /// Moving emitters: probes within `reach` of one that moved, appeared or changed re-light, once
    /// the grid has caught up (no never-lit probe waiting, under half an update's worth dirty). So
    /// probes that have never been lit go first, and emitters that never stop can't starve the rest.
    void setEmitters(const std::vector<GIEmitter>& emitters, float reach);
    /// Lights (sun/moon). A real change re-lights every probe, at most every kRelightInterval.
    void setLights(std::vector<SwagGI::Light> lights);
    /// Sky radiance for escaped rays (thread safe, no sun disk). Re-lights every probe.
    void setSky(SwagGI::SkyFn sky);
    void invalidateAll() noexcept { relight_ = true; }

    void start(float dt, SwagGI::Vec3 focus);
    void finish();
    [[nodiscard]] bool busy() const noexcept { return started_; }

    // After finish():
    [[nodiscard]] const GIPacked& packed() const noexcept { return packed_; }
    [[nodiscard]] const SwagGI::ProbeGrid& grid() const noexcept { return grid_; }
    struct Stats {
        int probes = 0;             // resolved by the last update
        int rays = 0;               // closest-hit rays it cast
        int dirty = 0;              // probes still waiting
        size_t triangles = 0;       // in the ray scene
        double resolveMs = 0;       // probe resolve, all threads (wall time)
        double rebuildMs = 0;       // ray scene rebuild (0 when unchanged)
        double totalMs = 0;         // the whole update job
        uint32_t threads = 1;       // that resolved probes: workers + whoever helped
        bool onWorker = false;      // the update job ran on a worker thread (not inline / not a joining main thread)
    };
    [[nodiscard]] const Stats& stats() const noexcept { return stats_; }

    static constexpr float kRelightInterval = 0.25f; // seconds between full re-lights from light/sky changes

private:
    void dispatchRoot();
    void run();
    void markNear(SwagGI::Vec3 centre, float reach);
    void relightEmitters();

    Jobs* jobs_ = nullptr;
    SwagGI::ProbeGrid grid_;
    SwagGI::TriScene scene_;
    bool built_ = false, sceneDirty_ = false, relight_ = false;
    std::vector<GIMesh> static_;
    std::vector<GIEmitter> emitters_;
    struct Applied {                    // per emitter: where (and how bright) it was when its probes were last re-lit
        SwagGI::Vec3 at;
        SwagGI::Material material;
    };
    std::vector<Applied> applied_;
    float reach_ = 8.0f, sinceRelight_ = 1e9f, dt_ = 0;
    SwagGI::Vec3 focus_;
    GIPacked packed_;
    Stats stats_;
    quilt::TaskGroup group_;
    std::atomic<bool> joining_{false};
    bool started_ = false;
};

} // namespace eng
