#pragma once
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "EditorMode.hpp"

struct EditorContext;
namespace eng {
struct ProjectSettings;
}

/// What a plugin's editor module adds to the editor. Register from its Module::startup(), remove in
/// shutdown(); the editor picks the changes up on its next frame.
///
///     editor::extensions::addPanel({"Terrain", [](EditorContext& ctx, bool* open) { ... }});
///     editor::extensions::addWorldSettingsSection({"Terrain", [](EditorContext& ctx) { ... }});
///     editor::extensions::addTicker({"Web Edit", [](EditorContext& ctx) { ... }}); // every frame
///
/// Panels are dockable windows listed in the Window menu (their open state is remembered by name).
/// Inside them, use the editor's own pieces: ctx.scene, ctx.actions->commit() for undo, ui:: number
/// fields (ui/NumberFields.hpp), editor::assetField (AssetPicker.hpp).
namespace editor::extensions {

struct Panel {
    std::string name;                                    // window title and Window menu entry
    std::function<void(EditorContext&, bool* open)> draw; // call ImGui::Begin(name.c_str(), open) yourself
    bool openByDefault = false;
};
void addPanel(Panel panel);
void removePanel(std::string_view name);
[[nodiscard]] const std::vector<Panel>& panels();

/// A collapsible section in World Settings (the level's settings).
struct WorldSettingsSection {
    std::string name;
    std::function<void(EditorContext&)> draw; // inside the section; commit undo steps yourself
};
void addWorldSettingsSection(WorldSettingsSection section);
void removeWorldSettingsSection(std::string_view name);
[[nodiscard]] const std::vector<WorldSettingsSection>& worldSettingsSections();

/// Something run once a frame on the main thread, whatever's open (a server handing its requests to
/// the editor, say): it may use ctx's scene and scripts like a panel does.
struct Ticker {
    std::string name;
    std::function<void(EditorContext&)> tick;
};
void addTicker(Ticker ticker);
void removeTicker(std::string_view name);
[[nodiscard]] const std::vector<Ticker>& tickers();

/// Opens an asset type the editor doesn't know (by its name's ending) when it's double-clicked in the Content Browser.
struct AssetOpener {
    std::string suffix; // ".fracture.json"
    std::function<void(EditorContext&, const std::string& key)> open;
};
void addAssetOpener(AssetOpener opener);
void removeAssetOpener(std::string_view suffix);
/// The opener for `key`, if a plugin registered one.
[[nodiscard]] const AssetOpener* assetOpener(std::string_view key);

/// A page in Project Settings (a plugin's own project-wide settings: keep them in settings.plugins[<plugin>]).
struct ProjectSettingsPage {
    std::string group;    // heading on the left ("Physics", "Rendering", or the plugin's own)
    std::string name;     // the page
    std::string keywords; // more words the search finds it by
    std::function<bool(eng::ProjectSettings&, EditorContext&)> draw; // true when an edit finished (the project is saved)
};
void addProjectSettingsPage(ProjectSettingsPage page);
void removeProjectSettingsPage(std::string_view name);
[[nodiscard]] const std::vector<ProjectSettingsPage>& projectSettingsPages();
/// Changes on every add/remove (the Project Settings window rebuilds its list).
[[nodiscard]] uint64_t projectSettingsGeneration();

/// An editor mode (EditorMode.hpp): in the toolbar's Mode menu, and Shift+slot switches to it (Unreal's
/// numbers: 1 Selection, 2 Landscape, 3 Foliage, 4 Mesh Paint, 5 Modeling...). One mode per slot; the
/// mode is made when switched to and destroyed when left.
struct Mode {
    std::string name;
    int slot = 0; // 1..9
    std::string tip;
    std::function<std::unique_ptr<EditorMode>()> make;
};
void addMode(Mode mode);
void removeMode(std::string_view name);
/// In slot order.
[[nodiscard]] const std::vector<Mode>& modes();

} // namespace editor::extensions
