#include "engine/render/GIWorker.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>

#include "engine/core/Jobs.hpp"

namespace eng {

namespace {

using Clock = std::chrono::steady_clock;
double msSince(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

SwagGI::Vec3 centre(const GIEmitter& e) { return (e.min + e.max) * 0.5f; }

bool sameMaterial(const SwagGI::Material& a, const SwagGI::Material& b) {
    const auto near = [](SwagGI::RGB x, SwagGI::RGB y) { return std::abs(x.r - y.r) + std::abs(x.g - y.g) + std::abs(x.b - y.b) < 1e-3f; };
    return near(a.albedo, b.albedo) && near(a.emissive, b.emissive) && std::abs(a.emissiveStr - b.emissiveStr) < 1e-3f;
}

bool sameLight(const SwagGI::Light& a, const SwagGI::Light& b) {
    const float brightest = std::max({a.color.r, a.color.g, a.color.b, b.color.r, b.color.g, b.color.b, 1e-3f});
    const float colour = std::max({std::abs(a.color.r - b.color.r), std::abs(a.color.g - b.color.g), std::abs(a.color.b - b.color.b)});
    return a.type == b.type && a.dir.dot(b.dir) > 0.99996f && (a.pos - b.pos).lenSq() < 1e-4f && // ~0.5 degrees, 1 cm
           colour < 0.02f * brightest && std::abs(a.intensity - b.intensity) < 0.02f * std::max(a.intensity, 1e-3f) &&
           std::abs(a.range - b.range) < 1e-3f;
}

} // namespace

GIWorker::GIWorker(const SwagGI::GIConfig& config) {
    grid_.init(config);
    // Direct calls on the BVH: no std::function chain per ray. Read-only, so any thread.
    grid_.cast = [this](SwagGI::Vec3 o, SwagGI::Vec3 d, float maxDist) { return built_ ? scene_.cast(o, d, maxDist) : SwagGI::Hit{}; };
    grid_.occlude = [this](SwagGI::Vec3 a, SwagGI::Vec3 b) { return built_ && scene_.occluded(a, b); };
}

GIWorker::~GIWorker() { finish(); }

bool GIWorker::configure(const SwagGI::GIConfig& config) {
    finish();
    const bool rebuilt = grid_.setConfig(config);
    if (rebuilt) applied_.clear();
    packed_.atlas.clear(); // repack next update: bias and leak settings travel with the atlas
    return rebuilt;
}

void GIWorker::setStatic(std::vector<GIMesh> meshes) {
    static_ = std::move(meshes);
    sceneDirty_ = relight_ = true;
    sinceRelight_ = 1e9f; // geometry changed: no waiting
}

void GIWorker::setEmitters(const std::vector<GIEmitter>& emitters, float reach) {
    reach_ = reach;
    bool changed = emitters.size() != emitters_.size();
    for (size_t i = 0; !changed && i < emitters.size(); ++i)
        changed = (emitters[i].min - emitters_[i].min).lenSq() > 1e-4f || (emitters[i].max - emitters_[i].max).lenSq() > 1e-4f ||
                  !sameMaterial(emitters[i].material, emitters_[i].material);
    if (!changed) return;
    emitters_ = emitters;
    sceneDirty_ = true;
}

void GIWorker::relightEmitters() {
    // Only once the grid has caught up: no never-lit probe waiting, and at most half an update's worth
    // dirty. Marks made here resolve in the next update(s) before any new ones, so nothing starves.
    int dirty = 0;
    for (const auto& level : grid_.clipmap.levels)
        for (const auto& p : level.probes)
            if (p.dirty) {
                if (!p.resolved) return;
                ++dirty;
            }
    if (dirty * 2 > grid_.cfg.maxDirtyPerFrame) return;
    const float step = std::max(0.5f, reach_ * 0.05f);           // re-light after moving this far
    for (size_t i = 0; i < emitters_.size(); ++i) {
        const SwagGI::Vec3 c = centre(emitters_[i]);
        if (i >= applied_.size()) {
            markNear(c, reach_);
            applied_.push_back({c, emitters_[i].material});
        } else if ((c - applied_[i].at).lenSq() > step * step || !sameMaterial(emitters_[i].material, applied_[i].material)) {
            markNear(applied_[i].at, reach_); // where its light was...
            markNear(c, reach_);              // ...and where it is now
            applied_[i] = {c, emitters_[i].material};
        }
    }
    for (size_t i = emitters_.size(); i < applied_.size(); ++i) markNear(applied_[i].at, reach_); // gone
    applied_.resize(emitters_.size(), Applied{});
}

void GIWorker::setLights(std::vector<SwagGI::Light> lights) {
    bool same = lights.size() == grid_.lights.size();
    for (size_t i = 0; same && i < lights.size(); ++i) same = sameLight(lights[i], grid_.lights[i]);
    if (same) return;
    grid_.lights = std::move(lights);
    relight_ = true;
}

void GIWorker::setSky(SwagGI::SkyFn sky) {
    grid_.setSky(std::move(sky)); // projects it to SH on this thread: 512 lookups
    relight_ = true;
}

void GIWorker::markNear(SwagGI::Vec3 c, float reach) {
    const float r2 = reach * reach;
    for (auto& level : grid_.clipmap.levels)
        for (auto& p : level.probes)
            if ((p.pos - c).lenSq() < r2) p.dirty = true;
}

void GIWorker::start(float dt, SwagGI::Vec3 focus) {
    finish();
    dt_ = dt;
    focus_ = focus;
    if (!jobs_ || !jobs_->running()) {
        grid_.parallelFor = nullptr;
        run();
        return;
    }
    grid_.parallelFor = [this](int first, int last, int grain, const SwagGI::ProbeGrid::RangeFn& body) {
        std::atomic<uint64_t> threads{0};
        jobs_->scheduler().parallel_for(
            static_cast<uint32_t>(first), static_cast<uint32_t>(last), static_cast<uint32_t>(grain),
            [&](uint32_t b, uint32_t e, quilt::TaskContext& ctx) {
                threads.fetch_or(uint64_t{1} << (ctx.thread_index & 63u), std::memory_order_relaxed);
                body(static_cast<int>(b), static_cast<int>(e));
            },
            quilt::Priority::LOW); // physics and gameplay first
        stats_.threads = static_cast<uint32_t>(std::popcount(threads.load(std::memory_order_relaxed)));
    };
    joining_.store(false, std::memory_order_release);
    started_ = true;
    dispatchRoot();
}

void GIWorker::dispatchRoot() {
    jobs_->scheduler().dispatch(quilt::Priority::LOW, [this](quilt::TaskContext&) {
        quilt::Scheduler& s = jobs_->scheduler();
        // A thread that isn't a worker only got this by helping while it waits for something else:
        // hand it back (it stays in the group) unless that thread is waiting for this very update.
        if (!joining_.load(std::memory_order_acquire) && s.current_thread_index() >= s.get_thread_count()) {
            dispatchRoot();
            return;
        }
        run();
    }, &group_);
}

void GIWorker::finish() {
    if (!started_) return;
    joining_.store(true, std::memory_order_release); // from here this thread may run the update itself
    jobs_->scheduler().wait(group_);
    started_ = false;
}

void GIWorker::run() {
    const auto t0 = Clock::now();
    stats_.onWorker = jobs_ && jobs_->running() && jobs_->scheduler().current_thread_index() < jobs_->scheduler().get_thread_count();
    stats_.rebuildMs = 0;
    stats_.threads = 1;
    if (sceneDirty_) {
        scene_.clear();
        for (const GIMesh& m : static_) scene_.addMesh(m.vertices, m.indices, m.material, m.occludes);
        for (const GIEmitter& e : emitters_) scene_.addBox(e.min, e.max, e.material, false);
        if (scene_.triangleCount() > 0) scene_.build();
        built_ = scene_.triangleCount() > 0;
        sceneDirty_ = false;
        stats_.rebuildMs = msSince(t0);
    }
    sinceRelight_ += dt_;
    if (relight_ && sinceRelight_ >= kRelightInterval) {
        grid_.invalidateAll(); // old values stay visible until each probe is redone: no flash
        relight_ = false;
        sinceRelight_ = 0;
    }

    std::array<int, SwagGI::MAX_GPU_LEVELS * 3> before{};
    if (!packed_.atlas.empty()) std::copy(std::begin(packed_.levels.base), std::end(packed_.levels.base), before.begin());
    grid_.update(dt_, focus_);
    relightEmitters(); // for the next update

    const SwagGI::GpuLevels levels = SwagGI::gpuLevels(grid_);
    const bool scrolled = !std::equal(before.begin(), before.end(), std::begin(levels.base));
    if (grid_.lastUpdated > 0 || scrolled || packed_.atlas.empty()) { // nothing new: keep the GPU copy
        SwagGI::packAtlas(grid_, packed_.atlas);
        packed_.size = SwagGI::atlasInfo(grid_);
        packed_.levels = levels;
        packed_.normalBias = grid_.cfg.normalBias;
        packed_.visMargin = grid_.cfg.visibilityWeighting ? grid_.cfg.visMargin : 0.0f;
        ++packed_.version;
    }
    stats_.probes = grid_.stats.probes;
    stats_.rays = grid_.stats.castRays;
    stats_.resolveMs = grid_.stats.updateMs;
    stats_.dirty = grid_.dirtyCount();
    stats_.triangles = scene_.triangleCount();
    stats_.totalMs = msSince(t0);
}

} // namespace eng
