#include "engine/render/GIWorker.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <tuple>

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

GIWorker::GIWorker(const SwagGI::GIConfig& config) : configured_(config.maxDirtyPerFrame) {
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
    configured_ = config.maxDirtyPerFrame;
    budget_ = 0;
    const bool rebuilt = grid_.setConfig(config);
    if (rebuilt) applied_.clear();
    packed_.atlas.clear(); // repack next update: bias and leak settings travel with the atlas
    return rebuilt;
}

std::vector<GIWorker::Box> GIWorker::merged(std::vector<Box> boxes, size_t most) {
    const auto size = [](const Box& b) { return (b.max - b.min).lenSq(); };
    std::ranges::sort(boxes, std::greater{}, size);
    std::vector<Box> out;
    for (const Box& b : boxes) { // biggest first: a broken thing's pieces are inside where the whole was
        const bool inside = std::ranges::any_of(out, [&](const Box& o) {
            constexpr float e = 1e-3f;
            return b.min.x > o.min.x - e && b.min.y > o.min.y - e && b.min.z > o.min.z - e && b.max.x < o.max.x + e && b.max.y < o.max.y + e && b.max.z < o.max.z + e;
        });
        if (!inside) out.push_back(b);
    }
    for (float cell = 1.0f; out.size() > most && cell < 1e6f; cell *= 2.0f) { // those whose middles share a cell become one
        std::map<std::tuple<int, int, int>, Box> cells;
        for (const Box& b : out) {
            const SwagGI::Vec3 mid = (b.min + b.max) * 0.5f;
            const auto at = [&](float v) { return static_cast<int>(std::floor(v / cell)); };
            const auto [it, fresh] = cells.try_emplace(std::tuple{at(mid.x), at(mid.y), at(mid.z)}, b);
            if (fresh) continue;
            Box& o = it->second;
            o.min = {std::min(o.min.x, b.min.x), std::min(o.min.y, b.min.y), std::min(o.min.z, b.min.z)};
            o.max = {std::max(o.max.x, b.max.x), std::max(o.max.y, b.max.y), std::max(o.max.z, b.max.z)};
        }
        out.clear();
        for (const auto& [key, b] : cells) out.push_back(b);
    }
    return out;
}

void GIWorker::setStatic(std::vector<std::shared_ptr<const GIMesh>> meshes, std::vector<Box> changed) {
    static_ = std::move(meshes);
    sceneDirty_ = true;
    if (changed.empty()) {
        relight_ = retrace_ = true;
        sinceRelight_ = 1e9f; // geometry changed: no waiting
    } else {
        changed_.insert(changed_.end(), changed.begin(), changed.end());
    }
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
            if (p.dirty && !p.settling) {
                if (!p.resolved) return;
                ++dirty;
            }
    const float cost = static_cast<float>(dirty) * (grid_.cfg.surfaceCache ? SwagGI::ProbeGrid::kRelightCost : 1.0f);
    if (cost * 2 > static_cast<float>(grid_.cfg.maxDirtyPerFrame)) return;
    const float step = std::max(0.5f, reach_ * 0.05f); // re-light after moving this far
    for (size_t i = 0; i < emitters_.size(); ++i) {
        const SwagGI::Light& l = emitters_[i];
        if (i >= applied_.size()) {
            grid_.invalidateLighting(l.pos, reach_);
            applied_.push_back(l);
        } else if ((l.pos - applied_[i].pos).lenSq() > step * step || !sameLight(atPosition(l, applied_[i].pos), applied_[i])) {
            grid_.invalidateLighting(applied_[i].pos, reach_); // where its light was...
            grid_.invalidateLighting(l.pos, reach_);           // ...and where it is now
            applied_[i] = l;
        }
    }
    for (size_t i = emitters_.size(); i < applied_.size(); ++i) grid_.invalidateLighting(applied_[i].pos, reach_); // gone
    applied_.resize(emitters_.size());
}

void GIWorker::setSky(SwagGI::SkyFn sky) {
    grid_.setSky(std::move(sky)); // projects it to SH on this thread: 512 lookups
    relight_ = true;
}

bool GIWorker::pack() {
    // The grid -> packed_.atlas (RGBA32F, as SwagGI::packAtlas lays it out) and packed_.half, in one pass
    // over the atlas rows on the workers. A probe never resolved (just scrolled in, or at start) holds
    // zeros: marked invalid so the shader leans on its lit neighbours. Each slot eases toward its new
    // value when it still shows the same cell and was valid both times. Returns whether any is still easing.
    const SwagGI::AtlasInfo info = SwagGI::atlasInfo(grid_);
    const size_t floats = static_cast<size_t>(info.width) * static_cast<size_t>(info.height) * 4;
    const bool resized = packed_.atlas.size() != floats;
    const float k = smoothing_ <= 0.0f || resized ? 1.0f : 1.0f - std::exp(-dt_ / smoothing_);
    if (resized) packed_.atlas.assign(floats, 0.0f);
    packed_.half.resize(floats);
    const auto& l0 = grid_.clipmap.levels[0];
    const int dimX = l0.dimX, dimY = l0.dimY, perLevel = l0.dimY * l0.dimZ, rows = info.height;
    if (slotCell_.size() != static_cast<size_t>(rows) * static_cast<size_t>(dimX)) slotCell_.assign(static_cast<size_t>(rows) * static_cast<size_t>(dimX), SwagGI::Vec3{1e30f, 1e30f, 1e30f});
    std::atomic<bool> moving{false};
    const auto body = [&](int r0, int r1) {
        bool easing = false;
        constexpr int kFloats = SwagGI::ATLAS_TEXELS * 4;
        float probe[kFloats];
        for (int row = r0; row < r1; ++row) {
            const auto& level = grid_.clipmap.levels[static_cast<size_t>(row / perLevel)];
            const int sz = (row % perLevel) / dimY, sy = (row % perLevel) % dimY;
            for (int sx = 0; sx < dimX; ++sx) {
                const SwagGI::SH::Probe& p = level.at(sx, sy, sz);
                for (int i = 0; i < 9; ++i) probe[i * 4] = p.c[i][0], probe[i * 4 + 1] = p.c[i][1], probe[i * 4 + 2] = p.c[i][2], probe[i * 4 + 3] = 0.0f;
                probe[3] = p.valid && p.resolved ? 1.0f : 0.0f;
                for (int t = 0; t < 16; ++t) probe[36 + t] = std::min(p.dist[t], 1e4f);
                const size_t first = (static_cast<size_t>(row) * static_cast<size_t>(info.width) + static_cast<size_t>(sx * SwagGI::ATLAS_TEXELS)) * 4;
                const size_t index = static_cast<size_t>(row) * static_cast<size_t>(dimX) + static_cast<size_t>(sx);
                float* shown = packed_.atlas.data() + first;
                const bool same = (p.pos - slotCell_[index]).lenSq() < 1e-6f && probe[3] > 0.5f && shown[3] > 0.5f;
                slotCell_[index] = p.pos;
                if (!same || k >= 1.0f) {
                    std::copy(probe, probe + kFloats, shown);
                } else {
                    for (int i = 0; i < kFloats; ++i) {
                        const float d = probe[i] - shown[i];
                        if (std::abs(d) > 1e-4f * (std::abs(probe[i]) + 1e-2f)) shown[i] += d * k, easing = true;
                        else shown[i] = probe[i];
                    }
                }
                std::transform(shown, shown + kFloats, packed_.half.begin() + static_cast<std::ptrdiff_t>(first), toHalf);
            }
        }
        if (easing) moving.store(true, std::memory_order_relaxed);
    };
    if (grid_.parallelFor) grid_.parallelFor(0, rows, 8, body);
    else body(0, rows);
    return moving.load(std::memory_order_relaxed);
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
        for (const auto& m : static_) scene_.addMesh(m->vertices, m->indices, m->material, m->occludes);
        if (scene_.triangleCount() > 0) scene_.build();
        built_ = scene_.triangleCount() > 0;
        sceneDirty_ = false;
        stats_.rebuildMs = msSince(t0);
    }
    sinceRelight_ += dt_;
    if (relight_ && sinceRelight_ >= kRelightInterval) {
        // Old values stay visible until each probe is redone: no flash. Lights and sky keep the cached ray hits.
        retrace_ ? grid_.invalidateAll() : grid_.invalidateLighting();
        relight_ = retrace_ = false;
        sinceRelight_ = 0;
    }

    // What moved: the probes near where it was and where it is now (bounces and shadows reach a few cells).
    if (!changed_.empty()) {
        std::vector<SwagGI::SurfaceCache::Box> boxes;
        for (const Box& b : merged(std::move(changed_), 32)) boxes.push_back({b.min, b.max});
        grid_.invalidateGeometry(std::move(boxes));
        changed_.clear();
    }
    // Adaptive budget: as many probes as fit kTargetMs going by the last update (never fewer than a few).
    const int most = std::max(1, configured_);
    if (budget_ <= 0 || budget_ > most || !adaptive_) budget_ = most;
    grid_.cfg.maxDirtyPerFrame = budget_;

    std::array<int, SwagGI::MAX_GPU_LEVELS * 3> before{};
    if (!packed_.atlas.empty()) std::copy(std::begin(packed_.levels.base), std::end(packed_.levels.base), before.begin());
    grid_.lights = sun_;
    grid_.lights.insert(grid_.lights.end(), emitters_.begin(), emitters_.end());
    grid_.update(dt_, focus_);
    relightEmitters(); // for the next update

    const SwagGI::GpuLevels levels = SwagGI::gpuLevels(grid_);
    const bool scrolled = !std::equal(before.begin(), before.end(), std::begin(levels.base));
    if (grid_.lastUpdated > 0 || scrolled || packed_.atlas.empty() || settling_) { // nothing new: keep the GPU copy
        settling_ = pack();
        packed_.size = SwagGI::atlasInfo(grid_);
        packed_.levels = levels;
        packed_.normalBias = grid_.cfg.normalBias;
        packed_.visMargin = grid_.cfg.visibilityWeighting ? grid_.cfg.visMargin : 0.0f;
        ++packed_.version;
    }
    packed_.focus = focus_; // every update: unless the windows scrolled (repacked above), the GPU's atlas still matches
    if (!adaptive_) {
    } else if (grid_.stats.cost >= 0.95f * static_cast<float>(budget_) && grid_.stats.updateMs > 0.0) // a full batch: scale it toward the target
        budget_ = std::clamp(static_cast<int>(budget_ * std::clamp(kTargetMs / grid_.stats.updateMs, 0.5, 1.25)), std::min(8, most), most);
    else if (budget_ < most)
        budget_ = std::min(most, budget_ + std::max(1, budget_ / 8));
    stats_.probes = grid_.stats.probes;
    stats_.rays = grid_.stats.castRays;
    stats_.resolveMs = grid_.stats.updateMs;
    stats_.dirty = grid_.dirtyCount() + (grid_.geometryPending() ? 1 : 0);
    stats_.triangles = scene_.triangleCount();
    stats_.totalMs = msSince(t0);
}

} // namespace eng
