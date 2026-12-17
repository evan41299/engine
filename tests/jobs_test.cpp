// Physics on the engine's job system (quilt): same results as single-threaded, rebuilds, and the
// tasks Box3D hands out really spread over the workers. Headless (eng::physics + eng::jobs).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include <engine/core/Jobs.hpp>
#include <engine/physics/PhysicsWorld.hpp>

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

/// A pile big enough that Box3D splits its step into tasks: boxes and spheres dropped in a grid.
struct Pile {
    std::vector<eng::Vec3f> positions;
    double ms = 0;
};

Pile simulate(eng::PhysicsJobs* jobs, int steps) {
    eng::PhysicsWorld world({0, -9.81f, 0}, jobs);
    (void)world.createBody({.type = eng::BodyType::Static, .halfExtents = {30, 0.5f, 30}, .userData = 1});
    uint32_t id = 2;
    for (int y = 0; y < 12; ++y)
        for (int x = 0; x < 10; ++x)
            for (int z = 0; z < 10; ++z, ++id)
                (void)world.createBody({.position = {x * 1.1f - 5.0f + (y % 2) * 0.3f, 1.0f + y * 1.2f, z * 1.1f - 5.0f},
                                        .shape = (x + y + z) % 3 == 0 ? eng::ColliderShape::Sphere : eng::ColliderShape::Box,
                                        .halfExtents = {0.5f, 0.5f, 0.5f},
                                        .radius = 0.5f,
                                        .userData = id});
    Pile out;
    out.positions.resize(id);
    const auto t0 = std::chrono::steady_clock::now();
    for (int s = 0; s < steps; ++s) {
        world.step(1.0f / 60.0f, 4);
        for (const auto& m : world.moves()) out.positions[m.userData] = m.position;
    }
    out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return out;
}

/// Counts which threads ran tasks.
struct CountingJobs final : eng::PhysicsJobs {
    eng::Jobs& inner;
    std::atomic<int> tasks{0};
    std::mutex m;
    std::set<std::thread::id> threads;
    explicit CountingJobs(eng::Jobs& j) : inner(j) {}
    uint32_t workers() const noexcept override { return inner.workers(); }
    struct Wrapped {
        void (*task)(void*);
        void* context;
        CountingJobs* self;
    };
    std::vector<Wrapped> wrapped = std::vector<Wrapped>(4096);
    std::atomic<uint32_t> next{0};
    void* run(void (*task)(void*), void* context) override {
        Wrapped& w = wrapped[next.fetch_add(1) % wrapped.size()];
        w = {task, context, this};
        return inner.run(
            [](void* p) {
                auto& wr = *static_cast<Wrapped*>(p);
                {
                    std::lock_guard<std::mutex> lk(wr.self->m);
                    wr.self->threads.insert(std::this_thread::get_id());
                }
                ++wr.self->tasks;
                wr.task(wr.context);
            },
            &w);
    }
    void wait(void* handle) override { inner.wait(handle); }
};

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    constexpr int kSteps = 240;
    const Pile serial = simulate(nullptr, kSteps);

    eng::Jobs jobs;
    jobs.start(3);
    const Pile threaded = simulate(&jobs, kSteps);
    const bool same = serial.positions.size() == threaded.positions.size() &&
                      std::memcmp(serial.positions.data(), threaded.positions.data(), serial.positions.size() * sizeof(eng::Vec3f)) == 0;
    check(same, "1200 bodies, 240 steps: 4 threads give bit-identical results to 1");
    float highest = 0;
    for (const auto& p : threaded.positions) highest = std::max(highest, p.y);
    check(highest > 0.4f && highest < 15.0f, "the pile settles (sanity)");
    // Timing (informational): workers + the caller matched to the machine's hardware threads.
    eng::Jobs matched;
    matched.start(std::max(1u, std::thread::hardware_concurrency()) - 1);
    const Pile fit = simulate(&matched, kSteps);
    matched.stop();
    std::printf("     240 steps: 1 thread %.0f ms | %u workers + caller %.0f ms | 3 workers + caller %.0f ms (%u hardware threads)\n",
                serial.ms, std::max(1u, std::thread::hardware_concurrency()) - 1, fit.ms, threaded.ms, std::thread::hardware_concurrency());

    CountingJobs counting(jobs);
    (void)simulate(&counting, 30);
    check(counting.tasks > 30 && counting.threads.size() >= 2, "Box3D's tasks run on more than one thread");

    // Rebuild rules: an empty world follows the worker count; one with bodies waits.
    eng::PhysicsWorld world({0, -9.81f, 0}, &jobs);
    check(world.stepThreads() == 4, "a world on 3 workers steps on 4 threads (workers + caller)");
    jobs.start(1);
    check(world.setJobs(&jobs) && world.stepThreads() == 2, "an empty world rebuilds for a new worker count");
    (void)world.createBody({.userData = 7});
    jobs.start(2);
    check(!world.setJobs(&jobs) && world.stepThreads() == 2, "a world with bodies keeps its threads until it's empty");
    world.step(1.0f / 60.0f); // still steps fine on a pool of a different size
    jobs.stop();
    world.step(1.0f / 60.0f); // and with no pool at all (tasks run inline)
    check(world.bodyCount() == 1, "steps with a resized or stopped pool");

    eng::Jobs none;
    none.start(0);
    eng::PhysicsWorld serialWorld({0, -9.81f, 0}, &none);
    check(serialWorld.stepThreads() == 1 && !none.running(), "0 workers: no threads, single-threaded step");

    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
