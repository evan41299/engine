#pragma once
#include <functional>
#include <span>
#include <string>

namespace editor {

/// One category of a settings window (Project Settings, later Editor Preferences).
struct SettingsPage {
    const char* group;          // heading it's listed under on the left ("Project", "Game", "Rendering")
    const char* name;           // also what the selection is remembered by
    const char* keywords;       // more words the search finds it by: the names of its settings
    std::function<bool()> draw; // the page's widgets; true when an edit finished (save now)
};

/// Unreal-style layout: grouped categories on the left with a search box, the selected one on the
/// right (scrolling on its own); a draggable splitter between. `selected` is a page name (persist it:
/// an unknown one selects the first page). `search` narrows the list; a selected page the search
/// hides gives way to the first match. Returns what the shown page's draw returned.
bool settingsPages(const char* id, std::span<const SettingsPage> pages, std::string& selected, std::string& search);

} // namespace editor
