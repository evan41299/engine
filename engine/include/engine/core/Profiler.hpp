#pragma once
#include <mutex>
#include <deque>
#include <atomic>
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

/// Frame profiler: nested CPU zones, GPU zones (GL timestamp queries, read back a few frames
/// later so they never stall), and per-frame counters, kept for the last few seconds.
///
///     void Physics::step() {
///         ENG_PROFILE("Physics");           // CPU time of this scope
///         ...
///     }
///     { ENG_PROFILE_GPU("Shadows"); ... }    // CPU and GPU time of the draws in this scope
///     ENG_PROFILE_COUNT("Draw calls", n);
///
/// Main thread only. Costs a clock read per zone; build with -DENG_PROFILING=OFF to compile out.
namespace eng {

/// Timestamp queries on the GPU, supplied by the renderer (GL) or a test. Null = no GPU zones.
struct GpuTimerBackend {
    void (*flush)();                                // submit batched draws before a timestamp
    void (*create)(int n, unsigned* queries);
    void (*timestamp)(unsigned query);              // record when the GPU reaches this point
    bool (*available)(unsigned query);
    uint64_t (*result)(unsigned query);             // nanoseconds
};

class Profiler {
public:
    using Id = uint16_t;
    static constexpr size_t kHistory = 300; // frames kept (5 s at 60 fps)
    static constexpr size_t kRing = kHistory + 1; // + the frame being recorded

    struct Zone {
        Id name;
        uint16_t depth;
        float start; // ms from the frame's start
        float ms;    // duration
    };
    struct Frame {
        uint64_t index = 0;
        float cpuMs = 0.0f; // whole frame, start to start (includes vsync / FPS cap waits)
        float gpuMs = -1.0f; // GPU time of the root GPU zones; < 0 until the GPU's answer arrives
        std::vector<Zone> cpu, gpu;
        std::vector<std::pair<Id, double>> counters;
    };
    /// One zone name aggregated over some frames (ms are per-frame averages).
    struct Stats {
        Id name;
        float totalMs = 0; // inclusive: with the zones inside it
        float selfMs = 0;  // exclusive: what this zone itself did
        float maxMs = 0;   // worst single frame (inclusive)
        float calls = 0;   // per frame
    };

    static Profiler& get() noexcept;
    /// Enables GPU zones (call once a GL context exists).
    void setGpuBackend(const GpuTimerBackend* backend) noexcept { gpu_.backend = backend; }
    /// --gpu-sync: wait for the GPU at the end of every GPU zone, while the zone is still the live one. Slow,
    /// but a hang on the GPU then shows (watchdog, crash report) in the pass that caused it, not the next
    /// one that happened to wait.
    void setGpuSync(void (*finish)()) noexcept { gpuFinish_ = finish; }
    void gpuSync() const {
        if (gpuFinish_) gpuFinish_();
    }

    Id intern(std::string_view name);
    /// The zones the main thread is inside right now, "Viewport > Render View > Scene": for a watchdog
    /// on another thread (core/Watchdog.hpp). Safe from any thread.
    [[nodiscard]] std::string liveStack() const;
    /// liveStack() into `out` (always terminated) without locking or allocating, for a crash handler:
    /// racy if a new zone name is being added at that very moment, which is fine for a last word.
    void liveStackRaw(char* out, size_t size) const noexcept;
    /// Frames begun so far; readable from any thread (a watchdog's sign of life).
    [[nodiscard]] uint64_t heartbeat() const noexcept { return heartbeat_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::string_view name(Id id) const noexcept { return id < names_.size() ? std::string_view(names_[id]) : "?"; }

    void beginFrame();
    void endFrame();

    void push(Id zone);
    void pop();
    void gpuPush(Id zone);
    void gpuPop();
    void count(Id counter, double value);

    /// Stops recording new frames (history stays for inspection).
    void setPaused(bool paused) noexcept { paused_ = paused; }
    [[nodiscard]] bool paused() const noexcept { return paused_; }
    [[nodiscard]] bool gpuSupported() const noexcept { return gpu_.backend != nullptr; }

    /// Recorded frames, oldest first (at most kHistory).
    [[nodiscard]] size_t frames() const noexcept { return count_; }
    [[nodiscard]] const Frame& frame(size_t i) const noexcept { return ring_[(head_ + kRing - count_ + i) % kRing]; }
    /// Per-name totals over frames [first, first + n), sorted by self time, largest first.
    [[nodiscard]] std::vector<Stats> stats(size_t first, size_t n, bool gpu) const;

private:
    Profiler();
    Frame& current() noexcept { return ring_[head_]; }
    [[nodiscard]] double now() const noexcept;
    void resolveGpu();
    Frame* find(uint64_t index) noexcept;

    struct Hash {
        using is_transparent = void;
        size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
    };
    std::deque<std::string> names_; // a deque: names never move, so liveStack() can read them while new ones arrive
    std::unordered_map<std::string, Id, Hash, std::equal_to<>> ids_;
    mutable std::mutex namesMutex_;
    static constexpr int kLive = 32;
    std::array<std::atomic<Id>, kLive> live_{}; // the open zones, written by the main thread only
    std::atomic<int> liveDepth_{0};
    std::atomic<uint64_t> heartbeat_{0};
    std::vector<Frame> ring_;
    size_t head_ = 0, count_ = 0;
    uint64_t frameIndex_ = 0;
    double frameStart_ = 0;
    bool inFrame_ = false, paused_ = false, recording_ = false;
    std::vector<size_t> stack_, gpuStack_; // open zones (indices into current().cpu / .gpu)

    struct GpuSlot { // one frame's timestamp queries, waiting for the GPU
        uint64_t frame = 0;
        std::vector<unsigned> queries; // two per zone: start, end
        size_t used = 0;
        bool pending = false;
    };
    struct Gpu {
        const GpuTimerBackend* backend = nullptr;
        std::vector<GpuSlot> slots = std::vector<GpuSlot>(4); // a frame's results arrive a few frames later
        size_t slot = 0;
        bool active = false; // this frame records GPU zones
    } gpu_;
    void (*gpuFinish_)() = nullptr;
};

struct ProfileScope {
    explicit ProfileScope(Profiler::Id id) { Profiler::get().push(id); }
    ~ProfileScope() { Profiler::get().pop(); }
    ProfileScope(const ProfileScope&) = delete;
    ProfileScope& operator=(const ProfileScope&) = delete;
};

struct GpuProfileScope {
    explicit GpuProfileScope(Profiler::Id id) {
        Profiler::get().push(id);
        Profiler::get().gpuPush(id);
    }
    ~GpuProfileScope() {
        Profiler::get().gpuSync();
        Profiler::get().gpuPop();
        Profiler::get().pop();
    }
    GpuProfileScope(const GpuProfileScope&) = delete;
    GpuProfileScope& operator=(const GpuProfileScope&) = delete;
};

} // namespace eng

#define ENG_PROF_CAT2(a, b) a##b
#define ENG_PROF_CAT(a, b) ENG_PROF_CAT2(a, b)
#if !defined(ENG_PROFILING) || ENG_PROFILING
#define ENG_PROFILE(name)                                                                                     \
    static const ::eng::Profiler::Id ENG_PROF_CAT(engProfId, __LINE__) = ::eng::Profiler::get().intern(name); \
    const ::eng::ProfileScope ENG_PROF_CAT(engProfScope, __LINE__) { ENG_PROF_CAT(engProfId, __LINE__) }
#define ENG_PROFILE_GPU(name)                                                                                 \
    static const ::eng::Profiler::Id ENG_PROF_CAT(engProfId, __LINE__) = ::eng::Profiler::get().intern(name); \
    const ::eng::GpuProfileScope ENG_PROF_CAT(engProfScope, __LINE__) { ENG_PROF_CAT(engProfId, __LINE__) }
/// A zone whose name is only known at run time (a script's file): a hash lookup per use.
#define ENG_PROFILE_DYNAMIC(name) const ::eng::ProfileScope ENG_PROF_CAT(engProfScope, __LINE__){::eng::Profiler::get().intern(name)}
#define ENG_PROFILE_COUNT(name, value)                                          \
    do {                                                                        \
        static const ::eng::Profiler::Id engProfCounter = ::eng::Profiler::get().intern(name); \
        ::eng::Profiler::get().count(engProfCounter, static_cast<double>(value)); \
    } while (0)
#else
#define ENG_PROFILE(name)
#define ENG_PROFILE_GPU(name)
#define ENG_PROFILE_DYNAMIC(name)
#define ENG_PROFILE_COUNT(name, value) ((void)0)
#endif
