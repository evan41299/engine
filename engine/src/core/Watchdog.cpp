#include "engine/core/Watchdog.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>

#include <raylib.h>

#include "engine/core/Profiler.hpp"

namespace eng {

Watchdog::Watchdog(double firstReportSeconds) : first_(firstReportSeconds), thread_([this](std::stop_token stop) { watch(stop); }) {}

void Watchdog::watch(std::stop_token stop) const {
    using Clock = std::chrono::steady_clock;
    std::mutex m;
    std::condition_variable_any cv;
    const Profiler& profiler = Profiler::get();
    uint64_t lastBeat = profiler.heartbeat();
    auto lastChange = Clock::now();
    double nextReport = first_;
    bool reported = false;
    while (!stop.stop_requested()) {
        {
            std::unique_lock lock(m);
            cv.wait_for(lock, stop, std::chrono::milliseconds(250), [] { return false; });
        }
        const uint64_t beat = profiler.heartbeat();
        const double stuck = std::chrono::duration<double>(Clock::now() - lastChange).count();
        if (beat != lastBeat) {
            if (reported) TraceLog(LOG_WARNING, "SLOW: frames resumed after %.1f s", stuck);
            lastBeat = beat;
            lastChange = Clock::now();
            nextReport = first_;
            reported = false;
            continue;
        }
        if (stuck < nextReport) continue;
        TraceLog(LOG_WARNING, "SLOW: no frame for %.1f s; main thread in: %s", stuck, profiler.liveStack().c_str());
        if (nextReport >= 10 && nextReport < 30) // once, while it's still stuck
            TraceLog(LOG_WARNING, "SLOW: if it never recovers, start with --safe (GI, prepass, reflections off) and report the line above");
        reported = true;
        nextReport = nextReport < 10 ? 10 : nextReport < 30 ? 30 : nextReport + (nextReport < 60 ? 30 : 60);
    }
}

} // namespace eng
