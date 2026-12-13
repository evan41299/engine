# Engine

C++23 · raylib · EnTT · Dear ImGui (docking, via rlImGui) · Box3D · miniaudio (optional)

## Architecture

```
Application ── Window (RAII) · ImGuiLayer · AssetManager · AudioEngine · Input · EventBus
   └─ Layers (editor / game): onFixedUpdate → onUpdate → onRender(alpha) → onImGui
Scene ── entt::registry + PhysicsWorld
   components: Tag, TransformComponent, MeshRenderer, RigidBody, Collider   (serialized)
               PhysicsBody, PreviousPose                                   (runtime only)
SceneRenderer ── lit shader, interpolates bodies between fixed steps
scene_io ── JSON save/load (assets/scenes/*.scene.json)
```

- **Adding a component:** define it in `scene/Components.hpp` with `kName`, add it to
  `SerializedComponents` and give it a `write`/`read` pair in `SceneSerializer.cpp`.
- **Physics:** entities with Transform + RigidBody + Collider get a Box3D body when the scene
  simulates. Only bodies Box3D reports as moved are synced back. `eng::physics` has no raylib
  dependency and is tested headless (`ctest`).
- **Input:** bind actions, not keys: `input.bind("jump"_hs, KEY_SPACE); input.pressed("jump"_hs)`.
- **Audio:** off by default (`-DENGINE_AUDIO=ON` builds the miniaudio backend; same API).

## Editor

Viewport: RMB orbit, MMB pan, wheel zoom. Hierarchy: right-click to create, Del to delete.
Play snapshots the scene and Stop restores it. Ctrl+S saves `assets/scenes/main.scene.json`.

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
