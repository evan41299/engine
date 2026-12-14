#pragma once
#include <array>
#include <filesystem>
#include <string>
#include <vector>

/// The editor's UI state that outlives a session: which panels are open, editor preferences,
/// the dock layout (ImGui's .ini, kept in ~/.config/engine-editor/) and named layouts you can
/// save and switch between. Panel visibility travels with a saved layout; preferences don't.
///
/// Create after the ImGui context exists and before the first frame; destroy before ImGui shuts down.
class Workspace {
public:
    enum Panel { Viewport, Hierarchy, Inspector, Console, Stats, ContentBrowser, PanelCount };

    struct Prefs {
        bool customTitleBar = true;
        bool gameCamera = true; // Play looks through the scene's camera
        bool gizmoWorld = false;
        bool showGizmos = true; // G: grid, helpers, selection outline and transform gizmo
        bool snap = false;      // Ctrl inverts
        float snapMove = 0.5f, snapRotate = 15.0f, snapScale = 0.1f;
        bool operator==(const Prefs&) const = default;
    };

    Workspace();
    ~Workspace();
    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;

    [[nodiscard]] bool* open(Panel p) noexcept { return &open_[p]; }

    /// Recently opened project folders, most recent first.
    [[nodiscard]] const std::vector<std::string>& recentProjects() const noexcept { return recent_; }
    void addRecentProject(const std::string& folder);
    void removeRecentProject(const std::string& folder);
    [[nodiscard]] Prefs& prefs() noexcept { return prefs_; }

    /// Window title used for docking: ImGui::Begin must use exactly this string.
    static constexpr std::array<const char*, PanelCount> kWindow{"Viewport", "Hierarchy", "Inspector",
                                                                 "###Console", "Stats", "Content Browser"};
    static constexpr std::array<const char*, PanelCount> kLabel{"Viewport", "Hierarchy", "Inspector",
                                                                "Console", "Stats", "Content Browser"};

    /// Applies a pending layout switch. Must run before ImGui::NewFrame (Layer::onBeforeImGui).
    void beforeFrame();
    /// The main dockspace (fills what the menu and tool bars leave); builds the default layout when due.
    void dockSpace();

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

    std::array<bool, PanelCount> open_{true, true, true, true, true, true};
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
