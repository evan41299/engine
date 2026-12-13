# Engine

C++23 · raylib · Dear ImGui (docking, via rlImGui) · miniaudio · Box3D

## Layout

```
cmake/        Toolchain (ccache/mold/sanitizers), warnings, third-party deps
engine/       static lib: all engine code
  include/engine/<module>/   public headers
  src/<module>/              implementation + private headers
editor/       ImGui editor app (dockspace, panels)
sandbox/      game/test app
tests/        unit/smoke tests (ctest)
assets/       textures, audio, models, shaders (ENGINE_ASSET_DIR in dev builds)
tools/        asset pipeline, codegen, scripts
```

Third-party types (miniaudio, Box3D) stay behind pimpl in `engine/src`, so swapping a
backend never forces game code to recompile.

## Build

```bash
sudo apt install build-essential cmake ninja-build ccache mold \
  libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl1-mesa-dev libasound2-dev
cmake --preset debug
cmake --build --preset debug
./build/debug/bin/editor
```

Fedora: `sudo dnf install gcc-c++ cmake ninja-build ccache mold libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel mesa-libGL-devel alsa-lib-devel`
Arch: `sudo pacman -S base-devel cmake ninja ccache mold libx11 libxrandr libxinerama libxcursor libxi mesa alsa-lib`

## Rider

Open the folder (File > Open > select CMakeLists.txt). Rider picks up `CMakePresets.json`;
profiles live in Settings > Build, Execution, Deployment > CMake.
