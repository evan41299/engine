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

| Input | Action |
|---|---|
| LMB | Select (viewport) |
| W / E / R | Move / rotate / scale gizmo (Ctrl = snap) |
| RMB + WASD/QE | Fly (Shift faster, wheel = speed) |
| Alt+LMB, MMB, wheel | Orbit, pan, zoom |
| F | Focus selection |
| F5 | Play / Stop (Stop restores the scene) |
| Ctrl+S | Save `assets/scenes/main.scene.json` |

Hierarchy: right-click to create (cube, sphere, camera), right-click an entity to save it as a prefab.
During Play the viewport looks through the scene's primary Camera (View menu to turn off).

## Scripting (Swag)

Add a **Script** component and pick a `.swag` file from `assets/scripts`. Saving the file in Rider
hot-reloads it (state resets, `on begin` runs again); errors show in the Console with file:line.

Every entity is a device named after it (spaces etc. become `_`, duplicates get `_2`): a script can
say `Door.moveTo(0, 3, 0)`. Inside a script, `me` is its own entity.

| Device | Functions (properties read `getX` as `me.x`, write `setX` as `me.x = 1`) |
|---|---|
| entity / `me` | `x y z`, `moveTo(x,y,z)`, `move(dx,dy,dz)`, `yaw pitch roll`, `turn(deg)`, `lookAt(x,y,z)`, `forwardX/Y/Z`, `scale`, `color`, `impulse(x,y,z)`, `push(x,y,z)`, `setVelocity(x,y,z)`, `vx vy vz speed`, `name`, `lastHit`, `destroy` |
| `input` | `bind("jump", "space")`, `down/pressed/released("jump")`, `key("w")` |
| `world` | `spawn("Ball")`, `spawnAt("Ball", x, y, z)`, `raycast(x,y,z, dx,dy,dz)` then `hitX/Y/Z`, `time` |
| `audio` | `play("hit.wav")` (from `assets/audio`; build with `-DENGINE_AUDIO=ON`) |

Events: `when me.hit` (collision), `when me.enter` / `when me.exit` (trigger colliders), plus Swag's
`on begin` and `when tick`. Scripts run on the 60 Hz physics step, after physics.

The language lives in its own repo, [evan41299/Swag](https://github.com/evan41299/Swag), checked out
here as the `extern/swag` submodule. Language changes go there (with a test), then the engine moves its
submodule pointer to the new commit.

## Shipping

```bash
cmake --preset release -DENGINE_GAME_NAME="My Game"
cmake --build --preset release --target dist
./build/release/dist/My_Game/My_Game
```

The player runs `assets/scenes/main.scene.json` (or a scene path passed as the first argument) and
finds `assets/` next to its executable, so the dist folder runs anywhere. F11 toggles fullscreen.

## Layout

```
cmake/        Toolchain (ccache/mold/sanitizers), warnings, third-party deps
engine/       static lib: all engine code
  include/engine/<module>/   public headers
  src/<module>/              implementation + private headers
editor/       ImGui editor app (viewport, gizmos, hierarchy, inspector, console)
player/       the shipped game executable (+ `dist` target)
sandbox/      C++-only test app
extern/swag/  Swag language core: git submodule of evan41299/Swag
tests/        unit/smoke tests (ctest)
assets/       scenes, scripts (.swag), prefabs, audio, models, textures
tools/        asset pipeline, codegen, scripts
```

Third-party types (miniaudio, Box3D) stay behind pimpl in `engine/src`, so swapping a
backend never forces game code to recompile.

## Build

Clone with the Swag submodule (or run `git submodule update --init` in an existing clone):

```bash
git clone --recurse-submodules https://github.com/evan41299/engine.git
```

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
