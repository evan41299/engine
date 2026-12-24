#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <engine/core/Profiler.hpp>

/// Where the frame time goes: a frame-time graph (work vs. waiting for vsync / the FPS cap),
/// a flame chart of one frame (CPU and GPU), a sortable table of the costliest zones averaged
/// over a window of frames, and counters. Click a frame in the graph to inspect it (pauses).
class ProfilerPanel {
public:
    void draw(bool* open);

    /// "What's slow?": the editor turns rendering features off one at a time and times each (EditorBench.cpp).
    struct BenchRow {
        std::string name;
        float work = 0, gpu = -1, frame = 0; // ms, averaged
    };
    struct Bench {
        std::function<void()> start;  // set by the editor
        std::vector<BenchRow> rows;   // the first: everything on
        std::string status;           // "Testing: no shadows (3/12)", "" when idle
    } bench;

private:
    void toolbar(eng::Profiler& p);
    void graph(eng::Profiler& p);
    void timeline(eng::Profiler& p, const eng::Profiler::Frame& f);
    void table(eng::Profiler& p, size_t first, size_t n, bool gpu);
    void counters(eng::Profiler& p, size_t first, size_t n);
    void benchView();
    [[nodiscard]] const eng::Profiler::Frame* shown(eng::Profiler& p) const;

    uint64_t selected_ = 0; // frame index being inspected (0 = the latest)
    int window_ = 1;        // averaging window: index into kWindows
    float zoom_ = 1.0f;     // timeline horizontal zoom
};
