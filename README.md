# Engine

C++23 · raylib · EnTT · Dear ImGui (docking, via rlImGui) · Box3D · miniaudio

## Architecture

```
Application ── Window (RAII) · ImGuiLayer · AssetManager · MaterialLibrary · AudioEngine · Input · EventBus
   └─ Layers (editor / game): onFixedUpdate → onUpdate → onRender(alpha) → onImGui
Scene ── entt::registry + PhysicsWorld + WorldSettings (per level)
   components: Tag, TransformComponent, Parent, MeshRenderer, RigidBody, Collider   (serialized)
               PhysicsBody, PreviousPose                                   (runtime only)
SceneRenderer ── draws MeshRenderers grouped by material, interpolates bodies between fixed steps
MaterialLibrary ── compiles materials into the lit template, instances, hot reload, binding
eng::shadertools ── GLSL #include/#line preprocessing, driver-log parsing, material params (headless)
scene_io ── JSON save/load (assets/scenes/*.scene.json)
```

- **Adding a component:** game components are plain structs in the project's C++ (see "C++ game
  code"). Engine built-ins live in `scene/Components.hpp` with `kName`, in `SerializedComponents`
  with a `write`/`read` pair in `SceneSerializer.cpp`, and in `game::Registry::reserved`.
- **Physics:** entities with Transform + RigidBody + Collider get a Box3D body when the scene
  simulates. Only bodies Box3D reports as moved are synced back. `eng::physics` has no raylib
  dependency and is tested headless (`ctest`).
- **Input:** actions, not keys, for up to 4 local players. Bindings are data (`Project::input`,
  Project Settings > Game > Input): keys, mouse buttons and gamepads (`pad_a`, sticks as half-axes
  `pad_lx-`/`pad_lx+`, triggers `pad_lt`/`pad_rt`), shared by every player. Each player owns devices
  (handed out automatically) and gets one `InputFrame` per tick; queries take the player
  (`input.pressed("jump", player)`), and an entity's player is its `Owner` (inherited down the
  tree). `takeStep`/`setStep` let a replay or network layer record or supply a player's frames.
- **Simulation rule:** game state changes only in `onFixedUpdate`; `onUpdate`/`onRender` only
  present it (see `core/Layer.hpp`). Scripts, physics, camera arms and the Play-time sky clock all
  run in the fixed step.
- **Entity ids:** every entity has an `EntityId` (64-bit, saved as 16 hex digits) that survives
  save/load, undo and Play/Stop; `Scene::find(id)` gets it back. Instances, pastes and duplicates
  get fresh ones. Refer to entities across saves by id, never by `entt::entity`.
- **File formats:** scenes, prefabs and `project.json` carry a version and upgrade on load through
  `core/Migration.hpp` (one step per version). Changing a format means adding a step and bumping
  the version, never breaking old files.
- **Audio:** miniaudio: WAV, OGG Vorbis, MP3, FLAC and QOA clips, 3D per split-screen view, streamed music, 256 voices. `-DENGINE_AUDIO=OFF` swaps in a silent backend (same API). Clips are decoded once and kept; use QOA for effects (~3.2 bits/sample, 1/5 of WAV, near-free decode) and OGG for music. `tools/gen_demo_sounds.py` synthesizes the Demo's and encodes QOA.

## Projects

A game is a project folder; the editor and the player open projects, not loose files.

```
MyGame/
  project.json   {"name": "MyGame", "startupScene": "scenes/main.scene.json"}
  assets/        scenes/ scripts/ prefabs/ models/ textures/ audio/
  .engine/       editor scratch (trash): safe to delete, gitignored
```

Every path inside the project (scenes, Script components, prefabs, models) is relative to
`assets/`, so a project can live anywhere and be its own git repo. `projects/Demo` is the engine's
own demo project: put demo scenes and sample content there.

- `editor [path/to/project]` opens a project (default: the last one opened, else Demo).
- **File** menu: New/Open/Save/Save As scene, Set as Startup Scene, New Project, Open Project,
  Recent Projects, Project Settings, Show Project Folder. **Project Settings** opens as a tab beside
  the viewport, laid out like Unreal's: categories on the left under Project (General, C++), Game
  (Simulation, Players, Input, Game Window) and Rendering (Rendering, Meshes, Shadows & Lights, Global
  Illumination, Contact Shadows, Planar Reflections, Post Processing), with a search box that finds a
  page by its settings' names ("vsync", "bloom", "lod"). It remembers the last page. Every edit is
  saved to project.json when it finishes. Adding a page is one `add(group, name, keywords, draw)` in
  `EditorLayer::buildSettingsPages`; the layout is `editor/src/SettingsPages.*`, reusable for other
  settings windows.
- Switching scenes or projects, and quitting, ask first if there are unsaved changes.

### Content Browser

The project's `assets/` folder as a panel: folder tree, tiles, breadcrumb, search across the whole
project. Double-click opens (scenes load, prefabs and models are placed, scripts open in your
default editor, so set Rider as the handler for `.swag`). Drag a tile:

- into the **viewport**: prefabs/models are placed where the mouse meets the ground; a `.swag`
  dropped on an entity becomes its script; a scene opens;
- onto any asset field (a mesh's Model or Material, a Script's file, a material's texture...).

**Asset pickers.** Click any asset field (Model, Material, Script file, a material's textures, the
master material, Player Prefab, Startup Scene) to search every asset of the right kind: type to
filter (several words narrow it down: `rock norm`), arrows + Enter to pick, Esc to close; images
show thumbnails (hover for a bigger one). Project assets are listed first; tick **Engine content**
to also list the engine's own (`engine:` textures, materials...), remembered between sessions.
Code: `editor/src/AssetPicker.*` (UI), `editor/src/AssetCatalog.*` (scan, search, filters).

Right-click for New Folder/Script/Scene, Rename, Delete (moves to `.engine/trash`), Copy Path, Show
in File Manager. Drop files from your file manager onto the editor window to import them into the
open folder.

## Code editor and Settings

Scripts and shaders open in a built-in **Code** panel (tabbed next to the Viewport): Swag coloring
(keywords and builtins from the language core), GLSL for `.glsl .vs .fs .vert .frag .comp`, WGSL,
JSON, Markdown. Swag files are checked and shaders compiled as you type: problem lines get a red
marker (hover to read), and the status line jumps to the first one. Ctrl+S saves (scripts hot-reload in Play), Ctrl+F
finds/replaces, Ctrl+W closes. Clicking a script error in the Console opens the file at that line.

**Settings** (top menu bar):
- *General*: title bar, viewport/gizmo/snap defaults.
- *Scripts & Code*: built-in editor or an external one. The external command takes `{file}` and
  `{line}` (presets for Rider, VS Code, Kate, Zed; empty = your desktop's default app); font size,
  tab size, whitespace, minimap, light colors.
- *Style*: theme (Engine, ImGui Dark/Light/Classic), accent color, text size, rounding, spacing,
  borders, every color, and ImGui's full style editor. Saved automatically to
  `~/.config/engine-editor/style.ini`.

## Materials and shaders

Unreal's material → material instance split, in GLSL:

- **Material** (`*.material.glsl`): a function that fills in the surface for each pixel. Its
  `uniform`s are its parameters; the initializer is the default and a trailing comment says how it's
  edited: `@range(0,1)` slider, `@color`, `@enum(A,B,C)`, `@label(Text)`, `@default(white|black|gray|normal)`
  for textures, `@hidden`; a `// @group(Name)` line starts a section.

  ```glsl
  #include "engine:shaders/include/noise.glsl"
  // @group(Look)
  uniform vec3 color = vec3(0.8, 0.5, 0.3);  // @color
  uniform float roughness = 0.5;            // @range(0.03,1)
  void surface(SurfaceInput i, inout Surface s) {
      s.albedo = color * (0.6 + 0.4 * fbm(i.worldPos * 3.0, 4)) * i.tint.rgb;
      s.roughness = roughness;
  }
  ```
  `SurfaceInput` has world/object position and normal, view direction, uv, vertex color, the
  MeshRenderer tint and time; `Surface` has albedo, alpha, normal, roughness, metallic, emissive,
  occlusion, alphaClip, unlit (emissive only, no lighting cost) (`content/shaders/include/surface.glsl`). Lighting (GGX + sky/ground ambient),
  fog, ACES tonemapping and gamma come from the template (`content/shaders/lit.fs`).
- **Vertex section**: code between `#pragma vertex` and `#pragma endvertex` goes into the vertex
  shader instead and defines `void vertex(inout Vertex v)` (object `position/normal/uv/color`,
  writable `worldPos/worldNormal`; `viewPos`, `viewForward`, `time` are there too). Such a material
  stays out of the depth prepass. Its shadow follows it: the shadow maps draw it through its vertex
  section too (a depth variant of the material, `shadow.vs`; billboards' shadows face the camera, as
  they do). Libraries for it:
  - `include/billboard.glsl`: `faceCamera(v[, spin])` (parallel to the screen), `facePosition`
    (turned toward the eye), `faceAxis(v, axis)` and `faceUpright(v)` (turn only around an axis).
    The quad's size is the entity's X/Y scale. Any material can face the camera with three lines.
  - `include/flipbook.glsl`: `flipbookUV(uv, columns, rows, frame)`, `flipbookBlend(...)` (cross-fades
    frames).
- **Blending**: `#pragma blend additive` (adds light: glows, sparks; no sorting needed) or `#pragma blend
  alpha` (see-through). Blended materials draw after every solid mesh, test depth without writing it, and
  stay out of the depth prepass. Default: opaque.
- **Sprite** (`engine:materials/Sprite.material.glsl`, **Create > Sprite**, mesh `builtin:quad`): a
  masked camera-facing card. Shape (picture, circle, soft dot, square), cutout, tint/vertex color,
  flipbook (columns, rows, fps), facing (camera, upright, position), spin, lit or unlit plus glow.
  Instances of it batch like any other material.
- **Material instance** (`*.mat.json`): a material plus the parameters you changed. Double-click one
  (or MeshRenderer > Material > Edit) for the **Material** panel: live preview (drag to turn),
  sliders, checkboxes, colors, texture slots (drop an image), Reset per parameter, the material's
  compile errors. Changes show in the viewport at once and save when you let go of a control.
- **MasterLit** (`engine:materials/MasterLit.material.glsl`): the procedural master material. Base
  and second color mixed by a pattern (fbm noise, cells, cracks, stripes, checker; world or object
  space, scrolling), optional triplanar albedo map, roughness/metallic with pattern variation,
  tangent-free bump from the pattern, cavity darkening, emissive with pattern mask and pulse, rim
  light, **Two Sided** (back faces drawn and lit: leaves, cloth, single planes; any material with a
  bool `twoSided` parameter gets it) and **Map By UV** (the albedo map by the mesh's UVs instead of
  projected). The Demo's Stone, Wood, Gold, Lava and Player instances are all MasterLit.
- **Imported glTF / GLB models** get a MasterLit instance beside them, `<model>.mat.json`, made from
  their main material (base color factor and image by UV, an image packed in a .glb written out as
  `<model>_albedo.png`, metallic, roughness, glow, double-sided): placing the model uses it, and
  editing it changes every placed copy. Importing a .gltf brings its .bin and textures along; one
  whose .bin is missing places as a cube with an error instead of crashing.
  `materials/Energy.material.glsl` is a custom material (scrolling glow bands + fresnel).
- **Assign** by dropping a material or instance on the MeshRenderer's Material slot, or straight onto
  an object in the viewport. Empty = MasterLit defaults.
- **Live editing:** shaders compile for real as you type in the Code panel (debounced). Success
  hot-swaps the shader in the viewport, even in Play; errors mark the right line of the right file
  (includes too, via `#line` file ids) and the last working shader keeps drawing. Editing an include
  recompiles every material using it. Files changed outside the editor hot-reload too.
- **Content Browser:** New Material / New Material Instance; right-click a material > Create Material
  Instance. The tree also shows **engine** (`content/`): files every project can use, addressed as
  `engine:<path>`. `dist` ships it next to the game.
- **Lighting and shadows:** Project Settings > Rendering > Shadows & Lights picks the **Illumination** method. *Cascaded
  Shadow Maps* (default) splits the view into 1–4 slices, each with its own map in one depth atlas.
  Each slice is fitted with a bounding sphere and snapped to whole texels, so shadows don't shimmer as
  the camera moves. Lookups use smooth PCF and cross-fade between cascades. Settings: cascades,
  resolution, distance, split distribution, softness, strength, cascade blend, depth and normal bias
  (in texels, so they hold across cascades). **Far Shadows** (on by default): past the cascades, one
  more tile in the atlas covers *Far Distance* (300 m) around the camera with Static meshes only. It's
  cached: redrawn only when the camera has moved a quarter of that range, the sun has turned (0.25°)
  or a Static mesh moved, appeared or went; other frames clear just the cascades' tiles. The last
  cascade cross-fades into it instead of into no shadow, and it fades out towards 70% of its range.
  Moving objects get no far shadow. *Blob Shadows* renders no shadow maps: each mesh with *Cast
  Shadow* on (moving or Static) is a soft ellipsoid that shades the sunlight on whatever is under it,
  so blobs follow stairs and ledges. They lean a little away from the sun (*Sun Direction*: 0
  straight down, ~0.9 long sunset shadows) and fade as it sets. Meshes wider than *Max Object Size*
  (floors, walls) cast none; the nearest *Max Casters* (up to 32) do. Overlapping blobs don't stack.
  Cheap: no extra pass, a short loop per pixel (a quick 2D test skips far-off blobs). Every
  MeshRenderer has **Cast Shadow** (default on) for all of these. Code: `engine/render/BlobShadows.hpp`,
  `SceneRenderer::gatherBlobs`, `content/shaders/include/blobs.glsl`. *None* turns shadows off. The light is the World
  Settings sun (or the sky's sun/moon); casters are every visible MeshRenderer, culled per cascade.
  Code: `engine/render/Shadows.*` (fitting + depth pass), `content/shaders/shadow.vs/.fs` (depth),
  `content/shaders/include/shadows.glsl` (`shadowFactor()`, used by `shade()` in `lighting.glsl`).
  To add a shadow method: add an `Illumination` value and settings in `engine/render/Lighting.hpp`,
  a case in `SceneRenderer::prepare` for its passes, and its term in `shade()`.
- **Global illumination** ([SwaGI](https://github.com/evan41299/swagi), the `extern/swaggi`
  submodule). Turn it on under Project Settings > Rendering > Global Illumination; it works with any
  shadow method. It gives light that bounces off surfaces, sky light kept out of covered areas, and
  glowing materials lighting what's around them. A grid of probes (L2 spherical harmonics, a clipmap
  that follows the camera) fires rays at the Static meshes. The sun or moon is a light, and rays that
  escape see the sky (the `SkyCapture` cubemap, scaled so open ground matches the plain ambient, so
  World Settings still set the overall level). Moving glowing objects' point lights (below) bounce
  too. With GI on, `shade()` uses the probes' light for diffuse instead of the flat ambient and dims
  sky reflections under cover by the same amount.
  - **Settings:** Quality (Low/Medium/High/Ultra), Intensity, Smoothing, Moving Glow Bounces. Under
    *Advanced* is every SwaGI knob (probe counts and spacing, rays, budget, leak weighting,
    temporal blend...), generated from SwaGI's settings table. Saved in project.json under
    `lighting.gi`.
  - **On the job system:** each frame the main thread takes the probes re-lit during the last frame
    (one texture upload), hands over what changed, and starts the next round as a LOW priority quilt
    job. Inside it, a nested `parallel_for` resolves the probes. The main thread pays about 0.15 ms.
    The update only runs on a worker, so a main thread helping out while it waits for physics never
    gets stuck with it. Results match a single-threaded update bit for bit. Light and sky changes
    re-light every probe at most four times a second. A moving light re-lights only the probes near
    it, and only once the grid has caught up, so probes that have never been lit go first. Probes
    not lit yet (just scrolled in) go to the GPU as invalid, so their lit neighbours fill in instead
    of dark bands at the clipmap's edges. *Smoothing* (0.15 s by default) eases what the GPU gets
    toward newly lit probes, so light that changes in steps (a moving glow re-lights its probes every
    half meter) fades instead of popping: the biggest frame-to-frame probe change drops from 21% to 4%
    in the GI test. A probe that just scrolled in shows at once. The atlas is half floats. Cost before the surface cache
    on 2 cores (Release, Medium, every probe kept dirty): 96 probes × 128 rays a frame, 2.2 ms on
    the workers.
  - **Surface cache** (SwaGI's `gi.surfaceCache`): static geometry and ray directions don't change, so each ray's hit is
    kept and the surfaces they hit are lit once and shared. Lights and sky then re-light without casting a probe ray, and
    the surfaces are lit by the probes too, so light bounces until it dies down. `GIWorker` tells it what changed:
    `invalidateLighting` (sun, sky, moving glow), `invalidateGeometry` (boxes of what moved, all in one pass spread over a
    few updates), `invalidateAll` (terrain). Static geometry is looked at every *Geometry Interval* (0.25 s).
  - **Destruction:** of a broken static thing, the pieces still standing stay in GI one by one
    (`SceneSubsystem::visitStaticParts`), so a break re-traces only around what fell; loose and moving pieces never count.
    Fracture mode's project settings, *In Global Illumination*: nothing broken, what stands (default), or big settled rubble too.
  - **Never waits:** if the last update is still running (a burst of probes after something moved),
    the frame goes on with the light as it is and the next update starts when that one's done, so a
    slow update costs latency, not frame time. Probes per update adapt to keep each one near 12 ms,
    and the atlas pack, smoothing and half-float conversion run on the workers too.
  - **Moving static meshes** (dragging a blockout wall) collects again only the entities that changed
    and re-lights only the probes near where they were and are now (a few cells around), instead of
    every probe; terrain and lights still re-light everything.
  - **Profiler:** "Global Illumination" (main thread: GI Wait, Upload, Gather, Sky), plus counters
    for probes re-lit, update ms on the workers, and threads used.
  - Code: `engine/render/GIWorker.*` (the CPU side, no raylib: tested headless and under
    ThreadSanitizer), `engine/render/GlobalIllumination.*` (scene to inputs, atlas upload, sky),
    `engine/render/ViewBuffers.*` (G-buffer and half-res GI), shaders `include/gi.glsl`,
    `gi_resolve.fs`, `lighting.glsl`. Not done yet: SwaGI's GTAO pass, which the G-buffer now makes
    possible; until then, creases and contact shadows come from the probes' 0.8 m spacing only.
  - **Half resolution:** with the depth prepass on, GI is looked up once per 2x2 pixels.
    1. The prepass writes each pixel's normal and view depth into an RGBA16F G-buffer that shares
       the scene's depth.
    2. `gi_resolve.fs` rebuilds positions from that depth and the camera basis.
    3. It stores the exact irradiance for the surface's geometric normal plus its L1 gradient, in
       three RGBA16F targets written in one pass.
    4. The lit shader blends the 4 nearest samples, weighted by depth and normal, and applies the
       gradient for its bumped normal (luminance only, at most 1.5× either way).
    Edges where no sample matches, and materials outside the prepass, look the probes up per pixel.
    Each probe lookup is 8 probes × up to 14 texel fetches per level, so doing it a quarter as
    often is the big saving: GI cost about 4× less in total today.

    Lessons, so nobody repeats them:
    - Turn off raylib's default alpha blending for data passes; it squared the depth stored in alpha.
    - Store view depth instead of reading the depth buffer, whose precision is up to the driver.
    - L1 alone isn't enough: next to a strong light it goes negative facing away from it (a cyan
      fountain turned the floor beside it red).
  - **The level blend** (`giIrradiance` in `gi.glsl`) is SwaGI's, finest level first, with three
    changes:
    1. Level weights come from the distance to where the probes were centred, not from the window
       edges. The windows jump a cell at a time, so walking up to something used to brighten it in
       one step; now it fades. Across, the fade follows the round distance and eases at both ends, so no straight
       band shows down a wall; up and down it's one cell at most, so the floor and ceiling around you stay in
       the fine level. The biggest step in the GL test is 0.6% (SwaGI's own blend: 6.2%).
    2. A coarse level only hands its doubtful share to a finer level where that one has probes.
       Outside its window, the finer level would just stretch its edge probes, so distant surfaces
       changed whenever the camera moved a cell.
    3. Past the coarsest window it fades to the plain ambient, over the last cell only: the ambient knows no walls.
- **Glowing objects cast light:** moving (not Static) MeshRenderers whose material glows are point
  lights at their centres. The lit shader adds their light directly (GGX, no shadows, the 16 that
  matter most per view), and GI bounces it. Intensity is radiance × π r², and the light fades to 0 at
  the range. Static glowing meshes light through GI instead, as part of its ray scene, so nothing is
  counted twice. Project Settings > Rendering > Shadows & Lights. This also fixed GI flicker: as small
  bright boxes in the ray scene, moving orbs were hit by only a few of a probe's rays and changed
  every time it re-lit. The GI test measures frame-to-frame change away from the glow: 26.6% (99th
  percentile) as boxes, 1.3% as lights.
- **Depth prepass** (Project Settings > Rendering, on by default): every opaque mesh's depth is drawn
  first with `depth.vs`, the same position as `lit.vs` (both `invariant`) pushed a hair farther. The
  lit pass then shades only the surface you see in each pixel. rlgl has no `glDepthFunc(GL_LEQUAL)`,
  hence the push. Materials whose code mentions `alphaClip` or `discard` are left out. The prepass
  writes into the G-buffer (normals and view depth) that half-resolution GI reads.
- **Contact shadows** (Project Settings > Rendering > Contact Shadows; off by default, on in the Demo):
  SwaGI's GTAO, screen-space ambient occlusion from the depth+normal prepass, so it needs Depth
  Prepass. It darkens the indirect light (GI or the plain ambient) and sky reflections in creases and
  where things meet, finer than the probes' 0.8 m spacing. Multi-bounce gives bright surfaces back
  what plain AO over-darkens. SwaGI's `swaggi_gtao.fs` and `swaggi_ao_blur.fs` run unchanged: the
  G-buffer uses their octahedral normal encoding, and `include/gtao_gbuffer.glsl` replaces only their
  depth decode (ours is a float). Radius, Strength and Half Resolution are up front (half by default,
  about a third of the cost); the rest of SwaGI's AO settings are under *Advanced*, generated from
  its settings table. Saved under `lighting.contactShadows`.
- **Planar reflections** (Project Settings > Rendering > Planar Reflections; off by default, on in the
  Demo, whose courtyard tiles are polished): add a **PlanarReflection** component to a flat mesh
  (floor, water, a mirror stood up) and it mirrors the scene on its top side (local +Y, at the top of
  its bounds). Each reflective plane is the scene drawn again from a camera mirrored in it, with an
  oblique near plane so nothing under the surface shows. Meshes on one plane share a reflection.
  - **Around the player, cheaper far away:** only the nearest *Max Planes* get one. Within
    *Full-Res Distance* a plane renders at *Resolution* (of the view); each doubling of distance halves
    it, down to a quarter. Past *Max Distance* there's none: surfaces fade back to the sky reflection
    every material already has. Within a plane the image also blurs with distance from you (a
    higher mip; *Distance Blur*) and with the material's roughness, so mirrors want a low one.
  - **Quality** presets: Low (one quarter-res reflection, no shadows in it), Medium, High, Ultra (four,
    full res out to 30 m); moving a slider makes it Custom. Saved under `lighting.reflections`.
  - **Cost:** about one more scene draw per reflection at its size. Courtyard at 960x540 on the CPU
    renderer: 85 ms without, 99 Low, 103 Medium, 122 High, 135 Ultra. A GPU does the same in a
    fraction of that. Off in `--safe`.
  - In split screen each view gets its own. A player's own "Others only" body shows in their mirrors.
  - The reflected scene is drawn without shadows (cascades or blobs): cheaper, and hard to spot.
- **Frustum culling:** meshes whose world bounding box is outside the view aren't prepassed or drawn.
  They still cast shadows (cascades cull separately). The profiler counts them under "Culled meshes".
- **What GI reads:**
  - **GI colours:** each material has a bounce colour and glow, shown under *Global Illumination* in
    the Material panel. They're worked out from the parameters: base colour (mixed with second colour
    by its variation), emissive colour × strength, and less for an emissive mask. An instance can tick
    *Custom GI colours* to set its own. Code: `MaterialLibrary::giSurface()`, `material::deriveGI()`.
  - **Static meshes:** tick *Static* on a MeshRenderer for anything that never moves. Saved with the
    scene. `collectStaticGeometry()` returns their world-space triangles (winding kept outward, even
    when mirrored) with tinted GI colours. `staticGeometryHash()` changes only when a static mesh
    moves, retints, changes material or stops being static, so the ray scene is rebuilt only when needed.
  - **Sky cubemap:** `SkyCapture` renders the sky into six 32×32 HDR faces, without the sun disk or
    moon (GI adds those as lights). `stale()` says when to capture again: the sun moved ~0.5°, or the
    clouds, moon phase or sky toggle changed. `radiance(dir)` is safe to call from worker threads.
  Every material picks it up, since they're all lit by `shade()`.
- **Post processing:** the scene renders into a 16-bit float target at the project's render
  resolution and goes through **bloom** (dual-filter blur on a half-res mip chain) → **tonemapping**
  (ACES, AgX, Reinhard or clamp, plus color filter, saturation, contrast) → your **effect chain** →
  the upscale to the window. Effects are `*.post.glsl` files: define `vec3 post(vec2 uv)`, read the
  image with `source(uv)`; uniforms are parameters with the same annotations as materials, edited in
  Project Settings > Rendering > Post Processing (add, reorder, toggle, open the code). They live-compile in the
  code editor and hot-reload. A `// @stage(output)` line runs an effect after the upscale, at window
  resolution (the CRT's scanlines and mask need real screen pixels). Built in: `Retro` (bits per
  channel or a palette image, with 4x4 Bayer dithering) and `CRT` (curvature, scanlines on the
  render's rows, aperture grille, color fringe, vignette), plus three that read the depth + normal
  prepass: `Outline` (ink silhouettes and creases; the second difference of inverse depth is zero on
  any flat surface, so grazing floors don't outline), `HeightFog` (exponential height fog, integrated
  exactly along each ray) and `ScanPulse` (a scanner ring sweeping out over the world). Effects get
  `sceneDepth(uv)` (metres; 0 = sky), `sceneNormal(uv)`, `viewRay(uv)` and `sceneWorldPos(uv)`.
  **Screen-space reflections** (Project Settings > Post Processing, off by default): smooth surfaces
  reflect what's on screen. The prepass keeps each material's roughness and metal (its `roughness` /
  `metallic` parameters) in the G-buffer; each smooth pixel marches its reflected ray through the
  depth (denser near the surface, a jittered start, five steps to refine the hit) at half resolution,
  weighted by Fresnel, smoothness and how near the screen's edge the hit is, then mixed in at full
  resolution. **Light shafts** (god rays): the bright sky around the sun (nothing drawn, or past a
  sky distance) is gathered toward the sun in two radial passes at half resolution and added where
  the sun shows. Both run on the HDR image before depth of field and bloom, in one composite pass.
  **Soft particles**: the particle materials fade out within *Soft Fade* metres of what's behind
  them (`softParticle(worldPos, distance)` in lighting.glsl reads the prepass depth), so cards don't
  cut hard lines into the ground.
  **Post Process component** (Unreal's Post Process Volume): put it on an entity to change this
  level's look over Project Settings: tick Exposure, Tonemapping, Bloom, Screen-Space Reflections,
  Light Shafts or Effects to replace the project's. *Unbound* applies everywhere; otherwise only
  while the camera is inside its box (a 1 m cube scaled by the entity, drawn purple in the
  viewport). Where several apply, the highest **priority** wins.
  **Depth of field** comes from the camera (below) and runs on the HDR image before bloom: a
  prefilter to half resolution carrying each pixel's signed circle of confusion, one gather pass (a
  golden-angle spiral of ~48 taps whatever the radius, each tap counting only where its own blur
  reaches: in-focus things stay sharp, near ones bleed over what's behind), and a full-res composite.
  Three passes, the expensive one at a quarter of the pixels. Content Browser > New Post Effect starts
  one. Presets set resolution and chain together: *Clean*, *Retro* (240 lines, pixelated, 15-bit
  color) and *Retro CRT*. Post processing off = materials tonemap themselves and nothing else runs.
  Code: `engine/render/RenderPipeline.*` (one view's frame), `PostChain.*` (targets and passes),
  `content/shaders/post.fs` (the effect template), `content/post/`.
- **Levels of detail** (Project Settings > Rendering > Meshes; on by default):
  author one mesh. The first time a model is drawn, meshoptimizer makes simplified copies (about 1/2,
  1/4 and 1/8 of the triangles, keeping UV seams and normals), cached in `.engine/cache/lod` and only
  rebuilt when the file changes. Each view picks the coarsest level whose shape is off by less than
  *Pixel Error* pixels at that distance (with some hysteresis), and a switch dissolves over *Cross-fade*
  seconds with a screen-door dither (both levels draw, each keeping half the pixels; no sorting or
  transparency). Shadows and planar reflections use a level coarser than the view, the cached far
  shadow map the coarsest, and GI traces LOD1. Per model, a `<model>.lod.json` beside it overrides:
  `{"enabled": false}`, `"levels"` (3), `"reduction"` (0.5 per level), `"error"` (0.01 of the size),
  `"minTriangles"` (256). Skinned meshes are left alone. Stats shows the meshes at each level. Code:
  `engine/render/LodBuild.*` (the builder, no GL), `Lods.*` (chains and the cache), `LodSelect.hpp`,
  `SceneRenderer::selectLods`, `content/shaders/include/lod.glsl`.
- **Instancing** (same section; on by default): automatic, every frame. Draws with the same mesh
  (after LOD selection) and the same material are grouped and drawn with one call per group, in the
  view, the depth prepass and every shadow map, with each mesh's transform, tint and LOD fade per
  instance. Nothing to set up and nothing per material: every material, the prepass and the shadow
  shader get an `INSTANCED` variant (compiled the first time it's needed; see
  `content/shaders/include/instancing.glsl`). A material whose code can't build that way just draws
  one mesh at a time. Planar reflectors draw alone; groups under *Minimum Group* (2) too. The
  instances go to the GPU in one buffer upload per view (and one for all shadow maps), reused every
  frame. Stats shows the instanced calls. Code: `engine/render/Instancing.*`,
  `SceneRenderer::buildBatches`, `ShadowRenderer::gather`.
- **One source, every backend:** engine shaders are GLSL 4.50 (`#version 450`; materials have no
  version line and are written the same way). `engine/render/ShaderBuild` turns them into GLSL 3.30
  for desktop GL, GLSL ES 3.00 for WebGL2 (`#version 300 es` + precision, uniform initializers
  stripped), or Vulkan GLSL for SPIR-V: the GL dialects take `binding =` out of layouts and the
  backend binds blocks and samplers after linking. Every engine shader and material is compiled to
  SPIR-V by glslang in the tests (`tests/spirv_test.cpp`, relaxed Vulkan rules: a material's loose
  uniforms become one uniform block), the path the Vulkan / WebGPU backend will use. Per-view data
  every lit shader shares (camera, sun, ambient, fog, shadows, point lights, blobs) is one std140
  uniform block, `content/shaders/include/frame.glsl` (mirrored by `engine/render/FrameBlock.hpp`),
  uploaded once per view instead of to each program. Things desktop GL accepts but WebGL2 doesn't
  (like `float x = 1;`) are flagged as warnings while you type.

## Editor

The window has its own title bar (drag to move, double-click to maximize, edges to resize, and
minimize/maximize/close buttons). If your desktop won't let it move (some native Wayland sessions),
turn it off under **View > Custom Title Bar** to get the normal OS frame back.

**Keyboard shortcuts** (Edit > Keyboard Shortcuts, or the command palette): every editor command with
its keys, by category (Play, File, Edit, Viewport, View Modes, Modes), searchable by name or key. Click a
shortcut and press the new keys (Esc cancels, right-click clears); each command has a primary and a
secondary. Keys another command already uses show the clash (Esc to stop in Play and to select none
aren't one: they never apply at once), Reset puts one back and Reset All all of them. The menus and the
command palette show the keys as bound. What you change is kept for you, not the project
(`~/.config/engine-editor/keymap.json`, only what differs from the defaults, so new defaults still reach
you), and plugins add their own commands with `editor::keymap::add` (`editor/src/Keymap.hpp`). The keys
inside a mode (Modeling's Blender keys, the Sequencer, the pixel editor, the code editor) are still their
own.

| Menu | What's there |
|---|---|
| File | Save (Ctrl+S), Reload From Disk, New Demo Scene, Quit (Ctrl+Q, asks about unsaved changes) |
| Edit | Undo/Redo (Ctrl+Z / Ctrl+Y or Ctrl+Shift+Z), Cut/Copy/Paste (system clipboard), Duplicate (Ctrl+D), Delete, Rename (F2), Group (Ctrl+G), Drop to Surface (End), Select All (Ctrl+A), Select None (Esc), Focus (F), Command Palette (Ctrl+Shift+A), Open Asset (Ctrl+P), Fullscreen (F11 / Ctrl+F), Keyboard Shortcuts |
| View | Game camera in Play, gizmo world/local, snap, custom title bar |
| Window | Show/hide each panel; Reset Layout |
| Layout | Save Layout As..., switch between saved layouts, delete them, Reset to Default |

The tool strip under the menu has the Mode menu, Move/Rotate/Scale gizmos (W/E; Scale by its button), Local/World, Snap with its step,
Play/Stop (F5), Pause (F6), Step one physics tick (F7), and Game camera.

| Input | Action |
|---|---|
| LMB | Select (viewport). **Ctrl+click** adds or removes, **Shift+click** adds |
| LMB drag on the viewport | Box select: everything whose middle is inside (Shift/Ctrl add to the selection) |
| **Alt+drag the gizmo** | Duplicate and move the copies (the originals stay) |
| End | Drop the selection onto the surface under it |
| Ctrl+G | Group: attach the selection under a new empty entity at its centre |
| F2 / double-click in the Hierarchy | Rename in place (Enter keeps it, Esc cancels) |
| Ctrl+P | Open Asset: search the project's assets, Enter opens it in its editor (Unreal's) |
| Ctrl+Shift+A | Command palette (below; Rider's Find Action) |
| F11 / Ctrl+F | Fullscreen: the viewport fills the screen (window borderless fullscreen, panels hidden, their layout kept); again to come back |
| F | Focus the selection, from the viewport or the Hierarchy (Modeling keeps F for Fill in its view) |
| RMB + WASD/QE | Fly (Shift faster, wheel = speed) |
| Alt+LMB, MMB, wheel | Orbit, pan, zoom |
| Ctrl while dragging a gizmo | Flip snapping |
| Drag a number field | Change it (Shift 10x faster, Alt 100x finer); sliders keep to their range |
| Click a number field (no drag), or double-click | Type a value. **Enter** applies it and keeps the field selected for typing again; Tab moves to the next field, Esc cancels |

**Selecting several things.** In the Hierarchy, Ctrl+click adds or removes and Shift+click selects
the rows between; in the viewport, Ctrl/Shift+click or drag a box. The last one picked is the
*primary*: the gizmo sits on it and moves everything selected with it (rotating and scaling about
it), and the Inspector shows its values. Edits in the Inspector go to every selected entity (only
what you changed: dragging Position's Y sets everyone's Y and leaves their X and Z); fields where
they differ show "--"; components they don't all have are hidden. Copy, paste, duplicate, delete,
drag-to-attach in the Hierarchy and Add Component work on the whole selection.

**Properties.** Right-click any Inspector property for **Reset to Default**, **Copy** and **Paste**
(a value copied from one entity pastes onto others of the same kind). A mark in the left margin
shows values that aren't the default; click it to reset. Works for C++ components too.

**Editor modes (Unreal's).** The toolbar's Mode menu, or **Shift+number**, switches what the viewport's
tools and keys do: **Shift+1 Selection** (the usual editor: pick, gizmo W/E/R move/rotate/scale, **G** shows / hides the gizmos, Delete..., plus
Blender-style **M** move), **Shift+2
Landscape** (from the Terrain plugin: brings the Terrain window forward), **Shift+4 Paint** (the Pixel
Editor), **Shift+5 Modeling** (meshes in
the level with Blender's keys, below), **Shift+6 Fracture** (from the Destruction plugin: break a mesh into
pieces, below). Each mode decides whether the editor's picking, gizmo and
viewport keys stay on, and adds its own keys, mouse tools, 3D drawing and a hint line along the
viewport's bottom; Ctrl+Z goes to the mode first (a mode with its own undo). Play switches to Selection
and Stop comes back. A plugin adds a mode with `editor::extensions::addMode({"Name", slot, tip, make})`,
an `editor::EditorMode` (`editor/src/EditorMode.hpp`); a Project Settings page with
`editor::extensions::addProjectSettingsPage` (its settings live in `ProjectSettings::plugins["<Plugin>"]`, JSON text,
handed to its scene subsystem's `configure()` at Play).

**Modeling mode (Shift+5): Blender's keys.**

- **Object**: click / drag a box to select, **G/R/S** move/rotate/scale, **Shift+A** add a mesh (cube,
  plane, cylinder, cone, sphere: a new entity with its own `meshes/<Name>.obj` and a collider),
  **Shift+D** duplicate, **X** delete, **A** / **Alt+A** all / none, **Numpad .** frame it, **Tab** edit it.
- **Edit Mesh** (Tab): **1/2/3** vertex / edge / face, click (Shift toggles) or drag a box (Shift adds, Ctrl
  takes away), **A**, **Alt+A**, **Ctrl+I** invert, **Ctrl+L** linked, **G/R/S**, **E** extrude (faces move
  along their normal), **I** inset, **Ctrl+R** loop cut (point at an edge, click), **F** fill (2 vertices:
  an edge; more: a face), **M** merge at the middle, **X** delete, **Shift+D** duplicate, **Shift+A** add a
  shape into this mesh, **Shift+N** recalculate normals, **Alt+N** flip, **Alt+Z** x-ray, **Numpad .**,
  **P** separate (*Selection*: the selected faces, or *By Loose Parts*: every piece no edge joins) into
  new entities (copies of this one: same place, material and components, each with its own mesh),
  **Ctrl+Z / Ctrl+Shift+Z** the mesh's own undo, **Tab** done.
- **Views** (both): numpad **1** front, **3** right, **7** top (**Ctrl**: back, left, bottom), **9** the
  other side, **5** isometric (35.26 degrees down at a corner; again: the next corner, Ctrl: from below),
  **2/8**, **4/6** orbit 15 degrees. The top-row **5, 7, 9** work too, and **1, 3** outside edit mode.
- **Esc** (when nothing is being moved or cut) goes back to Selection mode; while editing a mesh it
  cancels the whole edit first (the mesh as it was before Tab; a copy Tab made is dropped and the entity
  is back on its original). Modeling shows selected meshes as an orange wireframe instead of boxes.
- **While moving** (G/R/S/E/I, and M in Selection mode): **X/Y/Z** lock an axis, Blender's way round:
  **Z is up** (the engine's Y) and Y is the engine's Z (again: free; **Shift+Z** everything but up), type
  a number (metres, degrees, a factor; `-` flips it), **Ctrl** snaps (the toolbar's steps), **Enter** or
  click confirms, **Esc** or right-click cancels.
- A strip in the viewport has the same choices as buttons, and the bottom line says what the keys do.
- **Edits never change a shared mesh.** The first Tab on an entity makes it its own copy
  (`meshes/<entity>.obj`, `# source:` naming the original); the original and everything else using it
  stay as they were. Editing it again edits the same copy. **Shift+P** pushes the edit back: into the
  original file when it's a project `.obj` (every entity using it changes; the spent copy is deleted),
  or, for a built-in or imported model that can't be written, every entity in the level using the
  original switches to this mesh. Copies that nothing uses any more (not this level, another scene or a prefab) are
  deleted after a push or an Esc, so edit-and-push cycles don't pile up files. (A level undo past a push
  can point at a deleted copy: the entity then shows the fallback cube.)
- Meshes are `.obj`: triangles for drawing and other tools, plus `#ngon` lines keeping the real polygons.
  Each change is saved; Hull colliders follow the new shape.

**Pixel Editor (Paint mode, Shift+4, or Window > Pixel Editor).** Pixel art with alpha, for sprites
and textures.

- **Picture menu** (like Blender's image menu): **New** (Ctrl+N: name, width and height from 8 to 1024,
  transparent / white / color background), **Open** (Ctrl+O: any picture in the project), recent
  pictures, **Save** (Ctrl+S, to `textures/<name>.png`), **Save As**. **Resize** scales the pixels (stays
  sharp) or crops / extends the canvas; **Flip** mirrors it.
- **Sharp pixels** (on for new pictures): the engine draws it with point filtering, no blur or mipmaps:
  a `<file>.png.texture.json` sidecar with `{"filter": "point"}` (works for any picture).
- **Tools**: **B** pencil, **E** eraser, **G** fill, **I** color picker (or Alt+click), **L** line, **U**
  rectangle (Shift or Filled: solid). Left button paints the primary color, right the secondary
  (transparent to start, so right-click erases). Shift+click draws a line from the last point. **[ ]**
  brush size, **M** mirror (left-right symmetry), **X** swap colors, **Ctrl+Z / Ctrl+Y**.
- **Color**: primary and secondary swatches (click for a picker with alpha), hex and alpha fields, a
  32-color palette and recent colors.
- **View**: wheel zooms at the mouse, middle-drag (or Space+drag) pans, **F** fits, **Ctrl+G** grid.
- **Flipbooks**: the strip under the canvas shows every frame (click one). **N** new frame, **D** duplicate,
  **,** / **.** previous / next, **<** **>** reorder, **P** play at the FPS, **O** onion skin (the frame
  before in red and after in green, faint, under this one). Several frames save as one sprite sheet (a
  row up to 8 frames, then a grid) with its columns, rows, frame count and FPS in the sidecar, so it
  opens as frames again; **Split** cuts any sheet into frames. Resize applies to every frame. The
  Sprite material (and `include/flipbook.glsl`) takes a **Frame Count**, so a grid's leftover cells don't play.
- Each finished stroke shows on the texture in the level right away (the file changes on Save).
  **Sprite** makes `materials/<name>.mat.json` (the Sprite material with this picture, masked) and puts
  a sprite using it in the level.

**Lights.** A **Light** component is a point or **spot** light: color, intensity (brightness 1 m
away), range, size and flicker (fire, candles); a spot shines along the entity's forward (-Z) with an
inner cone (full brightness) fading out to its outer cone. The lit shader uses the 16 lights that matter
most to each view (glowing moving meshes count too) and global illumination bounces them (spots as
spots). **Light functions** (Unreal's): *Pulse*, *Strobe* and *Siren* (a beam turning round the
entity's up) change the light over time; *Blinds*, *Leaves* (dappled shade, drifting) and *Caustics*
(light through water) pattern what it lights, projected from the light (a spot's cross-section, or
straight down for a point light), with a size, a speed and an intensity (0 none .. 1 the full
pattern or the full pulse / strobe). The viewport shows a bulb in the light's
color, its range or cone. The quick menu's **Lights** section places presets: Warm, Cool, Bright,
Candle, Torch (with a small flame), Neon, Spot and Siren (`editor.placeLight("Leafy")` too); spots
come in facing down.

**Cameras.** A **Camera** can be **physical** (Unreal's Cine Camera): a sensor (Full Frame, Super 35,
APS-C, Micro Four Thirds, Super 16, IMAX, Medium Format, Phone or your own mm) and a focal length set
the view; the sensor fills the screen, cropping its long side to the view's shape. **Depth of field**
uses the thin-lens circle of confusion from the focal length, aperture (f-stop) and focus distance
(or **autofocus** on the middle of the view), capped at a max blur; a plain camera's fov works as its
lens. The Inspector shows the field of view and the hyperfocal distance. **Pilot** (Ctrl+Shift+P on
a selected camera) looks through it in the viewport, lens and depth of field included, and flying
moves it (one undo step when you stop). Maths: `engine/scene/CameraLens.hpp`.

**Sequencer** (Window > Sequencer; Unreal's Level Sequences). A sequence
(`assets/sequences/<name>.sequence.json`; Content Browser > New Sequence) holds keyframed tracks
that animate **any component property** by its scene-file name: `Light.intensity`, `Light.color`,
`Transform.position` / `rotation` / `scale`, `Camera.depthOfField.focusDistance`, `PostProcess`
settings, a script's args... Track kinds follow the property (numbers, whole numbers, on/off,
vectors, colors, rotations, which slerp). Keys are **smooth** (auto tangents that never overshoot),
**linear** or **constant** (held); right-click a key, or edit it exactly in the strip above the
timeline. A **Camera Cuts** row switches cameras.
- **Rows** go entity > component > property, each entity and component folding open and shut (as in
  Unreal); folded rows sum up their keys (click one to jump there).
- Clicking a row selects its entity (its Inspector tab comes to the front); the entity selected in the
  level has its row highlighted. **Delete** removes the selected key, or with no key picked the selected
  track (never the entity). Right-click a track: all its keys Smooth / Linear / Constant, or delete it.
- **Interpolation**: Smooth (an auto-tangent cubic, like Unreal's auto curves: eases through keys),
  Linear (constant speed) or Constant (hold, then jump). The toolbar's choice is a new track's first
  key (remembered); later keys take their neighbour's; right-click a key to change one.
- **Editing:** select something and **+ Track > Add** it (its row, with Transform's position, rotation
  and scale keyed at the playhead; the **+** on an entity or component row animates more of it), or **Auto-key** (with it on, changing the selection
  or anything animated, in the Inspector or with the gizmo, keys it at the playhead; a new track
  also gets a key at 0 with what it was). Double-click a row to add a key, drag keys (they snap to
  the frame grid; Shift doesn't), Delete removes one, the row's *Key* button keys what it is now.
  Space plays, Home / End / arrows move the playhead, Ctrl+S saves, Ctrl+B browses to the file.
- **Preview:** the level shows the sequence while the panel is open, and looking through the camera
  cut track's camera (*Camera cuts*, by piloting it). Undo steps and saving see the level without the
  preview, and closing the panel (or Play) puts the level's own values back.
- **In the game:** a **SequencePlayer** component plays one (Play on start, Loop, Speed, Camera cuts:
  while it plays, its cut camera is the view). Scripts: `me.playSequence("Intro")` (from the start;
  `""` = the one it has), `me.stopSequence()`, `me.resumeSequence()`, `me.sequenceTime` (read / set),
  `me.sequencePlaying`, `me.sequenceLength`, `me.sequenceSpeed`, and `when me.sequenceEnd`.
- **Bindings** point at entities by id, or by names down from the player (`Arm/Hand`), which is what
  makes one sequence reusable on any copy of a prefab: the format baked animations will use. Clip
  sections (another animation played on an entity for a stretch) are in the format with a hook for
  skeletal clips to plug into.

**Ctrl+Tab** cycles the tabs of the focused window's dock area (Ctrl+Shift+Tab backwards).

**Ctrl+M** (any mode): a searchable list of materials (arrows, Enter) for the selected meshes.

**Quick menu (hold Space over the viewport).** A radial menu for blocking out and building levels
fast. It opens where the mouse is. Move toward a section (Shapes, Prefabs, World, Lights, VFX),
keep going toward an item, and let go of Space. Arrow keys and 1-9 pick too, and Esc closes it. It
reopens on the last choice, and **a quick tap of Space does the last one again**. Let go of Space
without moving (a laptop trackpad is usually off while a key is held) and it **stays open**: point, then
click (or Space / Enter) to choose; right click or Esc closes it.

Shapes, prefabs and effects then follow the mouse, sitting on whatever is under it (meshes, terrain, the
ground), until you place them:

- **Click** or Enter places one; **Shift+click** places it and keeps placing more.
- **Right click** or Esc cancels.
- **Wheel** turns it (by the snap angle), **Shift+wheel** sizes it, **Alt+wheel** raises it.
- **N** lines it up with the surface. Snapping follows the toolbar (Ctrl inverts).

Blockout shapes (cube, wall, floor, ramp, stairs, cylinder, pillar, sphere, cone) come with
`engine:materials/Blockout.mat.json`, a world-space 1 m checker. They are static, with a collider that
fits: ramps and stairs use a **Hull** collider (the convex hull of the mesh), so you can walk up them.

**With a controller** (editor only; a shipped game has none of this): left stick flies, right stick
looks, LB / RB go down / up, L3 turns fast on and off and the D-pad's up/down sets the fly speed (Build mode).
**LT** opens the quick menu in the middle of the view: push the left stick half way toward a section and
all the way toward an item (the D-pad steps too), then A or RT chooses; B or LT closes it. **RT** on its
own does the last quick menu choice again. **Select first:** **A** picks (selects) the part under the
crosshair, held the whole thing it's part of; **A** on what's picked moves it: it follows the crosshair
over the level, A puts it down (one undo step), B puts it back, LB / RB or D-pad left/right turn it,
D-pad up/down size it and Y lines it up with the surface. A on nothing, or a tap of B, lets go. **X**
duplicates the pick (or what's aimed at) and puts the copy right beside it, along the level axis
nearest the view's right, picked: X X X lays a row of walls. **B held** (a ring fills round the
crosshair) deletes the pick (or what's aimed at). While moving, **A held** lifts it off the surface and
leaves it there: it keeps its distance and its offset from your aim and follows it through the air (no
snap) with A let go, until a tap of A puts it down right there (hold A again: back onto the surface).
A tap of A puts it down on the surface as before (on release).
Placing from the menu works the same as moving, plus
X to put one down and keep placing. **D-pad left / right** undo / redo, as in co-op editing (the
editor's undo: Ctrl+Z's). **Back** flies to the pick (or what's aimed at) and looks at it. Moving the
mouse hands aiming back to the cursor. **Start** plays (and stops). In Play, **Share** switches to editing
while playing: the pads drive the editor (the game gets none), the view is the editor camera and Start
stops; Share again goes back to the game. Pads whose Share can't be read (XInput has none) use **Back +
Start** together instead.

**Controller edit modes** (`editor/src/PadModes.cpp`, solo and each co-op player alike): **R3** opens the
mode wheel, the right stick points at a mode, A (or R3) picks it, B closes it. A chip at the top of the
view names the mode and its buttons. Every mode keeps the home row: sticks fly / look, LB / RB down / up,
D-pad left / right undo / redo, L3 fast, R3 the wheel, Start play, Back frame the pick; the pick carries
across modes, and a tap of B goes back to Build.

| Mode | Buttons |
|---|---|
| **Build** | the above: A pick / move, X duplicate, hold B delete, LT place menu, RT again |
| **Precise** | A picks (then cycles the step: 1 cm, 10 cm, 25 cm, 50 cm, 1 m); the **left stick nudges** the pick a step at a time along the level axis nearest your view (held: repeats; RT held: fly instead), D-pad up / down raise / lower it, LT / RT taps turn it by 15°, Y switches the stick to scaling, X copies it a step over (X X X: an array), hold B deletes. One undo step per nudge gesture |
| **Paint** | A paints the aimed part with the current material and tint (held: sweep over several), Y takes both off what's aimed at, X cycles the tint, LT / RT the material (the project's), D-pad up / down the whole thing / the part, hold B resets to the default look |
| **Light** | A selects a light or places one where you aim; RT / LT held brighter / dimmer (nothing picked: the time of day), X cycles warm / neutral / cool, D-pad up / down its range, hold B deletes it |
| **Terrain**, **Shape** | to come (in the wheel already) |

**Co-op editing (F8, or `coop` in the console).** The editor goes full window and every connected
controller gets its own split-screen view, colored frame, cursor (the middle of their view), quick menu
and placement, so a group can build a level together like playing a game. Going in saves a copy of the
level to `<project>/Backups/<Level>_<date>_<time>.scene.json` (the newest 30 are kept; `backup` in the
console makes one any time).

| Button | Does |
|---|---|
| Left stick / right stick | fly / look (stick held all the way: faster) |
| LB / RB | down / up (turn what you're placing, smoothly while held) |
| LT | your quick menu (its first section, **Co-op**: Simulate / Stop, Play, Restart, Leave) |
| A | tap: pick (select) the part under your cursor, a box in your colour; hold: the whole thing it's part of (its topmost parent). A on your pick moves it: A / RT put it down, X puts a copy down and keeps going, B puts it back. A on nothing (or a tap of B) lets go |
| X | duplicate your pick (or what you aim at): the copy goes right beside it, picked (X X X: a row) |
| A held (moving) | lift it off the surface: it stays up, keeps its distance and follows your aim through the air (no snap); a tap puts it down there, A held again back onto the surface |
| Y | the **tweak card** of what you're pointing at or holding: its components and settings, a Script's `arg`s (with their `@range`), the MeshRenderer's material (pick from the project's) and that material's parameters (a bare material gets the entity's own instance, `materials/<Name>.mat.json`, on the first change; saved when the card closes; instance edits change everything using that instance and aren't in undo), **Add component** and Delete. D-pad up / down pick, stick (faster the longer it's held) or D-pad left / right change, A flips toggles, opens a dropdown for choices (enum names, materials, a call's functions: up / down, A picks, B backs out; left / right still steps through them), opens a component; B or Y closes it |
| RT | again: your last placement |
| (quick menu) Snap | controller placement snaps to the grid, the snap angle and size: on by default, toggled in the quick menu (co-op section, or Controller when opened with a pad) |
| B (held) | delete your pick, or the part under your cursor (a ring fills first; your undo brings it back) |
| D-pad left / right | **undo / redo, yours only** |
| D-pad up / down | render mode in your view (lit, unlit, wireframe, lighting, collision, normals) / clean view (no grid, helpers, boxes) |
| R3 | the mode wheel (controller edit modes, above): your own mode |
| L3 | fast flying on / off |
| Back | a tap flies to your pick (or what you aim at); held, ping where you're looking: everyone sees a marker in your color (at the screen edge if it's off screen) |
| Start | Play, just you: if nobody's playing the level starts fresh with you in it (where you were looking from); if someone is, you join their running game. Your view becomes your character's (with its HUD) while the others keep editing the live world, and what they change sticks. Share (Back + Start) brings you back to editing; when the last player leaves, the run ends and the next Play starts fresh |

Everyone has their own undo: each step holds only the entities it touched, so undoing yours never takes
back a friend's work. What someone is holding (grabbed or open in their card) is theirs until they let
go: it's outlined in their color and nobody else can grab it, edit it or undo over it. Each player shows in the others' views as a box in their color with a line the way they're looking. **Simulate** runs
the level with nobody in it (scripts, physics, AI) while you keep building, and what you change while it
runs stays when it stops (as you left it, not where physics rolled it afterwards) and can still be
undone. **Restart** starts the same way again. Controllers plugged in or out join and leave on the fly.

**The console** (the ` key, in the editor and the shipped game's dev builds): `help` lists commands.
Editor: `play`, `simulate`, `stop`, `restart`, `pause`, `step`, `coop [0/1]`, `timescale <x>`, `save`,
`open <scene>`. Game: `restart`, `timescale`, `stat.fps 1`, `quit`. Anything that isn't a command runs
as a line of Swag: `editor.setGrid(0.25)`, `editor.place("builtin:cube")`, `print(world.playerCount)`.
Up / Down for history, Tab completes. C++ adds commands and settings with `eng::console().add(...)` /
`.var(...)`; the editor also has `editor.simulate()`, `editor.play()`, `editor.stop()`,
`editor.restart()`, `editor.coop(on)` for quick menu items.

**Pivots:** `pivot.center`, `pivot.bottom`, `pivot.top`, `pivot.reset` and `pivot.set x y z` (the
model's own space) put the selected meshes' origin there without moving them (children stay too);
`editor.pivot("bottom")` from a quick menu item. Saved as the MeshRenderer's `pivot`, so it works for
built-in shapes and imported models alike; colliders are centred on the origin, so `pivot.center`
lines a box collider up with an off-centre mesh.

**Controllers that don't respond.** The engine loads SDL's community controller layouts
(`content/input/gamecontrollerdb.txt`) at startup, so pads newer than GLFW's own list read their
buttons. One that still has no layout says so in the Log with its GUID. Project Settings > Players >
**Log controller input** (on in the editor for now) logs every button and every stick or trigger past
half way: `INPUT: gamepad 1 A down`.

**Project Settings > Editor > Quick Menu** sets the sections (name, color, hidden, and a prefab folder
whose prefabs appear automatically) and their items. Every item runs a little Swag in the editor with
`world` and an `editor` device. Pickers write it for shapes and prefabs; you type it for actions:

```swag
editor.place("builtin:wedge")                      // place by pointing
editor.placeScaled("builtin:cube", 4, 3, 0.25)     // ...at a size
editor.place("prefabs/Tree")                       // a prefab (or a model)
editor.placeVfx("Fire")                            // a built-in particle effect, or a prefab with emitters
world.timeOfDay = 19.3                             // world settings: timeOfDay, clouds, fog
foreach e in editor.selection                      // several lines are fine
    e.turn(math.rand(0, 360))
editor.snap = not editor.snap                      // also editor.grid, dropSelection(), frameSelection(),
                                                   // selected, select(e), addToSelection(e), selectNone()
```

Each item has a Test button. Errors show under it as you type. Each run is one undo step (placing
records its step when you click). The defaults are left out of project.json, so they can improve in
later versions.

**Command palette (Ctrl+Shift+A, or Edit > Command Palette).** One search box for every editor action
(with its shortcut), every entity in the scene (select and frame it), every asset (open it in its editor:
scenes, prefabs, materials, sequences, particle systems, plugins' assets, scripts and shaders; models in the
Rig Editor; pictures and sounds shown in the Content Browser) and every Project Settings page. **Ctrl+P**
opens it narrowed to assets (Unreal's Open Asset). Type a
few letters in order ("dts" finds Drop to Surface), Up/Down, Enter. A prefix narrows it: `>`
actions, `@` entities, `/` assets, `#` settings.

**Content Browser.** Click a file to select it: F2 renames, Delete deletes (to the project's trash),
Enter opens.

**Play** focuses the viewport and hides the mouse for the game; **Esc stops Play**. Ctrl+S during
Play saves the level as it was before Play (and keeps playing). **Shift+F1 frees the mouse to edit
live**: click objects to select them (a yellow box that turns with the object, with fainter boxes
around what's attached under it), move them with the gizmo (W/E/R) or M, change anything in the inspector. The game keeps
running but doesn't get input until you press Shift+F1 again or "Back to game".
Turn capturing off under View > Capture Mouse in Play.

**View Mode and Show (top-left of the viewport).** Like Unreal's. **View Mode** shows one part of
the picture instead of the finished image: Lit (normal), Unlit, Wireframe; *Lighting*: Lighting
Only (all the light on plain grey), Global Illumination (bounced and sky light only), Reflections,
Shadows (white where the sun reaches, black in shadow), Ambient Occlusion; *Buffers*: Base Color,
Roughness, Metallic, Emissive, World Normals, Depth; *Optimization*: LOD Coloration (white LOD0, red
1, green 2, blue 3, yellow 4+) and Instancing (green = drawn instanced). Alt+4 Lit, Alt+3 Unlit,
Alt+2 Wireframe, Alt+6 Lighting Only, as in Unreal; the palette (Ctrl+Shift+A) lists them all. Debug
modes skip post processing, so they show raw values. **Show** turns things off in this viewport
only (never in the level or Project Settings): static and movable meshes, sky, fog, shadows, GI,
contact shadows, planar reflections, post processing; and the editor's own drawing: grid, helpers,
camera arms, selection, **Collision** (colliders as physics builds them: green moving, blue static,
yellow triggers) and **Bounds**. The buttons light up when you're not seeing the normal image.
Both are remembered per user. Code: `engine/render/ViewMode.hpp`, `content/shaders/include/debugview.glsl`.

**Console (Window > Console).** Two tabs: **Scripts** (prints, warnings and errors from scripts;
click one with a file and line to open the script there) and **Log** (everything the engine logs,
with Open Log File). When something goes wrong, the menu bar shows **"N script errors"** (red) and
**"N log errors"** (yellow, new since you last looked at the Log tab): click either to open the
Console on that tab, scrolled to the first error.

**Keeping edits made during Play.** Stop always puts the level back as it was before Play. If you
edited things by hand while playing (Inspector properties, the gizmo, End, renames), a prompt lists
them and asks whether to keep them: **Enter** gives the project's default (Keep, unless Project
Settings > Game > Simulation > *Keep Play Changes by Default* is off), **Esc** discards. Each edit
is kept as you left it, not where the game moved it afterwards, and what the game changed by itself
is never kept. Keeping is one undo step. (Entities created or deleted during Play aren't carried over.)

**Gizmos come back on a click.** With gizmos hidden (G), clicking an object in the viewport (in
Play too, once the mouse is free) shows them again; clicking empty space or the sky hides them
again. Pressing G decides for good either way.

**Hiding (H, Unreal's).** H hides the selection (and what's attached under it) in the editor's view:
not drawn, lit by or picked, but still there for physics and scripts, and shown again in Play. H again
shows it, **Ctrl+H** shows everything; works from the viewport or the Hierarchy, whose rows have an
eye to click (hidden rows are greyed). Hiding isn't saved in the level, but survives undo.

**Browse to asset (Ctrl+B, Unreal's).** With something selected, Ctrl+B opens its mesh (else its
particle material, else its script) in the Content Browser, selected and scrolled to. In the
Material, Pixel, Code and Prefab editors Ctrl+B (or the magnifier in their header) browses to the
file they edit, and every asset field (a mesh's model, a material slot...) has the magnifier too.

**Project Settings** (File > Project Settings, or Window): name and startup scene; physics rate and
sub-steps; script rate (`when tick` runs at its own rate, and collisions between ticks still arrive);
resolution (a scale of the window, or a fixed pixel height like 240, with a smooth or pixelated
upscale; post effects run at it too, so low is both the retro look and the fast path); max FPS and
VSync; lighting (illumination method and shadow settings); post processing (presets, tonemapping,
bloom, the effect chain); anti-aliasing (off by default; MSAA 4x applies to what's drawn straight to
the game window, like the UI, since the 3D view renders to its own target); the shipped game's window
size and fullscreen.
Saved in `project.json` as soon as an edit finishes. The editor's Play uses them right away.

**Threads**: the engine runs a pool of worker threads (`eng::Jobs`, built on
[quilt](https://github.com/evan41299/quilt), the `extern/quilt` submodule). The physics step is
spread over them: Box3D splits each step into tasks and the main thread joins in while it waits.
Results are bit-identical for any thread count (`jobs_tests` checks 1200 bodies over 240 steps).
Project Settings > Game > Simulation > Worker Threads: auto (CPU cores - 1, up to 8), a number, or off;
physics picks a new count up at the next Play. Scripts, rendering and the scene itself stay on the
main thread. Engine code can use `app.jobs().scheduler()` for `parallel_for` and task groups.
The Profiler's Counters tab shows "Physics threads".

**Profiler** (Window > Profiler, or Stats > Open Profiler): where the frame time goes. A graph of
the last 300 frames splits CPU work from waiting (vsync / the FPS cap) with GPU time on top; click
a frame to pause and inspect it. The flame chart shows that frame's CPU and GPU zones; the table
averages zones over 30–300 frames with self time (what a zone itself did), total, worst frame and
calls; Counters has draw calls, physics bodies, script instructions and more. GPU times come from
GL timestamp queries read a few frames later, so they never stall (not available on WebGL). Add
zones anywhere: `ENG_PROFILE("Name")`, `ENG_PROFILE_GPU("Name")` (CPU + GPU),
`ENG_PROFILE_COUNT("Name", value)` from `engine/core/Profiler.hpp`; each script file gets its own
zone under Scripts. `-DENGINE_PROFILING=OFF` compiles every zone out.
- **What's slow?** (its tab, or `bench.render` in the console): turns each rendering feature off in
  turn for this view (post processing, shadows, contact shadows, reflections, sky, fog, editor overlays,
  movable / static meshes, half resolution, depth prepass, GI and, at High / Ultra, GI at Medium), times
  each for a second and a half, puts everything back, and lists what each one costs (how much faster the
  slower of CPU and GPU got without it). Keep the camera still while it runs. The baseline is timed
  first and again last; their average is what each is compared with, and if they differ a lot it says
  so (something else changed meanwhile: small savings are noise then).
- **UI** splits into *UI Build* (the panels' code, each panel its own `UI: ...` zone under it: sort the table by Max ms to
  find one that spikes) and *UI Draw* (sending it to the GPU). A big UI Draw
  on the CPU with a busy GPU is the CPU waiting for the GPU, not ImGui's cost. ImGui is drawn with
  one upload per window and one indexed draw per command (not rlImGui's vertex-by-vertex path);
  `ENGINE_IMGUI_RLGL=1` goes back to rlImGui's.
- **Rebuild the UI when idle** (Settings > General > Performance, 30 a second by default): while nothing
  is touched (mouse, keys, pads) the panels are rebuilt that often and the last one drawn in between;
  the viewport stays live and any input goes back to every frame. Never in Play, co-op or Sequencer playback.
- **GPU** (Settings > General > Performance): let the system decide, integrated or discrete, for
  machines with two; applies at the next start (Windows: NvOptimusEnablement / AmdPowerXpress exports
  plus the per-app graphics preference; Linux: PRIME offload variables). "Running on" shows which.
- **Max FPS** (same place): the editor's own frame cap; the shipped game's is Project Settings > Game Window.

**Style palette** (Settings > Style): turn on "Use palette" and four colors (Background, Surface,
Text, Accent) set every color in the editor. Presets: Charcoal, Midnight, Nord, Forest, Ember,
Paper, Sand. Turn it off, or edit any single color under "All colors", to fine-tune from there.

Undo records the whole scene each time an edit finishes (mouse release, Enter, Tab), up to 200
steps; Play/Stop never touches history. The title shows `*` while there are unsaved changes.

Layouts and preferences live in `~/.config/engine-editor/` (`imgui.ini`, `layouts/*.ini`). A saved
layout includes which panels are open; it never changes your preferences.

**Hierarchy** is a tree. Drag an entity onto another to attach it (a camera onto the player, a hat
onto a head); drag it onto empty space, or right-click > Detach, to let go. Attaching keeps it where
it is in the world. After that its Transform is relative to the parent and it moves, turns and scales
with it. Dynamic physics bodies detach when Play starts (like Unreal: physics decides where they go).
Static and kinematic bodies ride along. Right-click to create (cube, sphere, camera), or on an entity to
copy, duplicate (stays under the same parent), save as a prefab or delete. Prefabs, copies and deletes
include everything attached underneath. A prefab is `{"version":2,"entities":[root, children...]}`;
each entity has an `"Id"` and children name their parent's id in `"Parent"`, like a scene. Older
prefabs and scenes (index parents, bare single-entity prefabs) are upgraded when they load.

**Prefab Editor:** double-click a prefab in the Content Browser (right-click > Place in Scene puts
it in the level). The prefab opens in its own mini scene with an entity tree, a viewport with its own
camera and gizmo (W/E, F to focus), an inspector, and its own undo. Ctrl+S saves while it's focused.
To save GPU time, the viewport only renders while the window is focused or hovered. Entities created
at the top level are attached to the prefab's root when you save.

**Content Browser:** the zoom slider (or Ctrl+wheel over the files) sets the tile size. Names are drawn
at half the UI text size and scale with the zoom.

**Camera arm and controllers:** a **CameraArm** component keeps a camera behind whatever it's
attached to, like Unreal's spring arm. Set its pivot offset, length, yaw and pitch. Lag smooths the
follow, and when something gets between the pivot and the camera it pulls in so it never ends up
behind a wall. It moves the camera during Play; in the editor an orange line shows where it will be.
`prefabs/ThirdPersonPlayer` and `prefabs/FirstPersonPlayer` are ready-made controllers, and
`scenes/ThirdPerson` and `scenes/FirstPerson` are levels to try them in. Both controllers:
- the mouse looks around: Play in the editor focuses the viewport and captures the mouse until Esc
  stops (Shift+F1 frees it while still playing; click the game to take it back)
- WASD/arrows to move, with speed that builds up and dies down; Shift sprints, Space jumps
- hard landings shake the camera in proportion to how fast you were falling
- jumping is forgiving: a press just before landing, or just after walking off a ledge, still jumps
- the third-person camera eases round behind you while you move (`cameraFollow`, 0 = off)
- capsule colliders, so turning never catches on walls
The third-person body turns toward where it's moving without swinging the camera. The first-person
head bobs with your actual speed. The scripts are `scripts/thirdperson.swag` and
`scripts/firstperson.swag`, and every tuning value is an arg you can change in the inspector.

**The Snow Lab** (`scenes/main`, the Demo's startup level) is a blocked-out science museum to build in. You play it as the interactive first-person player (walk, look, E / X picks up and uses). Editing it with a controller (or co-op, F8), the sides are stocked to grab from: the west gallery holds a building kit (wall panels, floor tiles, ramps, stairs, pillars, blocks: static, they stay where you put them) and the east gallery prop shelves (crates, barrels, balls, cones, glowing beakers: pickups, also carried in Play). Build in the middle on the template (the yellow-curbed platform), under the open sky: it snows, the snow piles on what you put down and stays off under the gallery and exhibit roofs. The exhibits are at the north end, and outside the entrance is a sunken pool you can wade into (a trigger of the Pond material: it splashes and ripples). Generated by `python3 tools/gen_main_lab.py`.

`scenes/Courtyard` is a GI test level in the spirit of Sponza, built from cubes. The Demo project has global illumination on, so this is where to see it. It has an open
court with a fountain and planters, ringed by two storeys of arcades. The covered walkways and
gallery are only reached by light bouncing in from the court. Coloured curtains hang in the upper
arches to test colour bleed. Lanterns and glowing props sit in the dark spots: a crystal cluster
in a corner, a panel on the gallery's back wall, a floor strip, and a brazier in the walled-off
pocket under the ramp (only reachable by light through its doorway). Glowing spheres move through
it all: three circle the fountain, others patrol the walkways and gallery, and one sweeps above
the roofs. They use `scripts/orbit.swag` (circle and bob) and `scripts/patrol.swag` (glide back
and forth), which work on any entity. A ramp along the east wall climbs to the gallery. All the architecture is Static, so it's what GI rays
will hit; the crates are dynamic. To change the layout, edit `tools/gen_courtyard.py` and run
`python3 tools/gen_courtyard.py projects/Demo/assets/scenes/Courtyard.scene.json`.

**Sky and time of day:** each level has a procedural sky (World Settings > Sky & Time of Day). It
has a day/dusk/night gradient, a sun disk and glow, stars, drifting clouds, and a moon lit from the
sun's direction, so its phase and lit side come out right. Sun and moon positions come from the
level's latitude, longitude, UTC offset, date and time, using real astronomy (checked against
suncalc). With "Sky lights the scene" on, the sun (or moon at night) sets the light direction, color
and intensity, plus ambient and fog. A time slider with play/pause sits at the top of World Settings
and in the viewport's top-right corner. Pausing keeps the time you stopped at (one undo step).
"Time passes in Play" runs a day/night cycle in the game at the speed you set. *Night Sky
Brightness* sets how much the night sky glows and lights the scene through ambient light and fog;
0 is pitch black. *Moon Brightness* scales the moonlight, the moon itself, and the sky and clouds
it lights. Both are scaled by how much of the moon is lit, so a new moon gives none. The shader lives in
`content/shaders/sky.fs` and reloads when you save it.

**World Settings** (tabbed with the Inspector, also under Window) belong to the open level and save
with its scene: sun heading/elevation, color and intensity; sky and ground light; fog color and
density; exposure; background color; gravity. With "Sky lights the scene" on, the sky sets the sun
direction and the sky and ground colors, which are shown greyed out with their current values. *Day
Intensity* still scales the sky light by day; at night, Night Sky Brightness and Moon Brightness set it. Changes are undoable and apply immediately, gravity
included, even in Play.

## Logs and crashes

Everything the engine logs goes to the terminal (Rider's Run window), the editor's **Console > Log**
tab, and a file: `~/.local/state/engine-editor/engine-editor.log` (the game uses its own name). The
previous run is kept as `.prev.log`, so after a crash you can still read what happened. A crash
appends the cause (e.g. a failed Box3D assert, with file:line) and a stack trace. For the full
picture, run under the debugger: Rider **Shift+F9** stops on the crash with the call stack and variables.

## Scripting (Swag)

Add a **Script** component and pick a `.swag` file from `assets/scripts`, or press **New** next to
the file picker: it makes a new script from a template in `assets/scripts`, uses it on that entity
and opens it in the code editor. The Content Browser's **+ Script** button (and right-click > New
Script...) does the same without assigning it. Saving the file in Rider
hot-reloads it (state resets, `on begin` runs again); errors show in the Console with file:line.

Inside a script, `me` (or `this`, same thing) is its own entity.

**Scripts are devices.** A script is a type named after its file: `door.swag` is `Door`. Another script
reaches a door through an **entity arg** and calls its functions directly; the call runs right away and
gives back what the function returns. The door announces things with **events** anyone can listen to:

```swag
// door.swag (a Door)
event opened(Entity by)          // what it announces, and the values that come with it
isOpen is false

Entity open(Entity by)           // other scripts call this: door.open(who)
    if isOpen
        return null
    isOpen = true
    emit opened(by)              // only a script's own events
    return by

bool getIsOpen()                 // read as door.isOpen
    return isOpen
```

```swag
// lever.swag
arg Door door                    // pick the door in the inspector (only entities running door.swag are offered)

when me.enter(other)             // events carry their values
    opener is door?.open(other)  // ?. skips it if no door is picked (or it's gone)

when door.opened(by)             // hear any door event, whoever caused it
    print "{by} opened {door}"
```

The compiler checks it all against door.swag: `door.opne()` is an error (did you mean open?), so are
the wrong number or types of values, a missing event, or an `async` function (one that can wait: a call
has to finish right away). A function another script calls spends the caller's instructions, and an
error inside it comes back to the caller with both files' lines. Functions starting with `_` are private.

Scripts reach entities only through values, never by a name written in the code (so renaming an entity,
copying a prefab or streaming part of the world never breaks a script): `me`, entity args (`arg Entity
target` takes any entity), event values (`when me.hit(other)`), `world.player(n)`, `world.players`,
`world.raycast`, `me.parent` / `me.child(i)` / `me.findChild("Camera")`, `world.spawn`, `world.find(id)`,
and `find("Front Door")` (a search by name: keep what it gives). Scripts can move and change entities
that have no script, through the functions every entity has (below). Entity args are saved by id and
follow their entities into prefab copies: each copy's lever points at its own door. The Demo's
ThirdPerson level has a door and a pressure plate (`door.swag`, `lever.swag`).

A handler's value can have a type, and then the handler only runs for those:
`when me.enter(Player p)` ignores everything that isn't running player.swag.

**Arrays and maps.** `[1, 2, 3]` is an array; `["gold": 10, "wood": 3]` is a map (`[:]` an empty one).
A map's keys are text, whole numbers, true/false, enum values or entities; a missing key reads as
null, so `stock["iron"] ?? 0` gives a default, and setting a key to null removes it. `foreach` visits
the keys in the order they were added, the same on every machine:

```swag
map<string, int> stock = ["gold": 10]      // typed (checked), or just: stock = ["gold": 10]
stock["wood"] = 3
stock["gold"] += 5
foreach item, count in stock               // or: foreach item in stock (keys only)
    print "{item}: {count}"
if stock.has("iron") then ...
stock.remove("wood")                       // also: count(stock), keys(stock), values(stock), copy(stock)

map<int, int> lives = [:]                  // keyed by player number
lives[me.player] = 3
```

`foreach i, x in xs` gives arrays an index too. Engine functions hand back arrays where it fits:
`foreach p in world.players`.

**Script args in the inspector:** every `arg` in a script shows up under the Script component as
an editable value (checkbox, number, text or color). An optional comment makes it a slider, renames
it and adds a tooltip:

```swag
arg speed = 6.0        // @range(0,20) How fast the player runs
arg jump = 5.0         // @label(Jump Strength)
```
Only values you change are saved with the entity, so changing the default in the script still reaches
every entity you haven't customized. Reset puts one back. Edits during Play apply right away.

| Device | Functions (properties read `getX` as `me.x`, write `setX` as `me.x = 1`) |
|---|---|
| entity / `me` | `x y z` (world position, also for attached entities), `moveTo(x,y,z)`, `move(dx,dy,dz)`, `yaw pitch roll`, `turn(deg)`, `lookAt(x,y,z)`, `forwardX/Y/Z`, `rightX/Y/Z`, `upX/Y/Z` (world axes), `localX/Y/Z`, `moveLocal(x,y,z)` (relative to the parent), `scale`, `color`, `impulse(x,y,z)`, `push(x,y,z)`, `setVelocity(x,y,z)`, `vx vy vz speed`, `name` (as in the Hierarchy), `id`, `destroy` (`lastHit` still works; `when me.hit(other)` replaces it) |
| `input` | `down/pressed/released("jump")`, `value("jump")` (0..1: analog for sticks and triggers), `axis("left", "right")` (-1..1), `key("w")`, `bind("jump", "space")` (adds a binding for this run; Project Settings > Game > Input keeps them), `gamepads`. All of it reads the input of the player who owns the entity (`me.player`) |
| players | `me.player` (1..4: who controls this and what's attached under it, 0 = shared; set it to hand an entity to another player), `me.visibleTo` ("everyone", "owner", "others"), `world.players` (every character, an array), `world.playerCount` (how many; settable), `world.player(n)` (their character), `when world.playerJoined(n)`. See "Local multiplayer" |
| `world` | `find(id)` (a device from `me.id`, which stays the same across saves and Play), `spawn("Ball")`, `spawnAt("Ball", x, y, z)`, `raycast(x,y,z, dx,dy,dz)` then `hitX/Y/Z` (`didHit()` is true for the terrain too, which returns null), `groundHeight(x, z)`, `time` |
| `audio` | Clips from `assets/audio`, by name (`"boom"` finds boom.qoa/.ogg/.wav/.mp3/.flac) or file. Each play returns a sound (an int, 0 = none): `play(file)` (the same for everyone), `playAt(file, x, y, z)` (heard from there by the nearest view), `playOn(file, thing)` (moves with it), `loop(file)`, `loopOn(file, thing)` (stops when thing goes). Then `stop(s)`, `fadeOut(s, seconds)`, `isPlaying(s)`, `setVolume(s, v)`, `setPitch(s, p)` (a little random pitch keeps repeats fresh), `setPan(s, p)`. `music(file, fade)` / `stopMusic(fade)` (streamed, crossfades), `preload(file)`, `setMasterVolume(v)`. Leaving Play stops everything |
| animation | On an entity with an Animator: `me.playAnimation("Walk")` (crossfades; false if it has no such clip), `me.blendToAnimation("Run", seconds)`, `me.stopAnimation()`, `me.animation` (the clip), `me.animationTime`, `me.animationSpeed`, `me.animationLoop`, `when me.animationEnd(clip)`. See "Skeletal animation" |
| `time` | `time.delta` (this tick's seconds, = `deltaTime`), `time.now` (game seconds since Play), `time.real` (real seconds), `time.ticks`, `time.scale` (1 normal, 0.25 slow motion, 0 frozen: slows physics and scripts together), `time.fps` |
| physics | `me.push(x,y,z)` force in newtons and `me.accelerate(x,y,z)` in m/s², both held on every physics step until the script's next tick (push every tick you want it), so they behave the same at any frame/physics/script rate; `me.impulse` (instant, mass-aware), `me.addVelocity` (instant, any mass), `me.setVelocity`, `me.jumpTo(height)` (peaks at that many meters whatever the gravity, mass or rates), `me.mass` |
| hierarchy | `me.parent`, `me.root`, `me.childCount`, `me.child(i)`, `me.findChild("Camera")` (any depth), `me.isChildOf(other)`, `me.attachTo(other)`, `me.detach()` (both keep the world position) |
| camera | `cam.armYaw`, `cam.armPitch`, `cam.armLength` (CameraArm), `me.shake(amount)` (0.1 bump .. 1 explosion; shakes its own camera, one attached under it, or the main one), `input.mouseDX/DY`, `input.lockMouse(on)`, `input.mouseLocked` |
| `math` | `sin cos tan asin acos atan2(y, x)` (radians), `rad(deg)`, `deg(rad)`, `sign(x)`, `pi`, `seed(n)` + `rand(min, max)` / `randInt(min, max)` (repeatable), `noise(x, y)` / `noise3(x, y, z)` (smooth, -1 to 1) |
| `hud` | `text("Score {score}", x, y, size, color)`, `rect(x, y, w, h, color)`, `bar(x, y, w, h, fraction, color)`, `width`, `height`, `player` (whose view the next calls draw in this tick: 1-4, 0 = whole screen). Pixels from the top-left of the script's player's view (split screen), or of the screen for shared scripts. Immediate mode: draw every tick what should show. |
| `save` | `set(key, value)`, `get(key, default)`, `has`, `remove`, `clear`, `write()`. Keeps bools, numbers, text, colors, and arrays and maps of those (`save.set("inventory", stock)`). Written when the game stops. Editor Play uses `<project>/.engine/save.json`, a shipped game uses `~/.local/share/<game>/save.json`. |

More entity and world functions:
- **Physics queries:** `me.grounded`, `me.cast(dx, dy, dz)` (a ray that skips itself),
  `world.sphereCast(x, y, z, radius, dx, dy, dz)`, `world.overlap(x, y, z, radius)` then
  `world.overlapAt(i)`. Every cast fills `world.hitX/Y/Z`, `hitNormalX/Y/Z` and `hitDistance`.
  `world.raycast` now skips the calling script's own entity.
- **Pools:** `world.take("Bullet", x, y, z)` works like `spawnAt` but reuses an entity given back with
  `me.recycle()`, so there's no spawning cost. A reused entity's script starts fresh.
  `me.active = false` switches an entity off (not drawn, no physics, script paused).

**Engine libraries** (`content/swag/lib`, read-only) work like your own `scripts/lib`: `include
"transform"` or `import transform`. A file of the same name in your project's `scripts/lib` takes
precedence. **Ctrl+click** a name in the code editor to jump to its definition (in the file, a library
or an engine library), or to a built-in's Swag header.

**Learning Swag in the code editor.**
- The line above the text says what's at the caret: `hud  void text(string text, float x, float y,
  float size, color color)` and what it does. Hovering a name a moment shows the same as a tip.
- Inside a call, its parameters show above the line (Rider style), the one you're typing highlighted.
  Works for built-ins, your own functions (their `//` comment above is the doc), libraries and other
  scripts' types (`Door d` then `d.open(`).
- **Completion** as you type, after a dot, or Ctrl+Space: a thing's members after a dot (by its type:
  `me`, devices, `Entity door`, `arg Entity target`, handler parameters like `when me.hit(other)`,
  `screen is hud`, `b is world.player(1)`), else what's in scope. Functions come with their `(`.
- **Swag headers for the C++ API**: `content/swag/api` (Engine in the Content Browser) has a read-only
  `.swag` file per device (`hud`, `input`, `world`...), `Entity`, the builtins, every C++ game component
  (its fields, for `me.readField`) and the interaction actions, each name documented. The editor writes
  them from the engine's own registrations whenever it starts, so anything new in C++ shows up without
  writing docs twice (they're local: git ignores them). Components from your game's C++ go in your project's `assets/api`. Each name has a
  `// C++ engine/src/...:line` link: **Ctrl+click** it to open the code, in the built-in editor or your
  IDE (Editor Settings > Scripts & Code > Open C++ in: Rider, CLion, Visual Studio, VS Code presets).

Engine libraries: `transform` (vectors and spaces), `tween` (easing, `damp`, `Timer`, `Cooldown`),
`state` (state machines), `random` (chances, random points, weighted picks). See `content/swag/README.md`.

`transform` gives you `vec3` and, once included, `me.position`, `me.forward`, `me.right`, `me.up`,
`me.back`, `me.left` and `me.velocity` as vectors. It also has `plus minus times dot cross length
distance normalize flat mix`, `toWorld/toLocal` (points) and `toWorldDir/toLocalDir` between an
entity's space and the world, and `relativeTo(camera, x, z)` for camera-relative movement:

```swag
include "transform"
when tick
    dir is relativeTo(find("Camera"), input.axis("left", "right"), input.axis("back", "forward"))
    me.setVelocity(dir.x * speed, me.vy, dir.z * speed)
```
The Demo does exactly this: its camera is attached to the Player, the Player's RigidBody has **Lock
Rotation** on so it stays upright, and Q/E turn the player and its camera.

Events: `when me.hit(other)` (collision), `when me.enter(other)` / `when me.exit(other)` (trigger
colliders), `when world.playerJoined(n)`, your scripts' own (`event` / `emit`), plus Swag's `on begin`
and `when tick`. A handler may take fewer values than the event gives (`when me.hit` is fine). Only
bodies something listens to report collisions, so stacks of crates nobody watches cost nothing; the
engine works that out from the handlers (`when me.hit`, `when door.hit`), no checkbox needed. Scripts
run on the 60 Hz physics step, after physics, in entity order.

**See it all working:** open `scenes/Devices.scene.json` in the Demo and press Play. Each station has a
sign that shows when you walk up to it:

1. **Pressure plate.** `lever.swag` calls `door.open(other)` and gets back who opened it.
2. **Two switches and a gate.** `switch.swag` reacts only to the player (`when me.enter(Thirdperson
   player)`) and emits `toggled(state, by)`. `gate.swag` has no mesh. It hears both switches, reads
   `left.isOn` and opens its door while both are on.
3. **Gems, a scoreboard and a vault.** Each gem calls `board.score(player, 1)` and gets the total back.
   The announcer hears `board.scored(who, total)` and opens the vault at the goal.
4. **Builder.** Stepping on it spawns `PlateDoor` prefabs. Each copy's plate opens its own door, because
   entity args are remapped when a prefab is placed or spawned.

Click a switch or gem in the editor to see its typed entity pickers.

The language lives in its own repo, [evan41299/Swag](https://github.com/evan41299/Swag), checked out
here as the `extern/swag` submodule. Language changes go there (with a test), then the engine moves its
submodule pointer to the new commit.

## Skeletal animation

Rigged characters are glTF 2.0 files (`.glb` / `.gltf`) with a skin: drop one in a MeshRenderer and add an
**Animator** (Inspector) to play its clips. Skinning runs on the GPU in every pass (view, depth prepass,
shadows, reflections) through the engine's matrix-palette shader variants (PIECES, in
`content/shaders/include/instancing.glsl`): one draw a mesh, the bone matrices in the frame's palette texture.
Destruction was their first user (each piece is a "bone" with weight 1); skinning is the same path with four
weighted bones a vertex, so no second set of variants per material (half the shaders to compile and warm up).

- **Animator:** Clip (what plays: picked from a list of the clips it has), Animations (a file of more clips, e.g. an animation pack), Speed, Loop,
  Play On Start, Blend Time (crossfades), Moves. Bounds grow with the pose, so culling and shadows stay right.
- **Clips bind bones by name** (Unreal's compatible skeletons): a clip from any file plays on any skeleton with
  those bone names. From another file, *Moves: auto* keeps this mesh's proportions (Unreal's skeleton
  retargeting): the clip plays on the skeleton it came with, and each of this mesh's bones turns in the world as
  its namesake turns from rest. So bone axes don't have to match: a Blender rig (bones along +Y) plays clips made
  on Unreal's skeleton (bones along +X), as long as both rest in a similar pose (A vs T pose shows). Bones keep
  their lengths; the hips' moves scale by hip height. *As recorded* takes every channel raw.
- **Import turns:** a sidecar `<model>.import.json` (`{"up": "z", "turn": 180, "scale": 0.01}`, set in the Rig
  Editor's Import section) turns a file that isn't Y-up / meters / the facing you want, as it loads: meshes,
  colliders, bounds and skeletons follow. Blender's glTF exporter already writes Y-up meters facing +Z (its -Y);
  use it for Z-up exports, FBX round trips at 100x, or turning a character to face the engine's forward (-Z).
- **The Unreal mannequin's skeleton** (`engine/anim/Mannequin.hpp`): the UE5 Manny/Quinn bone names and
  hierarchy (89 bones) and `checkMannequin()` (missing core bones, misplaced ones, extras). Rig your own mesh to
  those names and clips made for that skeleton play on it. Only names and structure are in the engine: Epic's
  mannequin meshes and animations are licensed for Unreal Engine only, so make or buy clips you can use
  elsewhere (Fab sellers' own content usually allows it; check each license).
- **Axes:** glTF is Y-up, meters, facing +Z. Unreal exports through its glTF exporter in the same convention;
  FBX isn't read (convert in Blender).
- **Scripts:** `me.playAnimation("Walk")`, `me.blendToAnimation("Run", 0.3)`, `me.stopAnimation()`,
  `me.animation`, `me.animationTime`, `me.animationSpeed`, `me.animationLoop`, `when me.animationEnd(clip)`.
- **Sequencer:** an entity's **+ > Animation** lists its clips; the one picked plays from the playhead as a bar on
  its Animation row (drag it, drag its end to trim; right-click: change the clip, loop, rate, offset, delete). It
  holds the character there while the playhead is inside it (previewed in the editor, played in game, baked by Bake).
- **C++:** `anim::play/stop/clips`, `anim::boneWorld(scene, e, "hand_r", m)` (sockets), `SkinPose` (the pose),
  `anim::load/cached` (skeletons and clips from a file).
- **Demo:** `models/Dummy.glb` (a blocky placeholder rigged to the mannequin's names: Idle, Walk, Wave) and
  `models/DummyMoves.glb` (an animation pack on a 1.2x taller skeleton: Jump), made by `tools/gen_mannequin.py`.

### Rigging (RigTools plugin)

**Window > Rig Editor** (or double-click a `.rig.json`): pick a character mesh (glTF, Y up, facing +Z, arms out in
an A or T pose; turn it in the Import tab if not).

- **Auto Rig:** eight markers, as Mixamo's: chin, groin, wrists, elbows, knees. Pick one and click the body: it
  goes in the middle of the limb under the mouse (not on the skin); Mirror places the other side too, and the next
  marker is picked. **Guess All** places every marker from the body's proportions, so it's usually a few nudges.
  The skeleton it will build shows over the mesh as you go. **Rig** places the mannequin's 89 bones inside the body
  (slice centres; fingers from the hand's reach), skins it by bone heat (heat diffusion over the surface from each
  bone, so weights don't jump gaps between arm and torso; Stiffness: sharper or softer joints) and writes
  `<model>_Rigged.glb` (the markers stay in `<model>.rig.json`). A few seconds for a 30k-vertex body.
- **Try:** the rigged mesh playing clips from any file on the mannequin's skeleton.
- **Import:** the model's `.import.json` (Z up, turn, scale).

### Posing and baking (Sequencer)

The Sequencer's **Pose** button turns on pose tools in the viewport (Unreal's Control Rig, FK + two-bone IK): the
selected character's skeleton shows; click a joint to pick its bone and turn it with the gizmo. **Move / IK**
drags hands and feet instead (the arm or leg follows, the hand keeps its angle) and moves the hips or root. Each
change goes into the character's **BonePose** (bones set over whatever its clip does, by Weight) and is keyed at
the playhead as a rotation / translation track (`bones.hand_r.rotation`), Auto-key or not. Esc lets go of the
bone; Delete puts it back to the clip. **Key Pose** keys every posed bone as it is.

**Bake...** records what the selected character does over the sequence (clip sections, the posed tracks, and
with *Root motion* its own movement into the root bone) into a clip in an animation pack (`animations/<sequence>.glb`,
added beside its other clips or replacing one of the same name; a model file is never overwritten). Channels
that never leave the rest pose are left out and keys their neighbours give back dropped. Point an Animator's
Animations at the pack to play it. C++: `anim::bake`, `anim::addToPack`.

## Particles

**Create > Particle Emitter**, or Add Component > ParticleEmitter. Everything is on the component (no
separate effect asset yet); the editor previews emitters while you edit, **Reset** starts one over (and
fires its burst again), the orange helper line shows its up axis (local +Y, where particles fly).

- **Spawn**: Continuous (rate per second) or Burst (count, every N seconds; 0 = once), Max Alive, shape
  (point, sphere, box with a radius).
- **Motion**: speed (+- random), spread (degrees off +Y; 180 = all around), gravity (x 9.81, negative
  rises), drag, spin, World Space (on: left behind when the emitter moves, trails; off: carried along).
- **Life**: lifetime (+- random), Fade In / Fade Out seconds.
- **Look**: size (times the entity's scale: scale the emitter to scale its particles; up to 200 m on the
  slider, more typed) and color (with alpha) at birth and death, material:
  - **Unlit** (`engine:materials/ParticleUnlit.material.glsl`): additive glow, no sorting. Brightness
    over 1 blooms.
  - **Lit** (`engine:materials/ParticleLit.material.glsl`): alpha-blended puffs lit by sun, sky and GI,
    sorted farthest first per emitter; Roundness shades the card like a ball.
  - **Dithered** (`engine:materials/ParticleDithered.material.glsl`): masked dither (Unreal's, without
    TAA): each pixel solid or left out by an 8x8 ordered dither of its alpha, so no blending and no sorting,
    depth written. Lots of overlapping particles stay correct and cheap. Lit or unlit (Lighting), each
    particle's pattern shifted (Vary Pattern). `include/dither.glsl` has `ditherAlpha()` for any material.
  - Both: shape (picture, soft dot, circle, ring, square, star; `include/shapes.glsl`), softness,
    flipbook (once over each particle's life, or at a frame rate). Make a material instance of either to
    change them, or write your own: its vertex section calls `particleVertex(v)` from
    `include/particle.glsl` (camera facing with the particle's rotation; `i.vertexColor.a` is its age 0..1).

**Built-in effects** (`particles::preset`): Fire, Smoke, Sparks, Embers, Magic, Dust, Confetti, Explosion,
Poof. The quick menu's **VFX** section places them (and any prefab saved in `assets/vfx`), and the
inspector's **Load Preset** copies one into an emitter to start from. Their materials are
`engine:materials/Particle{Fire,Spark,Dust,Confetti}.mat.json`. **Emit For** (seconds, 0 = forever) and
**Destroy When Done** (Play: the entity goes once it has stopped and its last particle died) make one-shots.

**From Swag** (on an entity with a ParticleEmitter):

```swag
me.burst()                          // fire its burst now (Burst Count), whatever its mode
me.emit(25)                         // spawn 25 now
me.emitting = false                 // stop spawning (the living ones finish); true starts again
me.emitRate = 80                    // per second (Continuous)
me.particleSpeed = 6                // how fast new ones fly
me.setParticleColors(hsv(200, 1, 1), rgb(255, 255, 255, 0))   // birth and death colors
me.setParticleSize(0.3, 0.05)       // birth and death sizes, meters
n is me.particleCount               // alive now
me.resetParticles()                 // clear and start over
world.effect("Explosion", me.x, me.y, me.z)   // play an effect once, here; it removes itself when done
```

Changes apply to new particles; the living keep what they were born with. `world.effect` takes a
built-in effect's name or a prefab name (its emitters made one-shot) and returns the entity, so you can
`attachTo` it. In the demo level: `firepit.swag` (puts the fire out and lights it), `fountain.swag`
(times its own bursts), `rainbow.swag` (colors and rate every tick), `cannon.swag` (a plate fires
confetti, the HUD counts it) and `barrel.swag` (walk into one: `world.effect` explosion and smoke).

How it runs: `engine/scene/Particles.hpp`. Each emitter keeps its particles in arrays (ParticleState,
runtime only), updated once per rendered frame (visual only, not on the fixed step), several emitters in
parallel on the job workers. SceneRenderer draws each emitter as **one instanced draw** of `builtin:quad`:
per particle a position + size, color with fade, rotation and age. The demo level
`scenes/Particles.scene.json` has a campfire with a plate that puts it out (fire, embers, smoke), a spark
fountain, a magic orb and an orbiting trail, dust motes, a confetti cannon with a plate and explosive
barrels; press Play for the scripted ones.

## Volumetric clouds and splines

**World Settings > Volumetric Clouds** turns on ray-marched 3D clouds (like Unreal's Volumetric Cloud), lit by the
sun and sky; they replace the sky's painted clouds. Two kinds:

- **Sky layers** (*Layers* 0-3): each between its *Base* and *Base + Thickness* over a curved planet, with its own
  *Coverage* (clear .. overcast), *Type* (flat .. towering cumulus), *Anvil* (towering tops spread out flat, a
  cumulonimbus deck), *Density* and *Cloud Size*. The defaults stack low cumulus, a middle layer and thin high
  sheets. *Breakup* is a vast noise (*Breakup Size*, 40 km) clearing whole regions of every layer so the shapes
  never read as a repeating tile; each layer also reads the noise at its own offset so they don't line up.
- **Cloud banks**: Create > **Cloud Bank** makes an entity with a **Spline** and a **CloudBank** following it,
  anywhere and at any height: a front across the sky, a ring round a mountain, fog in a valley, a cloud to fly
  through. *Width* and *Height* set its size (each spline point's *width* scales it there), *Fill* how solid,
  *Detail* how wispy, *Flat Base* for cumulus bottoms, *Anvil* for a thunderstorm's spreading top. A CloudBank
  without a spline is one cloud: Create > **Storm Cloud** makes a hero cumulonimbus 9 km out.

**Splines** (any entity, Add Component > Spline) are smooth curves through points (centripetal Catmull-Rom). Select
the entity: its curve and points show in the viewport. Click a point and the gizmo moves it; **Ctrl+click**
anywhere adds a point there (after the selected one; on the curve's height unless Shift); **Delete** removes the
selected point; **Esc** goes back to moving the entity. *Closed* makes a ring. They're plain components, so other
features can follow them later (roads, rails, camera paths).

Clouds cast **shadows** on the ground (a map around the camera; *Shadow Strength*, *Shadow Area*). An overcast (more than half covered: the volumetric layers', or the sky's painted Cloud Cover when they're off) dims the sun itself, on everything up to the tops of buildings, darker the lower the sun, and greys the sky's glow and sun disk to the horizon: no sunset comes through a full deck. The clouds themselves stay lit by the sun above them. Animate them
in the **Sequencer** (key a CloudBank's width, density, fill... like any component property) or from **scripts**:
`world.setClouds(0.8)`, `world.setCloudDensity(1.5)`, `world.setVolumetricClouds(true)`, and
`me.writeField("CloudBank", "fill", 0.3)` on a bank.

How it's drawn (`content/shaders/clouds.fs`, `include/clouds.glsl`, `engine/render/Clouds.*`): half resolution,
a jittered start that changes every frame blended with the last frame's result reprojected (so ~56 steps look
like many more), empty air skipped at double steps with cheap density, detail noise only inside clouds, only the
stretches of each ray inside the layer or the banks' boxes, stopping at the scene's depth. Light: a short march
towards the sun with two phase lobes and three octaves of multiple scattering, plus the sky's light. The tiling
3D noise (perlin-worley, worley) is generated once at startup. *Quality* picks 32 / 56 / 96 steps.

## Weather: rain

**World Settings > Weather** turns on rain, which works across the whole world:

- **Rain particles.** One system follows the camera. Three LOD layers repeat around it: 8 m boxes of fine, dense streaks, 24 m boxes of medium ones and 70 m boxes of long, sparse ones. Splashes appear on whatever surface is highest. The drops are generated on the GPU from the instance index alone, so there are no buffers, no simulation and no compute shaders, and it runs on GL 3.3 / ES 3 (a Pi 5 can run it).
- **Shelter.** A height map covers 96 m around the camera. It's drawn along the rain's direction, like a shadow map cast by the rain, so each texel holds the first shadow-casting surface the rain on that path hits. Rain stops there, and lit surfaces under cover stay dry. Straight down it's a roof overhead; with wind the rain slants, so a wall upwind keeps the ground behind it dry. Every check is one lookup, whatever the wind, and the map costs one small draw every half second, or when the wind changes.
- **Gravity** sets how fast the rain falls (1 is real rain, about 9 m/s). Together with **Wind** it sets the slant. Scripts: `world.setRainGravity` / `getRainGravity`.
- **Splashes and drops are pinned to the world.** The boxes of rain repeat around the camera without carrying the drops along, so walking through the rain gives real parallax and the splashes stay where they landed.
- **Wet surfaces.** Lit materials that include `engine:shaders/include/weather.glsl` (MasterLit does) get a **Weather** group of parameters: **Gets Wet**, **Porosity** (how much darker it gets) and **Wet Gloss**. Each material and each instance can set its own.
- **Raining clouds.** With **Only Under Clouds** on, rain falls only where the cloud layers are thick. A **CloudBank** with **Rain** above 0 rains underneath itself even when the world's Rain is 0. **Create > Storm Cloud** rains at 0.8.
- **Rain shafts.** Distant clouds that are raining get grey curtains of falling streaks below them. **Rain Shafts** sets how strong they are.

Scripts: `world.setWeather(on)`, `world.setRain(0..1)` / `getRain()`, `world.setWetness(0..1)` / `getWetness()`.

**Rain on surfaces (per material).** MasterLit's **Weather** group has these toggles. Every toggle is a uniform branch, so an effect that's off costs nothing:

| Flag | What it does | Use it on |
|---|---|---|
| **Ripples** (on by default) | Animated rings where drops land on flat ground. They're strongest in puddles and look like splash marks on wet ground. | Floors, roads |
| **Puddles**, **Puddle Amount**, **Puddle Edge Detail** | Flat mirror water pools on open, level ground and grows as **Wetness** rises, with a soaked ring around each puddle. Where they lie follows the snow's patches (World Settings > Weather > Patch Size); moving bodies ripple them. | Roads, pavers, courtyards |
| **Drops** | Whole beads of water land and run off, with new ones landing all the time; heavier rain means more at once. When the rain stops, the beads already there stay and thin out as the surface dries. **Drop Size** scales them (1: real raindrops). | Small and medium props |
| **Drips** | Glossy rivulets run down vertical faces, each column at its own pace. **Drip Size** sets how wide they are and how far apart. | Walls, props |

These effects only appear in the open, where rain reaches. Under a roof, under the awning, or under clouds that aren't raining (with **Only Under Clouds**), surfaces stay dry. The textures come from Ben Cloward's rain-shader series and live in `content/textures/weather/`:

- `ripples`: R ring gradient, GB normal, A time offset.
- `drops`: RG normal, B time offset, A mask.
- `drips`: RG normal, B streak, A column offset.
- `distortion`: noise used for the puddle shapes.

Ripples are in world space, so a floor made of several pieces has no seams. Drops and drips are in each object's own space at real size (its scale applied), so they ride along on moving props, and down is still the world's down. Either way they're the same real size on every object. This costs nothing extra: one more value passed from the vertex shader. The textures are packed into one texture array, loaded the first time it rains, on texture unit 17. That works on 16-sampler GPUs (such as a Pi 5) too: the limit of 16 counts the samplers one shader uses (a lit shader uses about 11), not unit numbers, and every GPU has 32 or more units to bind to. A material that declares so many maps of its own that it would go over gets plain wetness instead. The Demo project has ready-made materials: `WetAsphalt`, `WetPavers`, `WetConcrete`, `WetWood`, `WetMetal` and `WetPaint`.

**Cost when it's off.** With Weather off there's no shelter pass, no rain draw, and the textures are never loaded. Lit materials run a single uniform branch. With Volumetric Clouds off, none of the cloud passes run.

**Demo level.** `projects/Demo/assets/scenes/Weather.scene.json` is a rainy street:

- puddled asphalt and pavers, and walls with drips;
- a bus shelter and a shop awning that keep the ground under them dry;
- crates, barrels, a car and a bench with drops and drips;
- street lamps reflecting in the puddles;
- an overcast sky with a raining storm cloud far down the street.

Keys: **1** drizzle, **2** rain, **3** downpour, **4** snow, **0** clear (the ground dries and the snow melts slowly), **C** cloud cover, **H** hide the help (`scripts/weather_control.swag`).

**Where it all lives:** everything for rain and snow is in `content/weather/` (shaders, the Snow material, textures) and `engine/src/render/weather/` (particle counts and sizes in `Particles.hpp`, the raised snow's builder, the renderer). `content/weather/README.md` maps each piece to its file.

**Snow.** World Settings > Weather > Snow:

- **Snowfall:** flakes around the camera in the same three boxes as the rain. Each flake is a solid square a few pixels across, snapped to the pixel grid, so it stays crisp at low render resolutions (Project Settings > Rendering > Resolution). Flakes fall about 1 m/s (times Gravity), flutter, and drift with Wind. **Flake Density** sets how many fall at full snowfall (2.5x the base count by default) and **Flake Size Variation** mixes small and big ones. **Wind Streaks**: thin, dithered lines of blown snow racing along the Wind near the ground while it snows, more the harder it blows (one cheap instanced draw), sheltered like the snow (none in a wall's lee or under a roof). Lamps (point and spot lights, the nearest 8) light up the flakes, drops and streaks near them, most when you look toward the lamp through them.
- **Snow Cover:** how much lies on what faces the sky, not under roofs. It creeps in patchily (flat tops first, then slopes) with a Bayer-dithered edge, so its boundary is crisp pixels instead of a blur. The snow is white and matte, with the odd single-pixel sparkle where the sun glints. Materials turn it off with **Weather > Gets Snow**. **Patch Size** tiles the noise that breaks it up (bigger patches above 1), and **Patch Edge** sets how gradually a patch goes from bare to white.
- **Side Snow** (0 to 2): flat, patchy snow (painted on, never raised) where it can't fall freely: on walls, ledges and the sides of things, thickest on the side the Wind blows at (all round with no wind; at 2 nearly every side is covered), and over the spots the wind keeps the raised snow off, in the lee of walls. Never under a roof: what's straight overhead is told apart from a wall upwind. **Side Snow Intensity** sets how solid those patches are, from a thin dithered speckle to solid white. A material's **Snow Moves With It** (Weather) makes its patches ride along on a prop that moves or turns, at no extra cost.
- **Snow Depth:** raised snow on the tops of the static, shadow-casting meshes: smooth mounds, real geometry that casts shadows and is culled like any mesh (no collision yet). **Lumps** and **Lump Size** shape and tile the mounds. **Edge Roundness** sets how far in from an edge it rounds down to nothing (small: a slab; large: a pillow). **Drifts** piles it up in the lee of what stands upwind and against it. It slides off slopes steeper than about 40 degrees. Where it thins out it's dithered away pixel by pixel (each vertex carries how much it stands), so the painted snow's patches take over instead of fighting it.
- The viewport's **Show** menu has **Weather** and **Raised Snow**; weather shows in every view mode (the raised snow in Wireframe too), falling rain and snow in Lit only.
- **Shading:** Faceted (each triangle flat), Smooth, or **Pixel Bands** (the default): smooth mounds lit in a few dithered steps of light (**Bands**), like pixel art.

**How it's built: height grids.** Snow falls from above, so only the first surface each flake's path meets holds any. The raised snow is built in 8 m tiles. Seen along the falling snow (like the shelter map), the static meshes' tops over a tile make a grid of heights, and the snow is that grid lifted, two triangles a cell. So:

- Its cost is the tile's cells, however many meshes or triangles are under it.
- There's none under a roof or a wall upwind, because those aren't the top there, and that's the same shelter the painted snow uses, so the two always agree (no fighting or flicker at the edge of a sheltered spot).
- Neighbouring cells always meet: no cracks or slivers, and skirts only along a tile's border, where a neighbour at another level of detail meets it.
- A drop to another surface is an edge: the snow rounds down to nothing at it. Surfaces narrower than **Snow Min Size** (1 m: crates, barrels, bins) get no raised snow, only painted.

**Levels of detail and rebuilding** (Project Settings > Rendering > Snow; **Snow Detail Level** picks Low / Medium / High / Ultra: 1, 0.5, 0.25 or 0.125 m cells up close). Tiles out to **Snow LOD Distance** (12 m) use that cell size, twice as coarse out to twice that, and so on for five levels, then aren't raised at all (the painted snow is still there). If the total passes **Snow Triangle Budget** (200,000), everything goes a level coarser until it fits. Dynamic bodies (a RigidBody that isn't Static) aren't part of it, nor of the shelter map: snow and wet ground stay put when something is pushed or rolls over them. Moving a static object, or a world partition cell loading or unloading, rebuilds only the tiles within reach of it (moving one box in a test level rebuilds 9 of 144 tiles); changing the snow's shape rebuilds tiles in place. Either way it's nearest first, a few milliseconds a frame, with the old snow drawn until each new tile is ready, so nothing stalls, pops or blanks.

**Deformation: tracks.** Moving bodies press into the snow, through the **interaction map** (below): its snow channel keeps, per texel, the lowest point of anything that went through. Every dynamic or kinematic RigidBody presses in with its own collider, as a sphere, a capsule or a box, so a rolling ball leaves a ball-wide rut, a sliding crate a crate-shaped one, and a player its capsule. The raised snow sinks to it in the Snow material's vertex section, never below the ground under it, and its shadow sinks with it. The tracks are shaded as packed snow: World Settings > Weather > **Trampled Color**, blending into fresh snow over **Trampled Edge** (dithered, or smooth with Dithered Trampled Edge off), and **Trampled Thinning** sets how much painted snow thins where trampled. Snow falling fills tracks back in (about 3 cm a second at full snowfall). No rebuilds and no read-backs.

**Melt water.** Snow melting leaves the ground wet (World Settings > Weather > **Melt Water**, drying off over **Melt Dries In**). Puddles share the snow's patch noise, so they fill where the snow lay longest: the last patches turn into puddles. Their size follows **Patch Size**; a material's Puddle Edge Detail wobbles their edges.

**The interaction map** (`engine/render/InteractionMap.hpp`, `content/shaders/include/interaction.glsl`) is what moving bodies did to the world around the camera: one RGBA32F texture pinned to the world, scrolling (wrapping) as the camera moves, its channels packed: R the snow's tracks, G and B the water's ripple height and velocity (a small wave simulation at 60 steps a second), A free for what comes next (grass, fog). Every dynamic or kinematic RigidBody with a solid Collider presses in as its shape. Each frame asks for only the channels in use (the snow's while snow lies, the water's while the ground is wet), and only those are written, through a colour mask; with none asked for there's no texture at all, and the water's second (ping-pong) texture exists only while it's simulated. Project Settings > Rendering > Interaction Map: **Resolution** (512 default) and **Coverage** (64 m: 12.5 cm texels). Bodies moving through puddles push the water down and ripples spread; the snow's and the water's passes are one small draw per body each. Materials also ask by being drawn: one whose own code reads a channel (`interactionRipple`, `interactionWater...`, `interactionSnow...`) gets it written from the next frame, weather on or off.

**Retro Precision** (Project Settings > Rendering > Retro Precision) fakes old consoles' wobble in the shaders (`content/shaders/include/retro.glsl`, used by `lit.vs` and `depth.vs` alike so the depth prepass lines up): **Vertex Snap** puts vertices on a grid that many pixels tall (the PS1's integer screen coordinates: things jitter as they and the camera move), **World Snap** rounds world positions to a step (fixed-point geometry: everything swims a little), **Affine Textures** blends in texture coordinates interpolated straight across the screen (the PS1's warping floors; subdivide big polygons near the camera to tame it). Presets: Off, PS1 (240 px, affine), Saturn (224 px, milder warp), Wobbly (exaggerated), Custom. A few shader instructions: the look, not a speed-up (today's GPUs run full floats natively). Pair it with a low Resolution (pixelated) and the Retro post effect (colour depth). Shadow maps aren't snapped.

**Water volumes: buoyancy.** A **WaterVolume** component on an entity with a trigger Collider makes its box a body of water, its top the surface. Dynamic bodies in it are pushed up by the water they displace, at eight points over their shape, so lighter than the water's density (RigidBody density, kg/m³, against WaterVolume density: 1000 fresh water) floats at the depth Archimedes says and lopsided things turn upright; heavier sinks, slowed by the water's **drag** and **angular drag**; a **current** (m/s) carries what's in it along. A few multiply-adds per body in water per physics step. Bodies moving through it splash and ripple (it asks for the water channel); draw it with a water material on a mesh at its top. The bob is damped near critically, so floaters settle instead of bouncing; very light bodies (under a tenth of the water's density) float as if a tenth, so a 60 Hz step stays steady. Characters (rotation-locked bodies: players) wade instead: drag, no lift, they walk on the bottom (**Lift Characters** to float them). The Snow Lab's pool is one: crates, barrels, balls and cones float, beakers sink.

**Ripples on any material.** Include `engine:shaders/include/interaction.glsl` and bend the normal: `s.normal = interactionRipple(s.normal, i.worldPos, amount);` (amount 0..1: how much of the surface is water). The Demo's `materials/Pond.material.glsl` is a whole example. Such a material is water for splashes too: a body moving on a mesh with it (its collider under the body) splashes and leaves a wake, and so does one **wading** through a *trigger* Collider whose MeshRenderer uses it: the trigger's top is the water's surface (a pond or river you walk through, the mesh drawn at that height). Weather on or off; on wet weather ground any floor splashes. World Settings > Weather > Ripples: **Wake** (how hard bodies push), **Ripple Speed**, **Ripple Fade**, **Ripple Look**.

**Spray.** Bodies moving through snow kick up puffs, through water splashes: one CPU particle pool (up to 4096), one instanced draw of dithered particle cards, spawned by how far each body moved and how big its footprint is (InteractionMap::contacts: bodies standing on something, in the snow's depth or puddle reach). Puffs rise slowly and grow, splashes fall fast. They're carried by the weather's wind (Slant) and swirled by curl noise (eddies a few metres across, no bunching up): light snow follows the air, drops barely. World Settings > Weather > Spray: **Spray Amount** (0: none), **Spray Size**, **Spray Wind**, **Spray Turbulence**, **Snow Spray Color**, **Water Spray Color**. Their look is `engine:weather/materials/Spray.material.glsl` (through `Spray.mat.json`): each card lit as a little sphere, snow rough with some light through it (Snow Glow), water glossy so the sky and sun glint off each drop (Water Roughness, Water Darkness: how much is reflection). Nothing moving through snow or water: nothing simulated or drawn.

**Built on the CPU or the GPU** (Project Settings > Rendering > Snow Caps Built On: Auto / CPU / GPU):

- **GPU:** each tile's meshes are rendered from above into a float target, then the compute shader `content/weather/shaders/snowtile.comp` turns the grid into the snow in three passes (each point's distance to its surface's edge, the snow there, the triangles), written straight into the vertex buffers it's drawn from.
- **CPU:** `rasterSnowTops` rasterizes the meshes' triangles into the grid and `buildSnowTile` (`engine/render/SnowCaps.cpp`) builds the snow.

Tests check that both build exactly the same snow from the same grid, and that the GPU's rendered grid agrees with the CPU's rasterized one. Auto uses the GPU wherever there are compute shaders (GL 4.3 / GLES 3.1). A full build logs where it ran and how long it took (`WEATHER: snow: ...`). On the test machine's software renderer, 64 tiles over 400 meshes build in about 140 ms on the CPU and 58 ms on the GPU.

The graphics layer now has general compute support: `gfx::loadComputeProgram`, storage buffers (any buffer, including a mesh's vertex buffer), `dispatchCompute` and `memoryBarrier`. Shaders compile with the new `shader::Dialect::Compute`.

Snow settles from every side, so the shelter from walls is taken at no more than about 20° off vertical, however hard the wind blows. Scripts: `world.setSnow`, `world.setSnowCover` (pile it up while it snows, melt it after), and their getters. In the weather demo level, **4** makes it snow: it piles up over about 40 s and melts slowly once it stops (faster in rain).

**Fog over the sky.** **World Settings > Fog > Height** sets how deep the fog layer is above the camera. The sky and the clouds are fogged by the length of the path out through that layer, using the same exp² falloff as geometry. The horizon gets the most fog and straight up the least. A height of 0 leaves the sky unfogged.

**Light shafts and clouds.** Light shafts come only from clear sky. Clouds block them in proportion to their opacity, so shafts break through the gaps and sunlit cloud tops don't produce shafts of their own.

## Destruction

Breakable props and walls are a plugin (`plugins/Destruction`, on by default). Three pieces:

- **A fracture asset** (`<name>.fracture.json`): which model, how it's cut (Uniform for stone, Splinters for wood,
  Radial for glass, Bricks), how many pieces, the seed, the cut faces' colour and the effect played where it breaks
  (a built-in one like Dust or Sparks, or a prefab). It's tiny and reusable: every crate in a level can point at one.
  The pieces are cut the first time it's used (Voronoi cells clipped against the mesh, every piece closed with capped
  faces, concave meshes too) and cached in `.engine/cache/fracture`, so nothing is cut while the game runs. Pieces
  that share a face are **bonded**; pieces on the bottom are the base.
- **Fracture mode** (**Shift+6**): select a mesh, pick a preset (**Wood, Stone, Glass, Brick**, keys **1-4**), drag
  Pieces / Seed / Grain, click the mesh where it gets hit (red dot; Radial's shards start there), then **Smash** (**S**:
  breaks there as the game will, with an Impact slider in times its Strength), **Shatter** (**X**: all of it apart) or
  drag **Explode** to see the pieces; **Space** resets, **R** reseeds. The preview runs in its own physics world: the
  level isn't touched. **Save** writes the asset beside the model and makes the entity Destructible (adding a body if it
  has none). With a gamepad: D-pad up/down picks a row, left/right changes it, **A** presses, **X** smashes, **Y** shatters.
- **The Fracture Editor** (a window: double-click a `.fracture.json` in the Content Browser, or Fracture mode's **Edit**):
  everything about how a thing breaks in one place. Left, a live preview: the mesh standing on a floor in a little
  world of its own, drawn by the real renderer and broken by the real runtime (chunks, bits, dust, settling, the
  project's debris settings); drag to orbit, wheel to zoom, click the mesh to set where it's hit, **Smash**, **Shatter**,
  **Explode**, **Reset**. Right: source model and the size it's cut at, pattern presets, cells, pieces, seed, grain,
  inside colour; its **Dust**, a cloud effect whose values you tune right there (live in the preview; Save writes the
  cloud, or gives the asset its own copy when it was the engine's); and Strength / Spread / Impact / Anchored to try it
  with. `ENGINE_OPEN_ASSET=<key>` opens an asset in its editor as the editor starts.
- **Destructible** (a component): its asset, **Strength** (joules of impact to break: a 1 kg ball at 17 m/s is 150),
  **Spread** (how much comes loose at once) and **Anchor** (Ground: the bottom row holds on, for walls with a static
  body). Until it breaks it's the plain entity it was: one mesh, one collider, one draw; Box3D only reports its hard hits.
  Hit harder than its Strength (the two bodies' closing speed and reduced mass), it's swapped for its pieces at once:
  those near the impact fly loose, the rest stay glued in **chunks** (one compound body each, from the bonds) that can
  break again, what's anchored stays put, and whatever hit it carries on through. C++ can break things too:
  `DestructionSubsystem::damage(entity, point, joules)`.

**Nothing broken is ever saved.** A Destructible that breaks is only switched off (Inactive) while its pieces are
out, and the pieces are `Transient`: the scene file, a save during Play, copies and prefabs all skip them, and Stop
removes them and switches the whole back on (`restoreAll()` does it on demand, for a level restart).

**Explosions.** `world.explode(x, y, z, radius, joules)` in a script (`Scene::explode` in C++) breaks what's breakable
within reach and throws every body near it away, each with its share of the energy (all of it at the middle, none at
the edge). The Demo's **Bomb** prefab (`bomb.swag`): picking it up lights the fuse (it blinks faster as it burns),
throw it and it goes off on impact or when the fuse runs out; args for fuse, radius, power, onImpact and armed. The
**Sledgehammer** prefab (`sledgehammer.swag`, two hands): LMB / RT swings, and what it lands on within reach takes
the blow (a small `world.explode` where it hits: walls lose a few bricks a swing).

**The Destruction Lab** (`scenes/Destruction.scene.json`, `tools/gen_destruction_lab.py`): a two-storey brick house
whose ground-floor walls are anchored to the ground and everything above simply rests on them, so knocking them out
brings the floors down, and the falling slabs shatter where they land. Sledgehammers and bombs on a table, a crate
tower, a row of glass and a brick wall to practise on.

**Project Settings > Physics > Destruction**: loose debris **Stays** or **Fades away** after a Lifetime (shrinking over
Fade Time); **Max Pieces** caps the loose ones either way (the oldest fade first). Loose pieces go by size (the
side of a cube of their volume): chunks and big pieces get their real shape; **Small Pieces** (under 20 cm) fly with
no collision at all, no body, landing and bouncing on the ground found under them (blowing up 12 walls with bits
under 40 cm took the first second from 15 to 1.4 ms a step); **Tiny Pieces** (under 6 cm) are gone with the dust. When debris fades, a chunk doesn't shrink: it **crumbles**
into its pieces in a little dust, big pieces **sink** into the ground, and only small bits shrink away.
**Throwing** (Project Settings > Physics > Destruction): **Kick** scales how hard a break throws loose pieces (0: they
drop), **Bounce** how much they bounce (it also caps the whole's own Restitution), **Settle** is air drag on their motion
and spin (they roll less and rest sooner). **Dust**: a break puffs a burst sized to what came loose, then keeps
**Crumbling** a while; its **Cloud Effect** (default the engine's dust), **Amount**, **Size**, and whether it takes the cut
faces' colour (greyed). A fracture asset can name its own cloud effect instead.

## Cloud effects

Billowing puffs (dust, smoke, steam) are an asset: `<name>.cloud.json` (Content Browser > New Cloud Effect; the engine
has `engine:effects/Dust`, `Smoke` and `Steam`). Double-click one to edit it in the **Cloud Effect** window: rate,
duration, radius, size and what it grows to, life, outward and upward speed, rise (negative falls, like grit), drag,
how much the wind carries it, colour and its spread, every value with a tip; **Puff** plays it in front of the
viewport's camera (Loop keeps doing it while you tune), Save writes it. Scripts play one with
`world.effect("effects/Smoke.cloud.json", x, y, z)`, C++ with `Scene::puff(effect, at, velocity)`. They're drawn by the
weather's spray pool (one instanced draw, lit, carried by the wind and eddies, with the weather off too), at most 700
cloud puffs at once. Debris
200 m below where it broke has fallen off the world and is removed. Destructibles spawned during Play are removed
when they break (only the level's own are kept to come back at Stop). `DESTRUCTION_BENCH=1 destruction_tests` blows up
12 walls and 12 crates and prints the break cost, step cost over 10 s and how many bodies are still awake. The Snow Lab has a brick wall, a
glass pane, breakable crates on the shelves and cannonballs to throw (hold E to wind up).

## Terrain and world partition

Terrain is a plugin (`plugins/Terrain`, on by default; Window > Plugins turns it off for a project).
A level can have procedural ground: **Window > Terrain** (or World Settings > Terrain > Add Terrain).
Pick a preset (Hills, Mountains, Canyons, Mesas, Plains, Islands, Dunes, Alpine Valleys), roll a new
seed, then shape it: height, feature size, roughness, ridges, warp, erosion, canyons, plateaus,
terraces, an island edge, dunes. Layers decide where grass (or sand), rock, snow and beaches go, from
slope and height. Sliders apply when you let go (tick **Live** to watch while dragging); every change
is one undo step.

Only the settings are saved (in the scene's `"world"`). Heights are generated when something needs
them, on the worker threads, and are the same on every machine for the same seed: nothing large goes
in git. Under the hood:

- The terrain is a grid of tiles, one per world partition cell (World Settings > World Partition >
  Cell Size, 256 m by default; 8 x 8 tiles = 2 km). Each tile has (resolution + 1)^2 height samples.
- Near tiles draw as 64-sample chunks at four levels of detail, far ones as one coarse mesh each, up to
  View Distance. Skirts hide the cracks between levels.
- Collision is Box3D heightfields, made during Play for the tiles under anything that moves and
  dropped when nothing has been there for a few seconds. Cells are split into triangles the same way
  as the meshes, so what you see is what you stand on.
- Global illumination bounces off a coarse copy of it.
- The material is `plugin:Terrain/materials/Terrain.material.glsl`. It blends grass, rock, snow and sand by
  the weights the layers paint into the vertex colors. Make an instance of it to restyle a level.
- Scripts: `world.groundHeight(x, z)`. C++: `scene.groundHeight(x, z)` and `scene.raycastGround(...)`
  (any plugin's ground), or `scene.subsystem<eng::TerrainSubsystem>()->terrain()` for `height`,
  `normal` and `raycast` (`#include <terrain/TerrainSubsystem.hpp>`).

**World partition** (World Settings > World Partition > Stream in Play) puts level content away during
Play when every player is farther than Load Range from its cell, and brings it back as someone nears
(Unload Margin keeps a cell loaded a little longer so walking along a border doesn't thrash). Streaming
follows players' characters, else cameras. What streams: top-level entities with a mesh or a physics
body. What never does: anything with a **Streaming** component set to Always Loaded, owned entities,
cameras, Player Starts, pooled or inactive entities, and logic-only entities (a script with no mesh or
body, such as a game manager). Entities come back with the same ids, so references to them work
again; their scripts start fresh, like a new spawn. The editor always has everything loaded; **Show >
World Partition** draws the cells and crosses out the ones put away during Play.

## Plugins

Optional features and your own C++ come as plugins, like Unreal's. The engine core stays small: a
plugin is only built into a packaged game when the project turns it on.

```
<engine>/plugins/Terrain/          engine plugins
<project>/plugins/MyThing/         the project's own
    MyThing.plugin.json            descriptor
    source/MyThing/src/*.cpp       a runtime module (editor and game)
    source/MyThing/include/        its headers, usable by other plugins
    source/MyThingEditor/src/      an editor module (editor only)
    source/<Module>/module.cmake   optional: extra libraries, target_link_libraries(${PLUGIN_TARGET} PRIVATE ...)
    content/                       its assets: keys "plugin:MyThing/<path>"
    tests/CMakeLists.txt           optional: its tests (they join ctest)
```

```json
{"name": "MyThing", "version": "1.0", "description": "...", "category": "Gameplay",
 "enabledByDefault": false, "dependencies": ["Terrain"],
 "modules": [{"name": "MyThing", "type": "runtime"}, {"name": "MyThingEditor", "type": "editor"}]}
```

**Window > Plugins** lists every plugin by category and turns each one on or off for this project (saved
in project.json as `"plugins": {"Terrain": true}`). A compiled-in plugin starts and stops right away, no
restart. A plugin's dependencies are on whenever it is. **New Plugin...** writes a plugin into the
project's `plugins/` with a runtime module (an example component and system) and optionally an editor
module (a panel). Rebuild the editor and CMake finds and compiles it.

A module registers itself and adds what it brings when its plugin starts:

```cpp
#include <engine/plugin/Plugins.hpp>

struct MyThingModule final : eng::plugins::Module {
    void startup() override {
        eng::game::registry().addSystem({"MyThing.Update", eng::game::Phase::Tick, update});
        eng::scene_subsystems::add("MyThing", [](eng::Scene& s) { return std::make_unique<MySubsystem>(s); });
    }
    void shutdown() override {
        eng::game::registry().removeSystem("MyThing.Update");
        eng::scene_subsystems::remove("MyThing");
    }
};
ENGINE_MODULE(MyThing, MyThingModule); // the module's name in the descriptor
```

What a plugin can hook into:

- **Components** (`ENGINE_COMPONENT`, as in game code) and **systems**. Systems are added in
  `startup()` so they only run while the plugin is on.
- **Scene subsystems** (`engine/scene/SceneSubsystem.hpp`): one per level, with settings saved in the
  scene's `"world"`. They can add physics before each step, draws that aren't entities, GI geometry,
  and ground for `world.groundHeight` and editor drops. The terrain is one. While a plugin is off, a
  level keeps its settings and saves them back unchanged.
- **Editor** (`editor/src/EditorExtensions.hpp`, editor modules only): dockable panels in the Window
  menu, sections in World Settings, editor modes, and tickers (run on the main thread every frame,
  whatever's open).

Every plugin found is compiled into the editor. Package Game builds only the project's enabled
plugins (`-DENGINE_PLUGINS=Terrain;...`) and copies their descriptors and `content/` into the game's
`plugins/` folder.

### Http (plugin): a web server for the local network

One HTTP server that other plugins put pages and APIs on: one port, one token, one QR code. In the
editor, **Window > Web Server**: tick **Server**, pick the port and whether **other devices on the
network** may connect, and hand people the link it shows or let them scan its **QR code** with a
phone's camera (it opens the home page, which lists what's on the server, or straight into one of
them). The link carries a secret token (**New link** retires it); untick **Require the link's token**
to let anyone who can reach the port in by the plain address. The window also shows each mount with
its own settings, who's connected and recent activity (also in the console).

It can ship in a game too, for Jackbox-style phone controllers: Http is off by default, so a packaged
game only has it when the project turns it on in Window > Plugins (an editor-only plugin that uses it,
like Web Edit, doesn't pull it into the game). There the console has `http.start [port] [lan]`,
`http.stop` and `http.status`, and the game pumps the server every frame. It's plain HTTP: don't
forward the port to the internet.

A plugin mounts itself on it (`plugins/Http/source/Http/include/http/Server.hpp`):

```cpp
#include <http/Server.hpp>   // module.cmake: target_link_libraries(${PLUGIN_TARGET} PUBLIC plugin_Http)

eng::http::server().mount({"/pad", "Controller", "Your phone as a gamepad", [](const eng::http::Request& req, eng::http::Response& res) {
    if (req.path == "/") return res.page(html);                    // http://<pc>:8079/pad/
    if (req.path == "/api/press")                                  // the scene and scripts only on the main thread:
        return res.json(eng::http::server().onMain([&] { /* ... */ return nlohmann::json{{"ok", true}}; }));
    res.notFound();
}});
```

Handlers run on the server's threads; `onMain()` hands work to the main thread (the next frame) and
waits for the answer. The token is checked before any mount sees a request. `seen(name, address,
where)` shows people in the window, `note(text)` logs something.

**HTTPS** (the window's *HTTPS* box, `server().setHttps(true)`, or `http.start 8079 1 1`): Mbed TLS with
a certificate the server makes for this computer (kept in the config folder's `engine-http/`, remade when
its network address changes). Phones warn once that the connection isn't private; open the details and
continue. Pages that need it (the VCam: iPhones only give a page the gyroscope over HTTPS) say so
(`Mount::needsHttps`), and the window offers to restart with it. Builds without it: `-DENGINE_HTTP_TLS=OFF`.

**Limits** (Web Server window, or `server().setLimits()` from a plugin; at the next start): 2 threads
always running, growing to 16 under load and shrinking again when idle; idle connections closed after
3 s; requests over 32 MB refused. Plenty for a couple of people on phones; a party game with a room full
of phones raises the thread cap.

### Web Edit (plugin)

While some people build with controllers (F8), others can work on the code from a browser on any
device on the network, at `/edit/` on (old `/ide/` links still land there) the Http plugin's server (Window > Web Server; the QR code can
open it directly). The page lists the project's Swag scripts and shaders (the engine's own content and
the generated API headers read-only; *Allow editing the engine's content*, under Web Edit in the Web
Server window, unlocks the engine's), opens them in tabs in Monaco (VS Code's editor, from a CDN;
offline it falls back to a plain text box) and saves with Ctrl+S or the header's **Save** button (every
changed tab), which the editor hot-reloads as if you'd saved it yourself. Word wrap is on (Alt+Z toggles it).

- **Errors as you type**: the editor checks the page's text (Swag diagnose; shaders compile for real,
  and a material that compiles hot-swaps in the viewport), listed under the editor and marked in it.
- **Swag help** from the editor's own code assist: completion after `.` and while typing, hover info,
  parameter hints inside calls.
- **Several people**: saving needs the version you opened, so someone else's save in between is caught
  (reload theirs or overwrite with yours); an open file someone else saves reloads by itself if you
  haven't changed it. The header shows who's in and which file they're on.
- **+ New** makes a Swag script in `scripts/`.
- **On a phone**: Files (☰, left) and Problems (⚠, right) are drawers over the code that close when
  you pick something or tap the code; on a wide screen they're columns, shown or hidden. A tap in the
  code puts the caret there; a tap anywhere else puts the keyboard away. (iOS Safari's
  Previous/Next/Done bar above the keyboard can't be removed by a web page; the page has no other
  text fields while you type, so its arrows have nowhere to go.)
- **Light on the editor**: polls ask only about the open tabs (a stat each), the file list is cached
  and walked again at most every *Look for new files every* seconds, hidden pages poll 4x less, and
  the Web Server window's *Check for saves every* and *Check problems after typing* (0: only on save)
  set how often pages ask. Frames with nothing queued from the server cost one atomic read.

**Level** (the header's *Code / Level* switch): the level's hierarchy in the left drawer, and the
picked entity's components in the middle, every value editable: numbers typed or dragged sideways on
their name, on/offs, colors, rotations in degrees, named choices (a collider's shape, a body's type, a
material, a script and its args with their defaults, entity args picked by name), lists of settings
(an Interactable's options) as their own fields with *Remove* and *+ Add*, tips from the component's
fields; anything else as JSON. **Edit** next to a mesh's material opens the material instance's
parameters (grouped as the master material groups them: sliders, colors, choices, ↺ back to the
master's default); every mesh using it changes, and it's saved to its .mat.json (the engine's own
materials are read-only). *+ Add component* and *Remove* as in the controller Y card. It edits as a co-op player would:
- its own **undo / redo** (↶ ↷, Ctrl+Z / Ctrl+Shift+Z), per name: one drag is one step;
- what a controller is holding (grabbed, or its card open) is shown as theirs and can't be changed;
- edits made while simulating stick, like co-op ones. The editor's own undo gets a step too.

Numbers are swiped sideways to change them (finer near zero), up and down scrolls the page, and a tap types one; names are just labels to scroll from.

**⚙ World Settings**, pinned at the top of the hierarchy, opens the level's own settings the same way, as sections: Sky, Lighting (sun, ambient, fog, exposure, background), Clouds, Weather (rain, snow and all their settings), Players, Physics (gravity), Partition, and any plugin's per-level settings. Changes show in the editor at once, and each one, or each drag, is a step in the editor's undo (Ctrl+Z there), as in the World Settings panel.

Under the hood: the `/edit` mount (`WebEditFiles.hpp`) serves `plugins/WebEdit/content/web/index.html`
and a small JSON API; files are read and written on the server's threads (written whole, through a
temporary file), and errors, code assist and level edits (`LevelEdit.hpp`, through the editor's `EditorContext::remote` hooks) run on the main thread through `onMain()`.

### VCam (plugin)

A phone as a virtual camera, at `/vcam/` on the Http plugin's server (Window > Web Server; turn on
**HTTPS** there: phones only give a page the gyroscope over HTTPS, and warn once that the certificate
isn't trusted). Pick a camera at the top (or *+ New VCam*), tap **Gyro**, and the phone aims it: its
heading is matched to the camera's when it starts (**Recenter** does it again). Dragging the picture
adds to the aim (or is the aim, without a gyroscope); the left stick moves along the ground the way it
looks, the right slider up and down; **Zoom** is the lens (14-200 mm), **Focus** and **DoF** the depth
of field. Edit and Simulate (Play keeps the game's cameras); one pilot at a time (others can watch, or
*Take over*).
- **Preview** (toggle): a small JPEG of the shot, as often as the editor makes them (Web Server >
  VCam: size, rate, quality; off there, phones can't ask). The editor's viewport looks through the VCam
  while someone pilots it (*The viewport looks through it*).
- **Record** counts down (3 s by default), records position, rotation, zoom and focus 30 times a
  second (blended between the editor's frames, so it's smooth even when the editor runs slower), and on the second press saves `sequences/VCam_Take_001.sequence.json` (the next free number)
  with a camera cut to it, and opens it in the Sequencer. Keys a straight line already gives are dropped.
- Settings (Web Server > VCam): move speed, smoothing (steadies a shaky hand and the network's
  hiccups), countdown.

Under the hood: the phone posts its input ~30 times a second (answered on the server's thread, no wait
for a frame); the editor applies the latest each frame (`VCam.hpp`: Rig, Controller, toSequence) and
looks through the camera with `EditorContext::lookThrough`; the preview is scaled on the GPU, read back
small and encoded with stb_image_write.

## Local multiplayer (split screen)

Up to four players on one machine, each with their own controls, camera, HUD and (with audio on)
ears, dropping in and out during Play. Two Demo levels show it: `Coop` (split screen: press A or Start
on a pad, or Enter, to join and split the view; Back or Backspace to leave) and `Arena`, a Boomerang
Fu-style party game: one shared camera that glides to keep everyone in shot, brawlers that run and
**dash** (A / X, Space / Shift), and a dash into someone knocks them flying for a point; first to 5
wins the round (`brawler.swag`, `arenacamera.swag`, `arena.swag`, prefab `Brawler`).

**Setting it up**
1. A player prefab with a camera inside it (the Demo's `FirstPersonPlayer`). World Settings > Players
   > **Player Prefab** spawns one for every player as they join, owned by them.
2. **Player Starts**: Add Component > PlayerStart on empty entities, "For Player" 1-4 or anyone. A
   player spawns at their own start, else a free "anyone" one. Facing: the start's -Z.
3. Project Settings > Game > Input: **Local Players** (how many at the start), **Can Join Up To** (A, X or Start
   on a free gamepad, or Enter on a free keyboard, adds a player during Play; bind an action called `join`
   to change that), **Split Screen** (a view each, side by side or stacked; off = one shared view)
   and the bindings, with gamepad controls (`pad_lx-`, `pad_a`...) next to the keys.
4. Play. Everyone joins: the starting players on the first ticks, the rest when they press A or Start.
   Player one starts with the keyboard and every pad; a pad they haven't played with yet is still
   free to join on, and once they move or press anything on it, it's theirs (its A is a jump, not a
   join). The log says who joined on what (`INPUT: player 2 joined on gamepad 1`).
5. **Dropping out** (Players Can Leave): Back on a player's pad, Backspace on the keyboard (bind an
   action called `leave` to change that) takes them out: their character and everything else they own
   go, and their devices are free. The others **keep their numbers** (player 3 stays player 3), and the
   next to join takes the free one. The last player can't leave.

**Each level its own setup.** World Settings > Players > **Own player setup** overrides Project
Settings for that level: Local Players, Can Join Up To, Players Can Leave and Split Screen. So a
split-screen adventure and a shared-camera party level live in one project (the Demo's `Coop` and
`Arena` both do this).

**How scripts think about players.** No special script type: what decides it is whether the entity has
an owner.

| | Owned (an Owner on it or above it) | Shared (no Owner anywhere above) |
|---|---|---|
| `input.*` | that player's controls only | anyone's controls |
| `hud.*` | that player's view (`hud.width/height` are the view's) | the whole screen, across the split |
| camera | their view | a shared-screen view |
| `me.player` | 1-4 | 0 |
| typical | the character, its gun, its camera | the game's rules, score, timers, "press Start" |

So `firstperson.swag` doesn't know about split screen at all: each copy reads its own player's
stick. The rules live on an ordinary entity with no Owner (the Coop scene's "Game", `coop.swag`):

```swag
when world.playerJoined(who)          // every player, starting ones included, one per tick; who: 1..4
    hero is world.player(who)         // their character (spawned from the Player Prefab)
    body is hero.findChild("Body")
    body.color = rgb(255, 110, 90)
```

More: `world.playerCount` (how many are playing; settable), `world.maxPlayers`, `world.isPlaying(n)`,
`when world.playerLeft(who)` (their character goes right after), `input.gamepads`, `me.player = 2` hands an entity (and
what's under it) to player 2, `audio.playAt("hit.wav", x, y, z)` is heard by the nearest player's
view. With Split Screen off (top-down co-op), there's one view through a shared camera and every
HUD covers the screen: offset player HUDs by `me.player` yourself (the Arena's badges sit in the four
corners). C++: `Join` and `Leave` phases (`ctx.player`),
`ctx.ownerOf(e)`, `input.pressed(action, player)`.

**Reaching one player from a script.**

```swag
// Their character: the top-most entity they own (null if they haven't joined)
hero is world.player(2)

// Every player's character, e.g. for a scoreboard (players who haven't spawned yet are left out)
foreach p in world.players
    points is p.readField("Score", "points")         // a C++ component, or any value you keep
    hud.text("P{p.player}: {points}", 20, 20 + p.player * 30, 24, white)

// Per-player bookkeeping: a map keyed by player number
map<int, int> deaths = [:]
when world.playerJoined(who)
    deaths[who] = 0

// Whose is it? (0 means shared)
when me.hit(other)
    if other.player == me.player then ...
if me.player == 1 then ...

// Show HUD to one player only: the hud calls after hud.player go to that view (for this tick)
hud.player = 2
hud.text("You found the key!", 20, 60, 28, yellow)
hud.player = 0                               // and back to the whole screen

// A 3D object only one player sees (a waypoint): own it, show it to its owner
marker is world.spawn("Waypoint")
marker.player = 2
marker.visibleTo = "owner"                   // or "others": everyone but its owner; "debug": only in debug views
```

From a script on a player's own character none of that is needed: its `hud` already draws in its
view and its `input` already reads its controls. MeshRenderer > **Visible To** does the same in the
editor: the Demo's `FirstPersonPlayer` body is "Others only", so you don't see your own body but your
friends do (hidden meshes still cast shadows).

**Cost.** Each view renders the scene, shadows and post processing again: two players cost about
twice the GPU time of one. GI is shared (Project Settings > Game > Players > Shared GI, on by default):
players close together (within about a third of GI's finest window: ~3 m from their middle at
Medium) share one GI centred between them; players apart get one each, centred on them, so the
detail is where each player is however they spread out. A group's first view updates its GI and
the rest of the group reads it; the groups split the probe budget, so GI costs about what it does
for one player either way (CPU renderer here: one view's GI 26 ms; two views together 39 ms; four
46 ms; two far apart no more than together). Players drift apart past a larger distance than they
come together at, so standing near the line doesn't flip GIs every frame; a player who walks off
gets a fresh GI that fills in over a second or so. A single player renders exactly as before.
Contact shadows stay on.

## Interaction

Anything can be interacted with: give it an **Interactable**, and give whoever uses it (a player's
character, an NPC) an **Interactor**. The Demo's `FirstPerson` level has a lamp to switch, a key to pick
up and a vault door that needs it (hold E to open, F to knock), a bottle to drink from, a ball to throw,
a barrel to drag and a boulder too heavy to move.

**Interactable** (Add Component > Interactable): Name (what prompts call it), Range, Who (anyone /
players / non-players) and a list of **options**. Each option:

| Field | What it does |
|---|---|
| Label | what the prompt says: Open, Pick up, Talk |
| Button | Use (the `interact` action: E, pad X; with Hands: E or an empty hand's trigger), Alt (`interact2`: F, pad Y), or Held: while it's in a hand, that hand's use button (see Hands), and the function also gets the hand: `use(by, label, hand)` |
| Mode | Press, or Hold for Hold Time seconds (a bar fills) |
| Target | whose function runs: none = this entity, or another (a lever's door) |
| Call | a function of the target's script, or a **component action**; the picker lists both. Empty: only the events |
| Needs | what the interactor must have: its script's `hasItem("Key")` says yes, else something named Key attached under it |
| Condition | a function of the target's script asked first: `canOpen(by)` returns true / false, or text saying why not |
| Cooldown, Once | seconds before it works again; only once per Play |

An option that fails a requirement is still offered, greyed out with the reason ("Vault Door: Open
(Needs Key)"), so the prompt can say why. The function gets as many of `(by, label)` as it takes:
`open()`, `open(Entity by)`, `use(Entity by, string label)`. Either way the interactable hears
`when me.interacted(by, label)` and the interactor `when me.interactedWith(what, label)`.

**Component actions** are C++ functions an option can call without a script: `Light.toggle / on / off`,
`SequencePlayer.play / stop`, `Entity.destroy`, `Entity.hide`, `Interactable.disable`. Game code and
plugins add their own, offered on entities with their component:

```cpp
eng::Interactions::addAction({"Door.open", "Door", [](eng::Scene& s, entt::entity door, entt::entity by) { ... }});
```

**Interactor**: Reach, Aim Assist (degrees off the aim that still count: gamepads, small things),
Eye Height (with no camera under it), Player Input (off: only scripts use it). It looks from the
camera under it (first person), else from its eye height along its facing. Scripts on it read
`me.focus`, `me.interactPrompt` / `interactPromptAlt` ("Door: Open"), `me.interactAllowed`,
`me.interactProgress`, and call `me.interact()` or `me.interactWith(thing, "Open")` (an NPC, or your own
button). `include "interact"` and `interactHud(me, hud)` draws a dot and the prompts (the Demo's
first-person controller does). Players are entities like any other: give a player prefab an
Interactable and the others can interact with them (never with themselves).

### Hands and pickups

Give the Interactor **Hands** too and it can pick things up, use them, throw them and pull physics
objects Skyrim-style. A **Pickup** (Add Component > Pickup: name, two-handed, hold offset and rotation)
isn't an Interactable: it's something hands take. What it *does* in a hand is its own Interactable
options with button **Held**, so a pickup's script stays about the item.

| Control (action, unbound default) | Does |
|---|---|
| `useLeft` / `useRight` (RMB / LMB, LT / RT) | something in that hand: its Held options (`drink(by, label, hand)`). Empty hand: interact with it: tap picks a Pickup up into that hand, hold drags it or any dynamic physics body, else the focus's Use option. With both hands full the triggers only use |
| `interact` (E) | the same, either hand (right first). With Hands, pad X isn't interact: the triggers are |
| `dropLeft` / `dropRight` (Z / C, LB / RB) | tap: drop it. Hold and let go: throw it along the aim, farther the longer (a second is full Throw Speed); winding up pulls it back and shakes it more as it charges |

**Hands**: Strength (kg, the heaviest thing it can pull; x 1.5 with both hands free, none with both
full), Carry Fraction (up to Strength x this floats to the middle of the view at the distance you grabbed
it; heavier things drag along the ground, slower the heavier), Throw Speed, Drag Break (a dragged thing
farther than this from where it's being pulled to is let go: out of range, or snagged), Left / Right Hold
(where each hand holds, from the camera). A held item has **no physics** while it's held (`PhysicsOff`),
rides under the camera, and counts for an option's **Needs**; a dragged one doesn't. Its physics comes
back where it is when dropped, with your velocity (plus the throw).

Scripts: `me.heldLeft`, `me.heldRight`, `me.dragging`, `me.pickUp(thing)`, `me.drop("left", speed)`; an
item hears `when me.pickedUp(by, hand)` and `when me.dropped(by, thrown)`. The prompt says "Bottle: Pick
up / hold: Drag", "Barrel: Hold: Drag", "Boulder: Drag (Too heavy)", and `interactHud` shows what each
hand holds.

**What's C++ and what's Swag.** C++ (`game/Interaction.cpp`, `game/Hands.cpp`): the components, focus
and aim, requirements, input timing (tap / hold / long press), picking up and attaching, turning physics
off and on, throwing, the drag forces and strength rules, and the component actions. Swag: what things
*do*: the functions options call (`open`, `drink`, `canOpen`), `hasItem` for an inventory, reactions to
`interacted` / `pickedUp` / `dropped`, and the HUD (`lib/interact.swag`, or your own from the same
values).

The engine also gained **list fields** for this: a game component can have `std::vector<Struct>` where
the struct has `fields()`; it saves, loads, remaps references in prefabs and shows as an add / remove
list in the Inspector. `FieldInfo::hint = "call:<ref field>"` turns a string into that function picker.

## How to write game C++

Swag is the quick layer (hot reload, no compiler). C++ is for the heavy or structural parts of a
game: systems that touch many entities, data that many scripts share, anything that needs a library.
Both run in the same tick and see the same entities, and scripts can read and write your C++ data.

### 1. Where the code goes

Every `.cpp` under your project's `code/` folder is compiled into the editor and the player:

```
MyGame/
  project.json
  assets/
  code/                 <- your C++: any .cpp here, in any subfolders
    Gameplay.cpp
    CMakeLists.txt      <- optional: extra libraries (target_link_libraries(game_module PRIVATE ...))
```

A build carries one project's code. Pick it when you configure:
`cmake --preset debug -DENGINE_PROJECT=/path/to/MyGame` (default: `projects/Demo`). New files are
found on the next build (Rider: build as usual). C++ changes need a rebuild and an editor restart;
scripts keep hot-reloading. If you open a project whose `code/` isn't the one built in, the editor
says so and keeps that project's C++ components untouched.

### 2. A component

A component is plain data: a struct with a name and a list of its fields.

```cpp
#include <engine/game/Registry.hpp>

struct Health {
    static constexpr const char* kName = "Health"; // its name in scene files, the Inspector and scripts
    float hp = 100;                                 // defaults are what Add Component gives you
    float regenPerSecond = 2;

    void fields(eng::Fields& f) {
        f("hp", hp, {.min = 0, .max = 100, .tip = "Dies at 0"});
        f("regenPerSecond", regenPerSecond);
    }
};
ENGINE_COMPONENT(Health);
```

Build, then in the editor: select an entity > Add Component > **Game (C++)** > Health. The fields
appear in the Inspector (`regenPerSecond` shows as "Regen Per Second"), save with the level, undo,
copy and paste like everything else. The one `fields()` list drives all of that.

Field types: `bool`, `int32_t`, `float`, `std::string`, `Vector2`, `Vector3`, `Color`,
`eng::EntityRef` and enums. `FieldInfo` options: `.min/.max` (a slider), `.speed` (drag speed),
`.tip` (tooltip), `.names` (enum value names: saved by name, shown as a dropdown). A struct with no
fields is a tag (`struct Enemy { kName; void fields(eng::Fields&) {} }`).

### 3. A system

A system is a function the engine calls during Play, in a phase:

```cpp
void regenerate(eng::game::Context& ctx) {
    for (auto [e, h] : ctx.registry().view<Health>().each())
        h.hp = std::min(100.0f, h.hp + h.regenPerSecond * ctx.dt);
}
ENGINE_SYSTEM("Regenerate", Tick, regenerate);
```

| Phase | When | Use it for |
|---|---|---|
| `Start` | Play starts (scene loaded, before scripts start) | setting up, spawning, resetting your own state |
| `Tick` | every game tick (Script Rate), before scripts | gameplay: input, movement, rules. Same input frame as scripts |
| `PhysicsStep` | after each physics step (Physics Rate) | reacting to physics every step; no input here |
| `Frame` | once per rendered frame | presentation only: camera smoothing, effects |
| `Stop` | Play stops | cleanup |

`ctx` has `scene`, `registry()`, `input`, `dt` (seconds this call covers) and `ownerOf(e)`. Systems in
a phase run by `ENGINE_SYSTEM_ORDERED(name, phase, order, fn)` (lower first), then by name. A system
that throws is logged and switched off until the next Play, so a bug can't take the editor down (a
crash still can: use the Debug build and Rider's debugger).

### 4. Input, per player

Bind actions in Project Settings > Game > Input (keys, mouse, gamepads), then ask for them by name, for the
player who controls the entity:

```cpp
void jump(eng::game::Context& ctx) {
    for (auto [e, j] : ctx.registry().view<Jumper>().each())
        if (ctx.input.pressed("jump", ctx.ownerOf(e))) j.wantsJump = true;
    // input.value("forward", p) is 0..1 (analog on sticks); input.down / released too
}
```

Every entity belongs to a player: its own **Owner** component (Add Component > Owner, "Player 1-4"),
or the nearest one above it in the hierarchy. An entity with no Owner is shared: `ctx.ownerOf(e)` is
`eng::kAnyPlayer`, and asking for its input hears any player. Project Settings > Game > Players > **Local
Players** sets how many play on one machine; gamepads are handed out automatically (and again when one
is plugged in or out): one player gets everything, several get a gamepad each, with the keyboard and
mouse on player one. `Input::setDevices` hands out devices yourself. Never call raylib's
`IsKeyDown` in game code: the engine's input is per tick and per player, so taps aren't missed and,
later, a network layer can feed in remote players' input.

### 5. Pointing at other entities

Store an `eng::EntityRef`, never an `entt::entity`: refs survive saving, undo and Play/Stop, and in a
prefab copy they point at the copy's own entities. Pick the target in the Inspector or drag it in
from the Hierarchy.

```cpp
struct Follow {
    static constexpr const char* kName = "Follow";
    eng::EntityRef target;
    float speed = 3;
    void fields(eng::Fields& f) { f("target", target); f("speed", speed); }
};

const entt::entity t = ctx.scene.find(follow.target.id); // entt::null if it's gone: always check
```

### 6. Moving, spawning, destroying

- **Moving:** change `TransformComponent` (local to the parent) or use
  `eng::hierarchy::setWorldPosition(reg, e, p)` / `hierarchy::worldPose(reg, e)`. An entity with a
  static or kinematic body: call `ctx.scene.syncBodyToTransform(e)` after moving it. Dynamic bodies
  belong to physics: push them with `ctx.scene.physics()` instead of setting their position.
- **Spawning:** `eng::scene_io::spawn(ctx.scene, "Ball")` instantiates `prefabs/Ball.prefab.json`
  (fresh ids), or `ctx.scene.create("Name")` for an empty entity.
- **Destroying:** `ctx.scene.destroy(e)` (takes everything attached under it). Not while iterating a
  view of something it has: collect first, destroy after the loop.
- **Interpolation:** change things in `Tick`/`PhysicsStep` and they're drawn smoothly between ticks.

### 7. Talking to Swag

Scripts see your components by name:

```swag
if me.hasComponent("Health") then
    me.writeField("Health", "hp", me.readField("Health", "hp") - 10)
me.addComponent("Health")          // defaults
target is me.readField("Follow", "target")   // EntityRef fields read and write as devices
```

A common split: C++ owns the data and the heavy systems, scripts do the one-off behaviour of a level.

### 8. Rules that keep it working

- **Game state changes only in `Tick`, `PhysicsStep`, `Start` and `Stop`.** `Frame` only presents.
  That's what makes the game behave the same at any frame rate, and what replays and networking need.
- **No hidden global state.** Play/Stop puts the scene back, not your `static` variables: keep state
  in components (or reset it in a `Start` system).
- **Names are your save format.** Renaming a component's `kName` turns old saved data into an unknown
  component (kept, not loaded); renaming a field drops its saved value back to the default. Adding
  fields is always safe: old levels just get the default.
- **Entities can vanish.** Check `ctx.registry().valid(e)` / `scene.find(...)` before using one you
  didn't just get from a view.
- `projects/Demo/code/Gameplay.cpp` is a complete small example (Spin, Follow).

## Shipping

**From the editor: File > Package Game.** It checks your build tools (CMake, the build system,
the C++ compiler) and preselects each platform's defaults: Visual Studio 2022 with MSVC on Windows,
Ninja with GCC on Linux (Makefiles without Ninja), Ninja with Apple Clang on Mac. You can point it at
another CMake or pick another generator or compiler (Clang). Pick **Shipping** (what players get:
optimized, no dev tools) or **Development** (optimized, with debug drawing and Shift+F2, for
playtests) and press Package: the game lands in `<project>/Packaged/<platform>/<Game>/` (or the
folder you set) with the build's output streaming in the window; Cancel stops it. The project's C++
(`code/`) is compiled in, which is why it needs a compiler. The first package builds the engine
(a few minutes); later ones only rebuild what changed (the build is kept in `<project>/.engine/build`).
It reuses the libraries the editor's build already downloaded, so it works offline. Your tool
choices are remembered per machine.

**From a terminal**, the same thing:

```bash
cmake --preset release -DENGINE_PROJECT=/path/to/MyGame   # default: projects/Demo
cmake --build --preset release --target dist
./build/release/dist/MyGame/MyGame
```

The executable is named after the project. `dist` puts it next to the project's `project.json`,
`assets/` and the engine's `content/`; the player looks for `project.json` beside itself, so the folder runs anywhere. It opens the
project's startup scene (or a project folder passed as the first argument). F11 toggles fullscreen.
`--frames N` quits after N frames and `--screenshot shot.png` saves the last one (the editor takes
them too): smoke tests and store screenshots.

A release build is lean: no debug drawing or overlay (`ENGINE_DEV_TOOLS` is off), link-time
optimization, no console window on Windows, and none of the build machine's folders inside (it
only runs as a packaged game, from the `content/` and `project.json` beside it). The Demo packages
to about 8 MB. Build it on each OS you ship for (Windows from Windows, Linux from Linux).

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
extern/quilt/ job scheduler (header-only): git submodule of evan41299/quilt
extern/swaggi/ global illumination (SwaGI): git submodule of evan41299/swagi
tests/        unit/smoke tests (ctest)
projects/Demo/ the engine's demo project (demo scenes, sample scripts): see Projects below
tools/        asset pipeline, codegen, scripts
```

Third-party types (miniaudio, Box3D) stay behind pimpl in `engine/src`, so swapping a
backend never forces game code to recompile.

## Debugging while playing

**Debug drawing** shows what the game is doing, in the world: from scripts with the `debug` device,
from C++ with `scene.debug()`. Like `hud`, it's immediate: a shape lasts one game tick, so draw it
every tick to keep it, or give it a duration (for events: "this ray hit here").

```
when tick
    debug.channel = "ai"                       // a name to show or hide it by (Show menu)
    debug.arrow(me.x, me.y, me.z, target.x, target.y, target.z, yellow)
    debug.sphere(me.x, me.y, me.z, sightRange, green)
    debug.text("state {state}", me.x, me.y + 2, me.z, white)

when me.hit(other)
    debug.duration = 2                         // these stay 2 seconds
    debug.onTop = true                         // and show through walls
    debug.point(other.x, other.y, other.z, red)
```

`debug.line`, `arrow`, `sphere`, `box` (centre and half sizes), `point`, `text`. `debug.duration`,
`channel` and `onTop` apply to the calls after them, until the script's next tick. `debug.available`
is false in builds without dev tools: skip expensive debug work then. In C++:

```cpp
scene.debug().arrow(from, to, {.color = YELLOW, .channel = "ai"});
scene.debug().box(center, half, rotation, {.duration = 2.0f, .onTop = true});
```

**The debug overlay: Shift+F2** during Play (or the toolbar's *Debug* box). It shows the debug
drawing, meshes whose *Visible To* is **Debug only**, and collision, and it works with the mouse
still captured: keep playing while you look, then Shift+F1 to free the mouse and fix things live.
While editing (not playing) the editor always shows debug drawing and Debug only meshes. The Show
menu's Debug section turns channels on and off by name. Debug only meshes suit markers that must
never show in the game: patrol points, spawn volumes, camera rails. They cast no shadow and don't
count for GI. The standalone player has the same Shift+F2.

**Release builds have none of it.** CMake `ENGINE_DEV_TOOLS` (on by default, off in the `release`
preset) compiles every debug drawing call to an empty inline function: nothing stored, nothing
drawn, no overlay, no key. Scripts' `debug.*` calls still run, doing nothing, so the same game
code ships unchanged.

## Build

Clone with the submodules (Swag, quilt and SwaGI). In an existing clone, configuring with CMake fetches a
missing or outdated submodule for you (or run `git submodule update --init`):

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

Tests: `ctest --test-dir build/debug`. Add `-DENGINE_RENDER_TESTS=ON` for tests that open a small window
and render (sky capture, static geometry).

## Rider

Open the folder (File > Open > select CMakeLists.txt). Rider picks up `CMakePresets.json`;
profiles live in Settings > Build, Execution, Deployment > CMake.
