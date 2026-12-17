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

bool sameLight(const SwagGI::Light& a, const SwagGI::Light& b) {
    const float brightest = std::max({a.color.r, a.color.g, a.color.b, b.color.r, b.color.g, b.color.b, 1e-3f});
    const float colour = std::max({std::abs(a.color.r - b.color.r), std::abs(a.color.g - b.color.g), std::abs(a.color.b - b.color.b)});
    return a.type == b.type && a.dir.dot(b.dir) > 0.99996f && (a.pos - b.pos).lenSq() < 1e-4f && // ~0.5 degrees, 1 cm
           colour < 0.02f * brightest && std::abs(a.intensity - b.intensity) < 0.02f * std::max(a.intensity, 1e-3f) &&
           std::abs(a.range - b.range) < 1e-3f;
}

/// `l` moved to `pos`: compares just its color, intensity and range.
SwagGI::Light atPosition(SwagGI::Light l, SwagGI::Vec3 pos) {
    l.pos = pos;
    return l;
}

} // namespace

uint16_t toHalf(float f) noexcept {
    const uint32_t x = std::bit_cast<uint32_t>(f);
    const uint32_t sign = (x >> 16) & 0x8000u, mag = x & 0x7FFFFFFFu;
    if (mag > 0x7F800000u) return static_cast<uint16_t>(sign | 0x7E00u);            // NaN
    if (mag >= 0x477FF000u) return static_cast<uint16_t>(sign | 0x7BFFu);           // >= 65520 (or inf): largest half
    if (mag < 0x38800000u) {                                                        // half subnormal or zero
        if (mag < 0x33000000u) return static_cast<uint16_t>(sign);
        const uint32_t m = (mag & 0x007FFFFFu) | 0x00800000u;
        const uint32_t shift = 126u - (mag >> 23);                                  // 14..24
        const uint32_t h = m >> shift, rest = m & ((1u << shift) - 1u), halfway = 1u << (shift - 1u);
        return static_cast<uint16_t>(sign | (h + (rest > halfway || (rest == halfway && (h & 1u)) ? 1u : 0u)));
    }
    const uint32_t h = ((mag - 0x38000000u) >> 13), rest = mag & 0x1FFFu;          // rebias 127 -> 15
    return static_cast<uint16_t>(sign | (h + (rest > 0x1000u || (rest == 0x1000u && (h & 1u)) ? 1u : 0u)));
}

GIWorker::GIWorker(const SwagGI::GIConfig& config) {
    grid_.init(config);
    // Direct calls on the BVH: no std::function chain per ray. Read-only, so any thread.
    grid_.cast = [this](SwagGI::Vec3 o, SwagGI::Vec3 d, float maxDist) { return built_ ? scene_.cast(o, d, maxDist) : SwagGI::Hit{}; };
    grid_.occlude = [this](SwagGI::Vec3 a, SwagGI::Vec3 b) { return built_ && scene_.occluded(a, b); };
}

GIWorker::~GIWorker() { setJobs(nullptr); }

void GIWorker::setJobs(Jobs* jobs) {
    if (jobs == jobs_) return;
    finish();
    if (jobs_) jobs_->removeDrain(drain_);
    jobs_ = jobs;
    drain_ = jobs_ ? jobs_->addDrain([this] { finish(); }) : 0;
}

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

void GIWorker::setLights(std::vector<SwagGI::Light> lights) {
    bool same = lights.size() == sun_.size();
    for (size_t i = 0; same && i < lights.size(); ++i) same = sameLight(lights[i], sun_[i]);
    if (same) return;
    sun_ = std::move(lights);
    relight_ = true;
}

void GIWorker::setEmitterLights(std::vector<SwagGI::Light> lights, float reach) {
    emitters_ = std::move(lights);
    reach_ = reach;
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
    const float step = std::max(0.5f, reach_ * 0.05f); // re-light after moving this far
    for (size_t i = 0; i < emitters_.size(); ++i) {
        const SwagGI::Light& l = emitters_[i];
        if (i >= applied_.size()) {
            markNear(l.pos, reach_);
            applied_.push_back(l);
        } else if ((l.pos - applied_[i].pos).lenSq() > step * step || !sameLight(atPosition(l, applied_[i].pos), applied_[i])) {
            markNear(applied_[i].pos, reach_); // where its light was...
            markNear(l.pos, reach_);           // ...and where it is now
            applied_[i] = l;
        }
    }
    for (size_t i = emitters_.size(); i < applied_.size(); ++i) markNear(applied_[i].pos, reach_); // gone
    applied_.resize(emitters_.size());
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

void GIWorker::maskUnlit(std::vector<float>& atlas) {
    // packAtlas marks only probes inside geometry invalid. A probe that has never been resolved (just
    // scrolled in, or at start) holds zeros: invalid too, so the shader leans on its lit neighbours.
    const SwagGI::AtlasInfo info = SwagGI::atlasInfo(grid_);
    for (size_t l = 0; l < grid_.clipmap.levels.size(); ++l) {
        const auto& level = grid_.clipmap.levels[l];
        for (int sz = 0; sz < level.dimZ; ++sz)
            for (int sy = 0; sy < level.dimY; ++sy)
                for (int sx = 0; sx < level.dimX; ++sx)
                    if (!level.at(sx, sy, sz).resolved) {
                        const size_t row = l * static_cast<size_t>(level.dimY * level.dimZ) + static_cast<size_t>(sz * level.dimY + sy);
                        atlas[(row * static_cast<size_t>(info.width) + static_cast<size_t>(sx * SwagGI::ATLAS_TEXELS)) * 4 + 3] = 0.0f;
                    }
    }
}

bool GIWorker::smooth() {
    // fresh_ -> packed_.atlas, easing each probe slot that still shows the same cell and was valid in both.
    // Returns whether anything is still on its way.
    const bool resized = packed_.atlas.size() != fresh_.size();
    const float k = smoothing_ <= 0.0f || resized ? 1.0f : 1.0f - std::exp(-dt_ / smoothing_);
    if (resized) packed_.atlas.assign(fresh_.size(), 0.0f);
    size_t probes = 0;
    for (const auto& level : grid_.clipmap.levels) probes += level.probes.size();
    if (slotCell_.size() != probes) slotCell_.assign(probes, SwagGI::Vec3{1e30f, 1e30f, 1e30f});
    const SwagGI::AtlasInfo info = SwagGI::atlasInfo(grid_);
    bool moving = false;
    size_t index = 0;
    for (size_t l = 0; l < grid_.clipmap.levels.size(); ++l) {
        const auto& level = grid_.clipmap.levels[l];
        for (int sz = 0; sz < level.dimZ; ++sz)
            for (int sy = 0; sy < level.dimY; ++sy)
                for (int sx = 0; sx < level.dimX; ++sx, ++index) {
                    const size_t row = l * static_cast<size_t>(level.dimY * level.dimZ) + static_cast<size_t>(sz * level.dimY + sy);
                    const size_t first = (row * static_cast<size_t>(info.width) + static_cast<size_t>(sx * SwagGI::ATLAS_TEXELS)) * 4;
                    const size_t last = first + SwagGI::ATLAS_TEXELS * 4;
                    const SwagGI::Vec3 cell = level.at(sx, sy, sz).pos;
                    const bool same = (cell - slotCell_[index]).lenSq() < 1e-6f && fresh_[first + 3] > 0.5f && packed_.atlas[first + 3] > 0.5f;
                    slotCell_[index] = cell;
                    if (!same || k >= 1.0f) {
                        std::copy(fresh_.begin() + static_cast<std::ptrdiff_t>(first), fresh_.begin() + static_cast<std::ptrdiff_t>(last),
                                  packed_.atlas.begin() + static_cast<std::ptrdiff_t>(first));
                        continue;
                    }
                    for (size_t i = first; i < last; ++i) {
                        const float d = fresh_[i] - packed_.atlas[i];
                        if (std::abs(d) > 1e-4f * (std::abs(fresh_[i]) + 1e-2f)) {
                            packed_.atlas[i] += d * k;
                            moving = true;
                        } else {
                            packed_.atlas[i] = fresh_[i];
                        }
                    }
                }
    }
    return moving;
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
    if (!jobs_ || !jobs_->running()) { // can't happen through Jobs (it drains first); never wait on stopped threads
        started_ = false;
        return;
    }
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
    grid_.lights = sun_;
    grid_.lights.insert(grid_.lights.end(), emitters_.begin(), emitters_.end());
    grid_.update(dt_, focus_);
    relightEmitters(); // for the next update

    const SwagGI::GpuLevels levels = SwagGI::gpuLevels(grid_);
    const bool scrolled = !std::equal(before.begin(), before.end(), std::begin(levels.base));
    if (grid_.lastUpdated > 0 || scrolled || packed_.atlas.empty() || settling_) { // nothing new: keep the GPU copy
        SwagGI::packAtlas(grid_, fresh_);
        maskUnlit(fresh_);
        settling_ = smooth();
        packed_.half.resize(packed_.atlas.size());
        std::ranges::transform(packed_.atlas, packed_.half.begin(), toHalf);
        packed_.size = SwagGI::atlasInfo(grid_);
        packed_.levels = levels;
        packed_.normalBias = grid_.cfg.normalBias;
        packed_.visMargin = grid_.cfg.visibilityWeighting ? grid_.cfg.visMargin : 0.0f;
        ++packed_.version;
    }
    packed_.focus = focus_; // every update: unless the windows scrolled (repacked above), the GPU's atlas still matches
    stats_.probes = grid_.stats.probes;
    stats_.rays = grid_.stats.castRays;
    stats_.resolveMs = grid_.stats.updateMs;
    stats_.dirty = grid_.dirtyCount();
    stats_.triangles = scene_.triangleCount();
    stats_.totalMs = msSince(t0);
}

} // namespace eng
