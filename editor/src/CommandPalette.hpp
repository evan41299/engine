#pragma once
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace editor {

/// One thing the palette can do: run an action, select an entity, open an asset or a settings page.
struct PaletteItem {
    enum Kind { Action, Entity, Asset, Setting };
    Kind kind = Action;
    std::string label;          // what's matched and shown
    std::string detail;         // shown dimmed after it (a path, a shortcut's context)
    std::string shortcut;       // shown at the right
    std::function<void()> run;
    bool enabled = true;
};

/// How well `query` matches `text`, ignoring case: every query character in order (a subsequence),
/// scored up for matches at word starts and runs of consecutive characters, down for a long text.
/// -1: no match. An empty query matches everything with 0.
[[nodiscard]] int fuzzyScore(std::string_view text, std::string_view query);

/// Ctrl+P: one search box for everything. Type to filter (fuzzy), Up/Down to move, Enter to run,
/// Esc to close. Prefixes narrow it: ">" actions, "@" entities, "/" assets, "#" settings pages.
class CommandPalette {
public:
    /// `prefix` starts the search narrowed: "/" assets (Ctrl+P, Unreal's Open Asset), "@" entities...
    void open(std::string prefix = {}) { opening_ = true, prefix_ = std::move(prefix); }
    [[nodiscard]] bool isOpen() const noexcept { return open_; }
    /// Each frame. `collect` lists everything when it opens (kept while it's open).
    void draw(const std::function<void(std::vector<PaletteItem>&)>& collect);

    /// The best matches for `query`, best first (up to `limit`): what draw() lists.
    [[nodiscard]] static std::vector<const PaletteItem*> filter(const std::vector<PaletteItem>& items, std::string_view query, size_t limit = 60);

private:
    bool opening_ = false, open_ = false;
    std::string query_, prefix_;
    int cursor_ = 0;
    std::vector<PaletteItem> items_;
};

} // namespace editor
