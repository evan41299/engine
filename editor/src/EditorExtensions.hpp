#pragma once
#include <functional>
#include <string>
#include <string_view>
#include <vector>

struct EditorContext;

/// What a plugin's editor module adds to the editor. Register from its Module::startup(), remove in
/// shutdown(); the editor picks the changes up on its next frame.
///
///     editor::extensions::addPanel({"Terrain", [](EditorContext& ctx, bool* open) { ... }});
///     editor::extensions::addWorldSettingsSection({"Terrain", [](EditorContext& ctx) { ... }});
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

} // namespace editor::extensions
