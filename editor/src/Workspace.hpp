#pragma once
#include <array>
#include <map>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

/// The editor's UI state that outlives a session: which panels are open, editor preferences,
/// the dock layout (ImGui's .ini, kept in ~/.config/engine-editor/) and named layouts you can
/// save and switch between. Panel visibility travels with a saved layout; preferences don't.
///
/// Create after the ImGui context exists and before the first frame; destroy before ImGui shuts down.
class Workspace {
public:
    enum Panel { Viewport, Hierarchy, Inspector, Console, Stats, ContentBrowser, Code, Settings, Material, WorldSettings, Prefab, ProjectSettings, Profiler, Plugins, PanelCount };

    struct Prefs {
        bool customTitleBar = true;
        bool gameCamera = true; // Play looks through the scene's camera
        bool gizmoWorld = false;
        bool showGizmos = true; // G: grid, helpers, selection boxes and transform gizmo
        // The viewport's View Mode and Show menus (eng::ViewOptions + editor overlays).
        std::string viewMode = "Lit"; // by name: stays right if modes are added
        bool showStaticMeshes = true, showMovableMeshes = true;
        bool showSky = true, showFog = true, showShadows = true, showGI = true, showContactShadows = true, showReflections = true,
             showPostProcessing = true, showWeather = true, showSnowCaps = true;
        bool showGrid = true, showHelpers = true, showCameraArms = true, showSelection = true, showCollision = false, showBounds = false;
        bool showPartition = false; // the world partition's cells (red: put away right now, during Play)
        bool debugOverlay = false;       // Shift+F2: debug drawing, "Debug only" meshes, collision during Play
        std::string hiddenDebugChannels; // "ai,physics": debug drawing channels left out
        // Package Game (this machine's build tools; empty = the platform's default)
        std::string packageCMake, packageGenerator, packageCompiler, packageOutput, packageEngineSource;
        bool packageShipping = true;
        bool snap = false;      // Ctrl inverts
        bool padSnap = true;    // placing with a controller (solo and co-op): its own snap, on unless turned off in the quick menu
        float snapMove = 0.5f, snapRotate = 15.0f, snapScale = 0.1f;

        // Scripts & Code
        bool builtInCodeEditor = true; // else open scripts/shaders with externalEditor
        std::string externalEditor;    // command with {file} and {line}; empty = the system's default app
        bool cppBuiltIn = true;        // C++ (the engine's, from a Swag header's link) in the built-in editor, else cppEditor
        std::string cppEditor;         // like externalEditor, for C++ (Rider, CLion, Visual Studio, VS Code)
        float codeFontSize = 0.0f;     // 0 = UI size
        float codeTabSize = 4.0f;
        float browserZoom = 76.0f;     // Content Browser tile size
        bool captureMouse = true;      // Play focuses the viewport and hides the mouse (Esc stops)
        bool codeWhitespace = false;
        bool codeMiniMap = true;
        bool codeLight = false;
        bool pickerEngineContent = false; // asset pickers also list the engine's own content
        std::string settingsPage;          // Project Settings' selected category
        float maxFps = 0;                  // the editor's own frame cap (0 = none; the game's is in Project Settings)
        float uiIdleRate = 30;             // UI rebuilds a second while nothing's touched (0 = every frame)
        float sequencerNewKeys = 0;        // the Sequencer's interpolation for a new track's keys (seq::Interp)
        bool operator==(const Prefs&) const = default;
    };

    Workspace();
    ~Workspace();
    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;

    [[nodiscard]] bool* open(Panel p) noexcept { return &open_[p]; }
    /// A plugin's panel (EditorExtensions.hpp), by name: remembered like the built-in ones.
    [[nodiscard]] bool* open(const std::string& extensionPanel, bool byDefault = false) {
        return &extraOpen_.try_emplace(extensionPanel, byDefault).first->second;
    }

    /// Recently opened project folders, most recent first.
    [[nodiscard]] const std::vector<std::string>& recentProjects() const noexcept { return recent_; }
    void addRecentProject(const std::string& folder);
    void removeRecentProject(const std::string& folder);
    [[nodiscard]] Prefs& prefs() noexcept { return prefs_; }

    /// Window title used for docking: ImGui::Begin must use exactly this string.
    static constexpr std::array<const char*, PanelCount> kWindow{"Viewport", "Hierarchy", "Inspector", "###Console",
                                                                 "Stats", "Content Browser", "Code", "Settings", "Material", "World Settings", "###PrefabEditor", "Project Settings",
                                                                 "Profiler", "Plugins"};
    static constexpr std::array<const char*, PanelCount> kLabel{"Viewport", "Hierarchy", "Inspector", "Console",
                                                                "Stats", "Content Browser", "Code", "Settings", "Material", "World Settings", "Prefab Editor", "Project Settings",
                                                                "Profiler", "Plugins"};
    /// Code opens when you open a file, Settings from the Settings menu, Material when you edit one.
    static constexpr std::array<bool, PanelCount> kDefaultOpen{true, true, true, true, true, true, false, false, false, true, false, false, false, false};

    [[nodiscard]] const std::filesystem::path& configDir() const noexcept { return dir_; }

    /// Applies a pending layout switch. Must run before ImGui::NewFrame (Layer::onBeforeImGui).
    void beforeFrame();
    /// The main dockspace (fills what the menu and tool bars leave); builds the default layout when due.
    void dockSpace(bool keepAliveOnly = false); ///< keepAliveOnly: not shown (fullscreen viewport), its layout kept

    /// Contents of the Window and Layout menus.
    void windowMenu();
    void layoutMenu();
    /// Popups opened from the menus (call every frame, outside any menu).
    void popups();

    void resetLayout();
    [[nodiscard]] std::vector<std::string> layouts() const;
    bool saveLayout(const std::string& name);
    void loadLayout(const std::string& name);
    void deleteLayout(const std::string& name);

private:
    void registerSettings();
    void buildDefaultLayout(unsigned int dockId);
    [[nodiscard]] std::filesystem::path layoutFile(const std::string& name) const;

    std::array<bool, PanelCount> open_{kDefaultOpen};
    std::map<std::string, bool> extraOpen_, savedExtraOpen_; // plugins' panels, by name
    std::vector<std::string> recent_;
    static constexpr size_t kMaxRecent = 10;
    Prefs prefs_;
    std::array<bool, PanelCount> savedOpen_{open_}; // last state ImGui was told about
    Prefs savedPrefs_{};

    std::filesystem::path dir_;
    std::string iniPath_; // io.IniFilename points here
    bool needDefaultLayout_ = false;
    std::string pendingLayout_; // .ini text to apply before the next frame
    bool openSavePopup_ = false;
    std::array<char, 64> nameBuf_{};
};
