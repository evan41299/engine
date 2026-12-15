#pragma once
#include <cstdint>

#include <engine/core/Profiler.hpp>

/// Where the frame time goes: a frame-time graph (work vs. waiting for vsync / the FPS cap),
/// a flame chart of one frame (CPU and GPU), a sortable table of the costliest zones averaged
/// over a window of frames, and counters. Click a frame in the graph to inspect it (pauses).
class ProfilerPanel {
public:
    void draw(bool* open);

private:
    void toolbar(eng::Profiler& p);
    void graph(eng::Profiler& p);
    void timeline(eng::Profiler& p, const eng::Profiler::Frame& f);
    void table(eng::Profiler& p, size_t first, size_t n, bool gpu);
    void counters(eng::Profiler& p, size_t first, size_t n);
    [[nodiscard]] const eng::Profiler::Frame* shown(eng::Profiler& p) const;

    uint64_t selected_ = 0; // frame index being inspected (0 = the latest)
    int window_ = 1;        // averaging window: index into kWindows
    float zoom_ = 1.0f;     // timeline horizontal zoom
};
