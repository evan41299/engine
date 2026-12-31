#pragma once
#include <filesystem>
#include <map>

#include "engine/project/QuickMenu.hpp"
#include <optional>
#include <string>

#include "engine/render/Instancing.hpp"
#include "engine/render/LodSelect.hpp"
#include "engine/core/InputMap.hpp"
#include "engine/core/Players.hpp"
#include "engine/render/Lighting.hpp"
#include "engine/render/PostSettings.hpp"

namespace eng {

/// A game project on disk:
///
///   MyGame/
///     project.json   name, startup scene
///     assets/        scenes/ scripts/ prefabs/ models/ textures/ audio/  (everything the game loads)
///     .engine/       editor scratch (trash, caches): never shipped, safe to delete, gitignored
///
/// Asset paths everywhere (scenes, Script components, prefabs) are relative to assets/.
/// Project-wide settings (File > Project Settings), saved in project.json under "settings".
/// Retro Precision: the jitter and warping of old consoles' integer / fixed-point maths, faked in the vertex and
/// fragment shaders (a few instructions; it doesn't make anything faster: today's GPUs run full floats natively).
struct RetroPrecision {
    enum class Preset : uint8_t { Off, PS1, Saturn, Wobbly, Custom };
    Preset preset = Preset::Off;
    int vertexSnap = 0;      // vertices land on a grid this many pixels tall (0 off): integer screen coordinates' jitter
    float worldSnap = 0.0f;  // m: world positions rounded to this step (0 off): fixed-point geometry
    float affine = 0.0f;     // 0 perspective-correct textures .. 1 affine (warping, as on the PS1)
    /// The preset's values (Custom: unchanged).
    void apply(Preset p) noexcept {
        preset = p;
        switch (p) {
        case Preset::Off: vertexSnap = 0, worldSnap = 0.0f, affine = 0.0f; break;
        case Preset::PS1: vertexSnap = 240, worldSnap = 0.0f, affine = 1.0f; break;   // integer screen coords, no perspective correction
        case Preset::Saturn: vertexSnap = 224, worldSnap = 0.0f, affine = 0.6f; break; // quads: their warp is milder
        case Preset::Wobbly: vertexSnap = 120, worldSnap = 0.0625f, affine = 1.0f; break; // exaggerated: everything swims
        case Preset::Custom: break;
        }
    }
    [[nodiscard]] bool on() const noexcept { return vertexSnap > 0 || worldSnap > 0.0f || affine > 0.0f; }
};
inline constexpr std::array<const char*, 5> kRetroPresetNames{"off", "ps1", "saturn", "wobbly", "custom"};

struct ProjectSettings {
    // Simulation: how often things update, independent of the frame rate.
    int physicsRate = 60;    // physics steps per second
    // The camera's near and far planes (gfx::setClipPlanes): what's nearer or farther isn't drawn (culled).
    float nearPlane = 0.1f, farPlane = 1000.0f; // gfx::kDefaultNear, kDefaultFar
    int snowCaps = 0; // where the snow caps are built: 0 auto (the GPU if it has compute shaders), 1 CPU, 2 GPU (SnowBuilder)
    float snowDetail = 0.5f;      // m between the snow's vertices up close (twice that each level of detail out)
    float snowLodDistance = 12.0f; // m: the snow's first level of detail; each next one at twice the distance
    int snowBudget = 200000;      // the snow's triangles at most: its levels of detail coarsen to fit
    float snowMinSize = 1.0f;     // m: things narrower than this get no raised snow, only painted
    int interactionResolution = 512;   // the interaction map (tracks, ripples): texels a side
    float interactionCoverage = 64.0f; // m a side, around the camera
    int physicsSubSteps = 4; // solver sub-steps per physics step (more = stiffer stacks, slower)
    int scriptRate = 60;     // script ticks per second (`when tick`, deltaTime)
    bool keepPlayChanges = true; // editor: what Enter answers when Play stops after edits made during it
    int workerThreads = -1;  // job threads physics steps on: -1 = auto (cores - 1, up to 8), 0 = main thread only
    int localPlayers = 1;    // players on this machine at the start (split screen); gamepads are handed out automatically
    int maxPlayers = 1;      // more can join during Play (Start on a free gamepad, Enter on a free keyboard) up to this
    bool splitScreen = true; // several players: a view each (else they share one view: a shared camera, e.g. top-down co-op)
    bool allowLeaving = false; // a player can drop out during Play (Back on their pad, Backspace on the keyboard; bind "leave" to change)
    SplitLayout splitLayout = SplitLayout::SideBySide;
    bool splitScreenGI = true; // split views share one GI (player one's view drives it, centred between the players)
    // Rendering
    Resolution resolution;                    // what the 3D view (and post effects) render at, and the upscale filter
    AntiAliasing antiAliasing = AntiAliasing::Off;
    bool depthPrepass = true; // draw depth first so the lit shader runs once per pixel (no overdraw)
    bool occlusionCulling = true; // meshes hidden behind others aren't drawn (last frame's depth, read back: Occlusion.hpp)
    RetroPrecision retro;     // old consoles' wobble, faked (include/retro.glsl)
    LodSettings lod;          // simplified mesh levels, by size on screen
    InstancingSettings instancing; // identical meshes drawn together
    int maxFps = 0;                           // 0 = unlimited
    bool vsync = false;
    // The shipped game's window
    int windowWidth = 1280, windowHeight = 720;
    bool fullscreen = false;
    // Lighting: the illumination method and its settings
    LightingSettings lighting;
    // Post processing: tonemapping, bloom and the effect chain
    PostSettings post;
    /// Plugins' own project settings (project.json settings.plugins): plugin name -> its JSON object, as text.
    /// Read and written by the plugin (its SceneSubsystem::configure gets them at Play); kept as they are otherwise.
    std::map<std::string, std::string> plugins;
};

/// What rendering runs with in safe mode (--safe): the heavy and driver-sensitive parts off, so a
/// project opens on any GPU. Applied to a copy: the project's own settings aren't changed.
[[nodiscard]] ProjectSettings safeSettings(ProjectSettings s);

struct Project {
    static constexpr const char* kFileName = "project.json";
    static constexpr int kFormat = 1;

    std::filesystem::path root; // the folder holding project.json
    std::string name = "Untitled";
    std::string startupScene = "scenes/main.scene.json"; // relative to assets/
    ProjectSettings settings;
    /// The game's controls: {"input": {"jump": ["space", "pad_a"], "forward": ["w", "up", "pad_ly-"]}}.
    InputMap input;
    /// Plugins turned on or off for this project (project.json "plugins"); others follow their
    /// descriptor's enabledByDefault (engine/plugin/Plugins.hpp).
    std::map<std::string, bool> plugins;
    /// The editor's radial quick menu (hold Space in the viewport): Project Settings > Quick Menu.
    QuickMenu quickMenu = QuickMenu::defaults();

    [[nodiscard]] std::filesystem::path file() const { return root / kFileName; }
    [[nodiscard]] std::filesystem::path assets() const { return root / "assets"; }
    [[nodiscard]] std::filesystem::path scratch() const { return root / ".engine"; }
    [[nodiscard]] std::filesystem::path startupScenePath() const { return assets() / startupScene; }

    /// `path` may be the project folder or its project.json.
    [[nodiscard]] static std::optional<Project> load(const std::filesystem::path& path, std::string* error = nullptr);
    bool save(std::string* error = nullptr) const;

    /// New project folder with project.json, the standard asset folders and a .gitignore.
    /// Fails if `root` already contains a project.
    [[nodiscard]] static std::optional<Project> create(const std::filesystem::path& root, std::string name,
                                                       std::string* error = nullptr);

    /// The standard folders under assets/.
    static constexpr const char* kAssetFolders[] = {"scenes", "scripts", "prefabs", "models", "textures", "audio"};
};

} // namespace eng
