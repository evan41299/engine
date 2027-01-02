#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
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

/// One update's result for the GPU: the probe atlas and the clipmap window it was packed with
/// (the two must match, so they travel together).
struct GIPacked {
    std::vector<float> atlas;   // RGBA32F, size.width x size.height. Probes not lit yet are marked invalid
                                // (their neighbours fill in), so a scrolling clipmap shows no dark edges
    std::vector<uint16_t> half; // the same as half floats (what the GPU gets: half the fetch cost)
    SwagGI::AtlasInfo size;
    SwagGI::GpuLevels levels;
    float normalBias = 0.25f, visMargin = 0.0f; // visMargin 0: no leak weighting
    SwagGI::Vec3 focus;                         // what the last update centred the windows on (set even when not repacked)
    uint64_t version = 0;                       // bumps whenever atlas changes
};

/// IEEE half float, round to nearest even; overflow clamps to the largest half (65504), NaN stays NaN.
[[nodiscard]] uint16_t toHalf(float f) noexcept;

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

    /// The threads it updates on (null: the calling thread). Restarting them finishes an update in flight.
    void setJobs(Jobs* jobs);
    /// New settings. True if the probe layout changed (every probe starts over).
    bool configure(const SwagGI::GIConfig& config);

    /// A box in the world: where static geometry changed.
    struct Box {
        SwagGI::Vec3 min, max;
    };
    /// The static scene: rebuilds the ray scene, then re-lights the probes near `changed` (the old and new
    /// places of what moved), or every probe when `changed` is empty (lights, terrain, the first build).
    /// At most `most` boxes that cover `boxes`: ones inside others go, then neighbours merge.
    [[nodiscard]] static std::vector<Box> merged(std::vector<Box> boxes, size_t most);
    void setStatic(std::vector<std::shared_ptr<const GIMesh>> meshes, std::vector<Box> changed = {});
    void setStatic(std::vector<GIMesh> meshes) { // all new: every probe
        std::vector<std::shared_ptr<const GIMesh>> shared;
        for (GIMesh& m : meshes) shared.push_back(std::make_shared<const GIMesh>(std::move(m)));
        setStatic(std::move(shared));
    }
    /// Lights (sun/moon). A real change re-lights every probe, at most every kRelightInterval.
    void setLights(std::vector<SwagGI::Light> lights);
    /// Moving emitters' point lights (analytic: no ray noise, no probes masked inside them). Probes
    /// within `reach` of one that moved, appeared, changed or went re-light, once the grid has caught
    /// up (no never-lit probe waiting, under half an update's worth dirty). So probes that have never
    /// been lit go first, and lights that never stop moving can't starve the rest.
    void setEmitterLights(std::vector<SwagGI::Light> lights, float reach);
    /// Sky radiance for escaped rays (thread safe, no sun disk). Re-lights every probe.
    void setSky(SwagGI::SkyFn sky);
    void invalidateAll() noexcept { relight_ = true; }
    /// What the GPU gets eases toward newly lit probes over about `seconds` (0 = at once), so light that
    /// changes in steps (a moving glow re-lighting its probes every half meter) fades instead of popping.
    /// A probe that just scrolled in, or was invalid, shows its new value at once.
    void setSmoothing(float seconds) noexcept { smoothing_ = seconds; }

    void start(float dt, SwagGI::Vec3 focus);
    void finish();
    [[nodiscard]] bool busy() const noexcept { return started_; }
    /// An update is still running on the workers: finish() would wait for it.
    [[nodiscard]] bool inFlight() const noexcept { return started_ && jobs_ && !group_.done(); }

    /// On: probe resolves per update follow how long the last ones took, to keep an update near
    /// kTargetMs (wall time), so a burst of dirty probes (geometry moved) spreads over more, shorter
    /// updates. Off (the default): always the config's maxDirtyPerFrame (deterministic).
    void setAdaptive(bool on) noexcept { adaptive_ = on; }
    static constexpr double kTargetMs = 12.0;

    // After finish():
    [[nodiscard]] const GIPacked& packed() const noexcept { return packed_; }
    [[nodiscard]] const SwagGI::ProbeGrid& grid() const noexcept { return grid_; }
    /// The moving lights as the probes around them were last re-lit.
    [[nodiscard]] const std::vector<SwagGI::Light>& litEmitters() const noexcept { return applied_; }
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
    void relightEmitters();
    bool pack();

    Jobs* jobs_ = nullptr;

    size_t drain_ = 0; // our finish() registered with jobs_
    SwagGI::ProbeGrid grid_;
    SwagGI::TriScene scene_;
    bool built_ = false, sceneDirty_ = false, relight_ = false;
    bool retrace_ = false; // the next full re-light also re-traces every ray (all geometry changed)
    std::vector<std::shared_ptr<const GIMesh>> static_;
    std::vector<Box> changed_;  // static geometry that moved: re-light the probes near it
    int budget_ = 0;            // probes per update (adaptive, up to the config's maxDirtyPerFrame)
    int configured_ = 64;       // the config's maxDirtyPerFrame
    bool adaptive_ = false;
    std::vector<SwagGI::Light> sun_, emitters_;
    std::vector<SwagGI::Light> applied_; // per emitter light: as it was when its probes were last re-lit
    float reach_ = 8.0f, sinceRelight_ = 1e9f, dt_ = 0, smoothing_ = 0.15f;
    std::vector<SwagGI::Vec3> slotCell_;  // per probe slot: the cell (position) the displayed values are for
    bool settling_ = false;               // the displayed atlas is still easing toward the probes
    SwagGI::Vec3 focus_;
    GIPacked packed_;
    Stats stats_;
    quilt::TaskGroup group_;
    std::atomic<bool> joining_{false};
    bool started_ = false;
};

} // namespace eng
