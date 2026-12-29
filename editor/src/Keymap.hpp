#pragma once

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

/// The editor's keyboard shortcuts (Unreal's Editor Preferences > Keyboard Shortcuts): every command an id, a category
/// and up to two chords (primary, secondary), its defaults built in. What the user changes is kept per user
/// (<config>/engine-editor/keymap.json, only what differs from the defaults), and the shortcuts, menus and command
/// palette all read it: rebinding a command changes it everywhere. Plugins add their own with add().
namespace editor::keymap {

/// A key (raylib's KEY_*) with modifiers, all of them exact: Ctrl+G isn't G.
struct Chord {
    int key = 0; // 0: none
    bool ctrl = false, shift = false, alt = false;
    [[nodiscard]] bool empty() const noexcept { return key == 0; }
    [[nodiscard]] std::string text() const;                // "Ctrl+Shift+P"; "" for none
    [[nodiscard]] static Chord parse(std::string_view s); // the other way; none if it can't
    bool operator==(const Chord&) const = default;
};

struct Command {
    std::string id;       // "edit.undo": stable, what's saved
    std::string category; // "Edit"
    std::string label;    // "Undo"
    std::string tip;      // what it does
    std::array<Chord, 2> defaults{};
    std::array<Chord, 2> chords{}; // as bound now
    bool playOnly = false;         // only while playing: the same keys as an editing command aren't a clash
};

/// A command (a plugin's own too): its defaults bound unless the user's file says otherwise. Again: replaced.
void add(Command c);
[[nodiscard]] const std::vector<Command>& all();
[[nodiscard]] const Command* find(std::string_view id);

/// Its chord (either) went down this frame, modifiers exact. False while a chord is being recorded (the window).
[[nodiscard]] bool pressed(std::string_view id);
/// For a menu or the palette: its primary chord ("" none), and the secondary after a comma if it has one.
[[nodiscard]] const char* label(std::string_view id);

void bind(std::string_view id, int slot, Chord c);
void reset(std::string_view id);
void resetAll();
/// Others bound to the same chord (in any slot).
[[nodiscard]] std::vector<const Command*> conflicts(const Chord& c, std::string_view except);

/// The user's file: loaded once at startup, saved after each change (the window does it).
void load(const std::filesystem::path& file);
void save();

/// The window (Edit > Keyboard Shortcuts): search, every command by category, click a chord to record a new one
/// (Esc cancels, Backspace clears), conflicts shown, reset one or all.
void window(bool* open);
[[nodiscard]] bool recording() noexcept; // a chord is being recorded: nothing else should take keys

/// The modifiers down now (Cmd counts as Ctrl on a Mac).
[[nodiscard]] bool ctrlDown();
[[nodiscard]] bool shiftDown();
[[nodiscard]] bool altDown();

} // namespace editor::keymap
