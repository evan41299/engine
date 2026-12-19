#pragma once
#include "engine/core/Profiler.hpp"

namespace eng {

/// GL timestamp queries (GL 3.3+) for the profiler's GPU zones; null where unavailable
/// (WebGL, GL ES, or no GL context yet).
[[nodiscard]] const GpuTimerBackend* glGpuTimers();
/// Submits batched draws and waits until the GPU has finished everything (glFinish).
void glFinishAll();

} // namespace eng
