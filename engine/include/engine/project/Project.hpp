#pragma once
#include <filesystem>
#include <optional>
#include <string>

#include "engine/render/Lighting.hpp"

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
struct ProjectSettings {
    // Simulation: how often things update, independent of the frame rate.
    int physicsRate = 60;    // physics steps per second
    int physicsSubSteps = 4; // solver sub-steps per physics step (more = stiffer stacks, slower)
    int scriptRate = 60;     // script ticks per second (`when tick`, deltaTime)
    // Rendering
    float renderScale = 1.0f; // 3D view resolution as a fraction of the window (0.5 = half: faster, softer)
    int maxFps = 0;           // 0 = unlimited
    bool vsync = false;
    // The shipped game's window
    int windowWidth = 1280, windowHeight = 720;
    bool fullscreen = false;
    bool msaa = true;
    // Lighting: the illumination method and its settings
    LightingSettings lighting;
};

struct Project {
    static constexpr const char* kFileName = "project.json";
    static constexpr int kFormat = 1;

    std::filesystem::path root; // the folder holding project.json
    std::string name = "Untitled";
    std::string startupScene = "scenes/main.scene.json"; // relative to assets/
    ProjectSettings settings;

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
