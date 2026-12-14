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

The window has its own title bar (drag to move, double-click to maximize, edges to resize, and
minimize/maximize/close buttons). If your desktop won't let it move (some native Wayland sessions),
turn it off under **View > Custom Title Bar** to get the normal OS frame back.

| Menu | What's there |
|---|---|
| File | Save (Ctrl+S), Reload From Disk, New Demo Scene, Quit (Ctrl+Q, asks about unsaved changes) |
| Edit | Undo/Redo (Ctrl+Z / Ctrl+Y or Ctrl+Shift+Z), Cut/Copy/Paste (system clipboard), Duplicate (Ctrl+D), Delete, Select None (Esc), Focus (F) |
| View | Game camera in Play, gizmo world/local, snap, custom title bar |
| Window | Show/hide each panel; Reset Layout |
| Layout | Save Layout As..., switch between saved layouts, delete them, Reset to Default |

The tool strip under the menu has Move/Rotate/Scale (W/E/R), Local/World, Snap with its step,
Play/Stop (F5), Pause (F6), Step one physics tick (F7), and Game camera.

| Input | Action |
|---|---|
| LMB | Select (viewport) |
| RMB + WASD/QE | Fly (Shift faster, wheel = speed) |
| Alt+LMB, MMB, wheel | Orbit, pan, zoom |
| Ctrl while dragging a gizmo | Flip snapping |

Undo records the whole scene each time an edit finishes (mouse release, Enter, Tab), up to 200
steps; Play/Stop never touches history. The title shows `*` while there are unsaved changes.

Layouts and preferences live in `~/.config/engine-editor/` (`imgui.ini`, `layouts/*.ini`). A saved
layout includes which panels are open; it never changes your preferences.

Hierarchy: right-click to create (cube, sphere, camera); right-click an entity to copy, duplicate,
save it as a prefab or delete it.

## Logs and crashes

Everything the engine logs goes to the terminal (Rider's Run window), the editor's **Console > Log**
tab, and a file: `~/.local/state/engine-editor/engine-editor.log` (the game uses its own name). The
previous run is kept as `.prev.log`, so after a crash you can still read what happened. A crash
appends the cause (e.g. a failed Box3D assert, with file:line) and a stack trace. For the full
picture, run under the debugger: Rider **Shift+F9** stops on the crash with the call stack and variables.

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
editor/       ImGui editor app (viewport, gizmos, panels, undo, layouts, title bar)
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
