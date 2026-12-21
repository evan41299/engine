#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include <quilt.h>

#include "engine/physics/PhysicsWorld.hpp"

namespace eng {

/// The engine's worker threads (a quilt scheduler) and the bridge physics steps through.
///
///     jobs.start(Jobs::autoWorkers());
///     jobs.scheduler().parallel_for(0, n, 256, [&](uint32_t a, uint32_t b, quilt::TaskContext&) { ... });
///
/// With 0 workers everything runs on the calling thread (no threads are started).
class Jobs final : public PhysicsJobs {
public:
    Jobs() = default;
    ~Jobs() override { stop(); }
    Jobs(const Jobs&) = delete;
    Jobs& operator=(const Jobs&) = delete;

    /// CPU cores - 1 (the main thread is the other one), at most kMaxAuto: Box3D scales best on
    /// performance cores sharing a cache, and a game's other threads need room too.
    static constexpr uint32_t kMaxAuto = 8;
    [[nodiscard]] static uint32_t autoWorkers() noexcept;

    /// (Re)starts with `workers` threads; waits for running work first. Not from inside a job.
    /// Work that spans frames (GI's background update) is finished first through its drain.
    void start(uint32_t workers);
    void stop();

    /// Something that keeps work running on these threads between calls (GI's background update)
    /// registers how to finish it: start() and stop() call it on their thread before the threads go.
    /// Returns a handle for removeDrain().
    size_t addDrain(std::function<void()> finish);
    void removeDrain(size_t handle);

    [[nodiscard]] quilt::Scheduler& scheduler() noexcept { return scheduler_; }
    /// The application's workers (null outside an Application, e.g. tools and tests): plugins run here.
    [[nodiscard]] static Jobs* shared() noexcept { return shared_; }
    static void setShared(Jobs* jobs) noexcept { shared_ = jobs; }
    [[nodiscard]] bool running() const noexcept { return scheduler_.initialized(); }

    // PhysicsJobs
    [[nodiscard]] uint32_t workers() const noexcept override { return scheduler_.get_thread_count(); }
    void* run(void (*task)(void*), void* context) override;
    void wait(void* handle) override;

private:
    struct Slot {
        quilt::TaskGroup group;
        std::atomic<bool> used{false};
    };
    static inline Jobs* shared_ = nullptr;
    quilt::Scheduler scheduler_;
    std::array<Slot, 512> slots_{}; // Box3D: at most B3_MAX_TASKS (256) per step, plus one carried over
    std::atomic<uint32_t> next_{0};
    std::vector<std::pair<size_t, std::function<void()>>> drains_;
    size_t nextDrain_ = 1;
    void drain();
};

} // namespace eng
