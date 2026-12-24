# gfxbench

Phase 0 of the raygpu question: the same scenes drawn through **OpenGL** (raylib 5.5 / rlgl, GLSL 330, the engine's
path today) and **Vulkan** (raygpu's WGVK backend, GLSL 450 through glslang), timed the same way.

## Build and run (Release, standalone)

```
cmake -S tools/gfxbench -B build/gfxbench -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/gfxbench
build/gfxbench/gfxbench_opengl
build/gfxbench/gfxbench_vulkan
```

Needs the Vulkan runtime that comes with any current GPU driver (no SDK). On a laptop with two GPUs, run each exe once per
GPU: Windows Settings > Display > Graphics, add both exes and choose "Power saving" (Intel) or "High performance" (NVIDIA).
Each run prints a table and writes `gfxbench_<backend>.csv` to the working directory.

Options: `--width 1600 --height 900 --warmup 60 --frames 300 --shots` (`--shots` saves a PNG per scenario, to check both
backends draw the same picture).

## What it measures

Vsync is off, so **frame** time is whichever of CPU or GPU is slower; **cpu** is the time to record and submit the
frame's draws. cpu close to frame means CPU-bound; frame well above cpu means GPU-bound.

| scenario | tells us |
|---|---|
| instanced 100k / 1M cubes | vertex throughput, one call |
| separate 2k / 10k draws | per-draw cost with a uniform update before each draw (how the engine draws meshes today, and a straight port) |
| packed 10k draws | Vulkan only: all offsets in one buffer, each draw picks its slot by firstInstance; what a proper port would do |
| fill 4 / 12 heavy passes | fragment throughput, full-screen, depth off |

The interesting numbers: separate vs packed (how much a port must restructure per-draw data to win), and fill (whether
the driver differs at all once the CPU is out of the way).
