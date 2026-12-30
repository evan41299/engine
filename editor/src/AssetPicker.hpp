#pragma once
#include <functional>
#include <span>
#include <string>
#include <string_view>

#include "Assets.hpp"

namespace eng {
class AssetManager;
}

/// Picking an asset for a slot (a material's texture, a mesh's model, a script...): a field showing the
/// current one that opens a searchable list of every matching asset in the project, and optionally the
/// engine's content too (like Unreal's asset pickers). Drag and drop from the Content Browser works on
/// the same field.
namespace editor {

struct AssetQuery {
    std::span<const AssetKind> kinds;            // what fits the slot
    bool engineContent = true;                   // the engine's own content can be offered (behind a toggle)
    bool engineAlways = false;                   // ...and is listed whatever the toggle says (master materials)
    std::span<const std::string_view> extras{};  // non-file choices listed first, e.g. "builtin:cube"
    const char* none = nullptr;                  // offer a choice that clears the slot, labelled this
    std::string_view under{};                    // only keys under this folder (e.g. "scripts/")
    std::string_view suffix{};                   // only names ending so (e.g. ".fracture.json": a kind of Other file)
};

/// A read-only field showing `shown` (or `key`, or `query.none` when empty) that opens the picker when
/// clicked, then `label` after it. Returns true when `key` changed (picked, cleared or dropped).
bool assetField(const char* label, std::string& key, const AssetQuery& query, eng::AssetManager& assets, std::string_view shown = {});

/// The picker on its own, for slots drawn another way (a texture thumbnail): ImGui::OpenPopup(popupId)
/// from your widget, then call this every frame. Returns true when `key` changed.
bool assetPickerPopup(const char* popupId, std::string& key, const AssetQuery& query, eng::AssetManager& assets);

/// Accepts an asset dragged onto the last item if it fits `query`; returns its key, or empty.
[[nodiscard]] std::string acceptAssetDrop(const AssetQuery& query);

/// Unreal's "Browse to Asset": where the editor shows an asset in the Content Browser (bound by the
/// editor; unbound, nothing happens). browseTo ignores keys that aren't files (builtin:...).
void bindBrowseTo(std::function<void(const std::string& key)> browse);
void browseTo(const std::string& key);
/// A small magnifier button that browses to `key` (asset fields and asset editors draw it).
bool browseButton(const std::string& key, const char* id = "##browse");
/// Ctrl+B with the current window (or one inside it) focused: browse to what it edits.
/// `typing`: also while a text field has the keyboard (the code editor).
[[nodiscard]] bool browseKeyPressed(bool typing = false);

/// Where the "Engine content" toggle lives (a saved editor preference); default: a session-only flag.
void bindEngineContentToggle(bool* showEngineContent);

} // namespace editor
