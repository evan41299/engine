#pragma once
#include <future>
#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include <engine/core/Events.hpp>
#include <engine/core/Layer.hpp>
#include <engine/game/GameSession.hpp>
#include <engine/game/Registry.hpp>
#include <engine/project/Project.hpp>
#include <engine/render/GameView.hpp>
#include <engine/render/RenderPipeline.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/script/ScriptSystem.hpp>

#include "EditActions.hpp"
#include "EditorMode.hpp"
#include "paint/PixelEditor.hpp"
#include "sequencer/Sequencer.hpp"
#include "EditorCamera.hpp"
#include "CoopCard.hpp"
#include "CoopHistory.hpp"
#include "EditorGamepad.hpp"
#include "PadModes.hpp"
#include <engine/ui/ConsoleWindow.hpp>
#include "PoseEditing.hpp"
#include "SplineEditing.hpp"
#include "ViewportTools.hpp"
#include "WindowChrome.hpp"
#include "Workspace.hpp"
#include "panels/CodeEditor.hpp"
#include "PrefabEditor.hpp"
#include "RenderSettingsUI.hpp"
#include "SettingsPages.hpp"
#include "CommandPalette.hpp"
#include "PlayChanges.hpp"
#include "Packager.hpp"
#include "panels/MaterialPanel.hpp"
#include "ParticleSystemEditor.hpp"
#include <engine/render/ShaderWarmup.hpp>
#include "panels/ProfilerPanel.hpp"
#include "panels/ContentBrowser.hpp"
#include "panels/SettingsPanel.hpp"
#include "panels/Panels.hpp"
#include "quickmenu/PlacementTool.hpp"
#include "quickmenu/RadialMenu.hpp"

namespace eng { class Application; }

/// A view mode's keyboard shortcut (Unreal's Alt+number), or null.
const char* viewModeShortcut(eng::ViewMode m);

class EditorLayer final : public eng::Layer {
public:
    /// `project`: a project folder or project.json to open; otherwise the most recent one, else Demo.
    explicit EditorLayer(std::optional<std::filesystem::path> project = std::nullopt) : requested_(std::move(project)) {}

    void onAttach(eng::Application& app) override;
    void onDetach() override;
    void onFixedUpdate(float dt) override;
    void onUpdate(float dt) override;
    void onRender(float alpha) override;
    void onBeforeImGui() override;
    void onImGui() override;

private:
    // projects and scene files
    bool openProject(const std::filesystem::path& path);

    /// Logs asset names that break on another OS (bad characters, case-only clashes, long paths).
    static void reportNonPortableNames(const std::filesystem::path& assets);
    /// Is this project's code/ the one compiled in? (warns on open when it isn't)
    [[nodiscard]] bool gameCodeBuiltIn() const;
    void reportGameCode() const;
    void openScene(const std::filesystem::path& file); // asks about unsaved changes first
    void loadScene(const std::filesystem::path& file); // doesn't
    void newScene();
    void buildDemoScene();
    void save();
    void saveAs(const std::string& name);
    void reload();
    void placeAsset(const std::string& asset, Vector3 at);
    void onFileDropped(const eng::FileDropped& e);
    void openCode(const std::filesystem::path& file, int line);
    void openExternally(const std::filesystem::path& file, int line, const std::string& command);
    /// Runs `then` now, or after asking to save if there are unsaved changes (the scene, and with
    /// `scripts` also open code tabs: for quitting and switching projects).
    void guard(std::function<void()> then, bool scripts = false);
    [[nodiscard]] std::string sceneLabel() const;

    // play mode
    void play(const eng::PlayStart& how = {});
    void stop();
    [[nodiscard]] bool playing() const { return scene_->simulating(); }
    [[nodiscard]] bool uiMayIdle() const override;

    // input
    void shortcuts();
    void requestClose();

    // UI
    void menuBar();
    void fileMenu();
    void toolBar();
    void popups();
    void drawViewport();
    void viewportDrop(Vector2 origin);
    void drawGizmo(Vector2 origin, Vector2 size);
    [[nodiscard]] entt::entity hitTest(Vector2 local) const; // entity under a viewport point
    viewport::Picker picker_;
    SplineEditing splines_; // the selected entity's spline points in the viewport
    PoseEditing pose_;      // the selected character's bones (the Sequencer's Pose tools)

    // ---- editor modes (EditorMode.hpp): the toolbar's Mode menu, Shift+1..9 ----
    void setMode(std::string_view name);
    void modeMenu();
    [[nodiscard]] editor::EditorMode& mode() noexcept { return *mode_; }
    std::string modeName_ = "Selection";
    std::string modeBeforePlay_;
    std::string pendingMode_;
    editor::Sequencer sequencer_;             // Window > Sequencer
    editor::PixelEditor pixel_;               // Window > Pixel Editor (Paint mode brings it forward)                 // ctx.setMode: switched at the start of the next frame              // Play switches to Selection; Stop comes back
    // Ctrl+M: a searchable list of materials for the selected meshes (any mode)
    void materialPicker();
    bool materialPick_ = false;
    bool keymapOpen_ = false; // Edit > Keyboard Shortcuts
    std::string materialKey_;
    std::unique_ptr<editor::EditorMode> mode_ = std::make_unique<editor::EditorMode>();

    // ---- the quick menu (hold Space in the viewport) and placing by pointing: EditorQuickMenu.cpp ----
    /// Space held / tapped, the wheel, and placement, inside the viewport window. True while it has the mouse.
    bool quickMenuFrame(ImVec2 min, ImVec2 size, bool imageHovered);
    /// Runs a quick menu item's Swag (or any editor command): one undo step unless it starts a placement.
    void runEditorCommand(const std::string& command, const std::string& label, quickmenu::PlacementTool* into = nullptr);
    /// The `editor` device commands see (place, selection, snap...).
    [[nodiscard]] const std::vector<eng::CommandDevice>& editorDevices();
    /// What placement puts in the level for an asset (a blockout shape, a prefab's root, a model).
    entt::entity spawnForPlacement(eng::Scene& scene, const quickmenu::PlacementRequest& request);
    /// The wheel's sections from Project Settings > Quick Menu (hidden ones out, folder prefabs in).
    void buildQuickMenu();
    struct QuickItem {
        std::string label, command;
    };
    /// The same into any wheel (a co-op member's), with a Co-op section (simulate, play, restart, leave) when `coop`.
    void buildQuickMenu(quickmenu::RadialMenu& radial, std::vector<std::vector<QuickItem>>& items, ImVec2 at,
                        std::optional<quickmenu::Choice> last, bool coop);
    [[nodiscard]] bool quickMenuBusy() const { return radial_.isOpen() || placement_.active(); }
    void gamepad(float dt); // EditorGamepad's controls: outside Play, and editing while playing (Share)
    void setPadEditing(bool on);
    bool padEditing_ = false, padFast_ = false, gameCamBeforePadEdit_ = true;
    EditorGamepad pad_;
    bool padMenu_ = false; // the wheel was opened with LT: the stick points, RT chooses
    bool menuSticky_ = false, menuKeys_ = false; // Space let go without pointing: stays open, click chooses; arrows/digits were used
    ImVec2 padCursor_{};

    quickmenu::RadialMenu radial_;
    quickmenu::PlacementTool placement_{[this](eng::Scene& s, const quickmenu::PlacementRequest& r) { return spawnForPlacement(s, r); }};
    quickmenu::PlacementTool* placeInto_ = &placement_; // where editor.place puts what it starts (a co-op member's tool)

    // ---- running the level (simulate / play / restart / co-op), asked for by commands, the console, menus ----
    enum class RunRequest : uint8_t { None, Simulate, Play, Stop, Restart, CoopOn, CoopOff };
    RunRequest runRequest_ = RunRequest::None;
    enum class RunMode : uint8_t { Play, Simulate, CoopPlay };
    RunMode runMode_ = RunMode::Play; // how the current (or last) run started: Restart does it again
    void applyRunRequest();
    void simulate();   // Play with nobody in it
    void restart();    // stop, then the same again

    // ---- the console (` key): engine/core/Console.hpp; the editor's commands in EditorCoop.cpp ----
    eng::ConsoleWindow console_;
    void registerConsole();

    // ---- co-op editing (F8): EditorCoop.cpp ----
    /// One person with a controller: their own camera, cursor (the middle of their view), wheel and placement.
    struct CoopMember {
        explicit CoopMember(quickmenu::PlacementTool::Spawner spawner) : placement(std::move(spawner)) {}
        int pad = 0;
        Color color{};
        EditorCamera camera;
        EditorGamepad input;
        quickmenu::RadialMenu radial;
        std::vector<std::vector<QuickItem>> items;
        std::optional<quickmenu::Choice> lastChoice;
        std::string lastCommand, lastLabel;
        quickmenu::PlacementTool placement;
        ImVec2 menuCursor{};
        float sprint = 0.0f;           // how long the left stick has been pushed all the way (flies fast)
        int player = -1;               // their player in the running game (-1: editing)
        float aHeld = -1.0f;           // A held on nothing in hand: seconds (tap: the part, hold: the whole thing)
        float bHeld = 0.0f;            // B held on nothing in hand: deletes what they aim at (holdToDelete)
        quickmenu::PadPlaceA placeA;   // placing: A held: into the air
        editor::PadModes modes;        // their controller edit mode (R3: the wheel)
        bool fast = false;             // L3: fast flying
        float backHeld = -1.0f;        // Back down this long: a tap frames their pick, held pings
        eng::EntityId selected;        // A picked it (a box in their colour): A again moves it, X duplicates, Y edits, B lets go
        ImVec2 viewOrigin{};           // their view's top left on screen (this frame)
        editor::CoopCard card;         // Y: the tweak card
        std::string grabBefore;        // what they adopted, as it was (their undo step)
        int view = 0;                  // Up: render mode (kCoopViews)
        bool clean = false;            // Down: no grid, helpers or boxes in their view
        std::string toast;             // a short note in their view ("Undo: Crate", "P2 has it")
        double toastUntil = 0.0;
        void say(std::string text) { toast = std::move(text), toastUntil = GetTime() + 1.8; }
    };
    struct CoopPing {
        Vector3 at{};
        Color color{};
        int pad = 0;
        double until = 0.0;
    };
    bool coop_ = false, coopBorderless_ = false;
    std::vector<std::unique_ptr<CoopMember>> coopMembers_;
    editor::CoopHistory coopHistory_; // undo per member; Simulate edits stick
    std::vector<CoopPing> coopPings_;
    [[nodiscard]] int coopHolder(eng::EntityId id, const CoopMember* except = nullptr) const; // the pad holding it (grabbed / card), or -1
    void coopIdle(CoopMember& m, ImVec2 viewSize);    // flying about: A grab, Y card, RT again, D-pad undo / redo / view / clean, R3 ping
    bool coopCard(CoopMember& m, ImVec2 viewSize);
    /// Under their cursor: the part itself, or (whole) its topmost parent.
    [[nodiscard]] entt::entity coopPointedAt(const CoopMember& m, ImVec2 viewSize, bool whole) const;
    static constexpr float kCoopHoldWhole = 0.35f; // A held this long: grab the whole thing
    /// B held to delete: counts `held` up while `down` (drawing a filling ring at `at`), true once it's full; then
    /// nothing until let go (held < 0).
    static bool holdToDelete(float& held, bool down, float dt, ImDrawList& dl, ImVec2 at, ImU32 color);
    /// X: a copy of `e` (its subtree), put right beside it along the level axis nearest the view's right (by its
    /// width: a row of walls, X X X). Not committed.
    entt::entity duplicateBeside(entt::entity e, const Camera3D& view);
    float padAHeld_ = -1.0f; // solo pad: A held (tap: the part, hold: the whole thing)
    float padBHeld_ = 0.0f;  // solo pad: B held (deletes what's aimed at)
    quickmenu::PadPlaceA padPlaceA_; // solo pad, placing: A held: into the air
    editor::PadModes padModes_;      // solo pad: the controller edit mode (R3: the wheel)
    /// The solo pad's or a co-op member's mode target: what it works on, through the editor's undo or theirs.
    void framePick(EditorCamera& camera, entt::entity e); // Back: fly to it and look at it
    std::string padToast_;   // solo pad: a short note at the crosshair ("Deleted Crate", "Undo")
    double padToastUntil_ = 0.0;                     // the card has their controller this frame (false once it closes)
    void coopCloseCard(CoopMember& m, bool remove = false);
    void coopFinish(CoopMember& m);
    void coopPlay(CoopMember& m);  // into the game: a fresh start if nobody's playing, else they join the running world
    void coopLeave(CoopMember& m); // back to editing; the last one out ends the run (the next Play starts fresh)
    int runPad_ = -1;              // the member whose quick menu asked for a run request                   // card closed (step recorded), placement cancelled
    void coopBackup();
    /// The selection's MeshRenderer pivot: "center", "bottom", "top", "reset" or "set x y z" (model
    /// space). Meshes and children stay where they are. Returns how many changed (0: `why` says).
    int setPivot(std::string_view where, std::string* why = nullptr);                                // the level into <project>/Backups/<Level>_<date>_<time>.scene.json
    void setCoop(bool on);
    void coopUpdate(float dt);   // instead of gamepad(): members come and go, fly
    bool coopRender(float blend); // instead of the editor's view: one per member (false: draw as usual)
    void coopImGui();             // instead of the panels: the views full window, cursors, wheels, placing
    std::vector<std::vector<QuickItem>> quickItems_; // per wheel section, what each item runs
    std::optional<quickmenu::Choice> lastChoice_;
    std::string lastCommand_, lastLabel_;           // tap Space: again
    std::string pendingLabel_;                      // the label of the command being run (placement's hint)
    bool spaceHeld_ = false;
    double spaceDownAt_ = 0.0;
    ImVec2 spaceDownMouse_{};
    std::vector<eng::CommandDevice> editorDevices_;
    void focusSelection();  // F: the camera frames everything selected
    [[nodiscard]] eng::ViewOptions viewOptions() const;         // the View Mode and Show menus' choices
    [[nodiscard]] viewport::OverlayFlags overlayFlags() const;  // the editor part of Show
    bool viewMenus();                                           // draws them (top-left of the viewport)
    void toggleDebugOverlay();                                  // Shift+F2
    // File > Package Game (PackageWindow.cpp)
    void drawPackageWindow();
    void checkPackageTools(); // runs detectTools in the background
    [[nodiscard]] editor::PackageSettings packageSettings() const;
    bool packageOpen_ = false;
    editor::Packager packager_;
    std::future<editor::Toolchain> toolsCheck_;
    std::optional<editor::Toolchain> tools_;
    size_t packageLogSeen_ = 0;
    void selectAll();       // Ctrl+A
    void renameSelection(); // F2: a name field in the Hierarchy
    void dropSelection();   // End: onto the surface below
    editor::CommandPalette palette_; // Ctrl+Shift+A (Ctrl+P: assets only)
    bool fullscreen_ = false;         // F11 / Ctrl+F: the viewport fills the screen
    static constexpr const char* kFullscreenViewport = "Viewport (fullscreen)###FullscreenViewport";
    void setFullscreen(bool on);
    static bool hoveredWindowIs(const char* name);
    void paletteItems(std::vector<editor::PaletteItem>& out); // EditorPalette.cpp
    bool gizmoHot_ = false, boxSelecting_ = false;
    bool gizmosAuto_ = false;           // gizmos are showing because a click picked something (a click on nothing hides them)
    editor::PlayChanges playChanges_;   // edits made during Play
    void keepPlayChanges(bool keep);    // the Stop prompt's answer // last frame: the mouse is the gizmo's / a selection box's
    void drawStats();
    [[nodiscard]] std::string windowTitle() const;

    std::optional<std::filesystem::path> requested_;
    eng::Application* app_ = nullptr;
    eng::Project project_;
    // Project Settings' own undo (Ctrl+Z / Ctrl+Y with the window focused): what they were before each finished edit.
    struct SettingsState {
        eng::ProjectSettings settings;
        eng::InputMap input;
        eng::QuickMenu quickMenu;
    };
    std::vector<SettingsState> settingsUndo_, settingsRedo_;
    std::optional<SettingsState> settingsSaved_; // as last saved (the "before" of the next edit)
    [[nodiscard]] SettingsState settingsState() const { return {project_.settings, project_.input, project_.quickMenu}; }
    bool undoSettings(bool redo); // false: nothing to undo
    std::unique_ptr<eng::Scene> scene_;
    std::unique_ptr<eng::ScriptSystem> scripts_;
    std::unique_ptr<EditorContext> ctx_;
    std::unique_ptr<EditActions> actions_;
    std::unique_ptr<Workspace> workspace_;
    std::unique_ptr<eng::RenderPipeline> pipeline_;
    ContentBrowser browser_;
    CodeEditor code_;
    SettingsPanel settings_;
    MaterialPanel material_;
    editor::ParticleSystemEditor effects_;
    eng::ShaderWarmup warm_; // the open level's shaders, compiled behind an overlay as it opens
    void shaderOverlay();
    RenderSettingsUI renderSettings_;
    std::vector<editor::SettingsPage> settingsPages_; // Project Settings' categories (built on first open)
    uint64_t settingsPagesGeneration_ = 0;
    std::string settingsSearch_;
    ProfilerPanel profiler_;
    // Profiler > What's slow?: each rendering feature off in turn, timed (EditorBench.cpp).
    struct BenchCase {
        std::string name;
        std::function<void(Workspace::Prefs&, eng::ProjectSettings&)> change;
    };
    struct BenchRun {
        std::vector<BenchCase> cases;
        size_t at = 0;
        int frames = 0;
        uint64_t from = 0;
        Workspace::Prefs prefs;
        bool running = false;
    } bench_;
    void startBench();
    void benchTick();
    void benchApply(const BenchCase& c);
    std::unique_ptr<PrefabEditor> prefab_; // needs the Application: made in onAttach
    WindowChrome chrome_;

    EditorCamera camera_;
    std::optional<std::pair<Vector3, Vector3>> pilotPose_; // the piloted camera's position, forward as last synced
    void pilot(entt::entity e);
    [[nodiscard]] std::string selectedAssetKey() const; // Ctrl+B from the viewport / Hierarchy
    [[nodiscard]] static bool focusedWindowIs(const char* name);
    void updatePilot();
    [[nodiscard]] float viewportAspect() const noexcept;
    Camera3D renderCam_{}; // what the viewport shows this frame (editor or game camera)
    bool gameCamActive_ = false;

    Texture2D viewportImage_{}; // what the viewport shows this frame (owned by pipeline_)
    int viewportW_ = 0, viewportH_ = 0;
    bool viewportHovered_ = false;
    int gizmoOp_ = 0;
    double skyClockAtPlay_ = 0.0;
    bool mouseCaptured_ = false, focusViewport_ = false;
    std::unique_ptr<eng::GameSession> session_; // Play: tick order, local players joining
    std::unique_ptr<eng::GameView> gameView_;   // Play through the game's cameras: one view or a split screen
    /// Selecting, gizmos and selection boxes: in edit mode, and in Play once the mouse is freed (Shift+F1).
    [[nodiscard]] bool editingView() const noexcept { return !playing() || !mouseCaptured_; }
    void applyProjectSettings();
    /// Starts and stops plugins' modules to match the project (project.json "plugins").
    void applyPlugins();
    void drawProjectSettings();
    void buildSettingsPages();
    void setMouseCaptured(bool on); // ImGuizmo::OPERATION (kept as int: ImGuizmo stays out of this header)

    bool paused_ = false;
    bool stepOnce_ = false;

    std::string snapshot_;               // scene state captured on Play, restored on Stop
    std::filesystem::path scenePath_;    // empty = untitled
    std::function<void()> afterSave_;    // continuation waiting on the unsaved-changes prompt
    bool guardScripts_ = false;          // that prompt also covers unsaved code tabs

    // popups (opened from menus; drawn in popups())
    enum class Popup { None, Discard, SaveAs, NewProject, OpenProject, ProjectSettings, KeepPlayChanges };
    Popup openPopup_ = Popup::None;
    std::array<char, 256> text1_{}, text2_{};
    std::string popupError_;

    std::string osTitle_;
};
