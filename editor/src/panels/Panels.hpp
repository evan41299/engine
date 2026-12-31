#pragma once
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_set>
#include <utility>

#include <raylib.h>

#include <entt/entity/entity.hpp>

#include <engine/scene/EntityId.hpp>

#include "../Selection.hpp"

namespace eng {
class Scene;
class ScriptSystem;
class MaterialLibrary;
struct ProjectSettings;
} // namespace eng

class EditActions;

/// What every editor panel can see and change. Owned by EditorLayer.
struct EditorContext {
    eng::Scene& scene;
    eng::ScriptSystem& scripts;
    Selection selection;
    entt::entity renaming = entt::null; // F2: the Hierarchy shows a name field for it
    std::filesystem::path prefabDir;
    EditActions* actions = nullptr;

    // Things only the editor layer can do (they may ask about unsaved changes first).
    std::function<void(const std::filesystem::path&)> openScene;
    /// Put a prefab or model (path relative to assets/) into the scene at a world position.
    std::function<void(const std::string& asset, Vector3 at)> placeAsset;
    /// Open a text file in the code editor (or the external one, per Settings); line is 1-based, 0 = keep.
    std::function<void(const std::filesystem::path& file, int line)> openCode;
    /// Show a material instance (or a bare material) in the Material panel.
    std::function<void(const std::string& key)> editMaterial;
    eng::MaterialLibrary* materials = nullptr;
    /// Open a panel by its window name (a plugin's too) and bring it forward.
    std::function<void(const std::string& name)> openPanel;
    /// Open a .prefab.json in the Prefab Editor.
    std::function<void(const std::filesystem::path&)> openPrefab;
    /// The open scene's file (empty while untitled).
    std::function<std::filesystem::path()> scenePath;
    /// Switch editor mode (EditorMode.hpp) by name, at the start of the next frame (safe from inside a mode).
    std::function<void(const std::string& name)> setMode;
    /// Fly the viewport camera to look at a sphere (world space).
    std::function<void(Vector3 center, float radius)> focus;
    /// Pilot a camera entity (Unreal's): the viewport looks through it, with its lens and depth of
    /// field, and flying moves it. entt::null stops. `piloting` is the one piloted now.
    std::function<void(entt::entity)> pilot;
    entt::entity piloting = entt::null;
    /// Hidden in the editor's view, by EntityId value (editor/Hiding.hpp: H, the Hierarchy's eye).
    std::unordered_set<uint64_t> hidden;
    /// Opens a sequence (asset key) in the Sequencer panel.
    std::function<void(const std::string& key)> openSequence;
    /// Opens a particle system (.fx.json) or a cloud effect (.cloud.json), by asset key, in the Particle System editor.
    std::function<void(const std::string& key)> editEffect;
    /// The open project's settings (as saved; null with no project).
    const eng::ProjectSettings* projectSettings = nullptr;
    /// Someone editing the level from outside the editor's window (the Web Edit plugin), as a co-op
    /// player would: their own undo and redo (members from 100 up; pads are 0-3), and hands off what
    /// a controller is holding.

    /// The Console between frames: a tab to bring forward (the menu bar's error counts ask for one),
    /// and how many log errors had been logged when its Log tab was last on screen.
    struct ConsoleState {
        enum Tab { None, Scripts, Log } show = None;
        uint64_t logErrorsSeen = 0;
    } console = {};

    /// 0 editing, 1 simulating, 2 playing (the game's cameras are the view).
    std::function<int()> runState = {};
    /// The viewport shows this camera entity's view (its lens and depth of field) without flying it,
    /// in Edit and Simulate (a VCam); entt::null: the editor's own. Piloting wins while it's on.
    entt::entity lookThrough = entt::null;
    /// What the viewport drew last frame (owned by the editor; valid until the next frame), and its size.
    std::function<Texture2D()> viewportImage = {};
    /// The editor camera's angles (degrees; yaw 0 = looking down -Z, pitch up from the horizon), orbiting
    /// its pivot: Modeling's view keys. Relative: added to the current ones.
    std::function<void(float yaw, float pitch, bool relative)> viewAngles = {};
    struct RemoteEditing {
        std::function<int(eng::EntityId)> holder; ///< the pad holding it (grabbed, its card open), or -1
        /// They changed the entity (already in the level) from `before` (CoopHistory::capture, "" if it was made).
        std::function<void(int member, const std::string& label, eng::EntityId id, const std::string& before)> record;
        std::function<std::string(int member, bool undo)> step;        ///< their last step back (undo) or again: its label, "" for none
        std::function<std::pair<size_t, size_t>(int member)> counts; ///< their undo and redo steps
    } remote = {};
};

namespace panels {

// Each panel is a dockable window; `open` is its visibility (the tab's close button clears it).

/// Entity list: select, create, copy/duplicate/delete, save as prefab.
void hierarchy(EditorContext& ctx, bool* open);

/// Component editors for the selection, plus Add/Remove Component.
void inspector(EditorContext& ctx, bool* open);

// The same, drawn into the current window or child (the prefab editor embeds them).
void hierarchyContents(EditorContext& ctx);
void inspectorContents(EditorContext& ctx);

/// Script prints, warnings and errors (with file:line), and the engine's log.
void console(EditorContext& ctx, bool* open);
/// Menu-bar buttons for unread trouble: "N script errors" and "N log errors" (new since the Log
/// tab was last looked at). Clicking one opens the Console on that tab, scrolled to the first error.
void consoleAlerts(EditorContext& ctx, bool* consoleOpen);

/// The open level's World Settings: sun, sky, fog, exposure, background, gravity (saved in the scene).
void worldSettings(EditorContext& ctx, bool* open);
/// Time-of-day slider with play/pause (World Settings and the viewport toolbar). `compact` = toolbar size.
void skyTime(EditorContext& ctx, bool compact);

} // namespace panels
