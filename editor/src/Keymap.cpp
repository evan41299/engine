#include "Keymap.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>

#include <imgui.h>
#include <nlohmann/json.hpp>
#include <raylib.h>

namespace editor::keymap {

namespace {

struct Name {
    int key;
    const char* name;
};
// Every key a chord can use, with the name shown and saved.
constexpr Name kNames[] = {
    {KEY_A, "A"}, {KEY_B, "B"}, {KEY_C, "C"}, {KEY_D, "D"}, {KEY_E, "E"}, {KEY_F, "F"}, {KEY_G, "G"}, {KEY_H, "H"}, {KEY_I, "I"},
    {KEY_J, "J"}, {KEY_K, "K"}, {KEY_L, "L"}, {KEY_M, "M"}, {KEY_N, "N"}, {KEY_O, "O"}, {KEY_P, "P"}, {KEY_Q, "Q"}, {KEY_R, "R"},
    {KEY_S, "S"}, {KEY_T, "T"}, {KEY_U, "U"}, {KEY_V, "V"}, {KEY_W, "W"}, {KEY_X, "X"}, {KEY_Y, "Y"}, {KEY_Z, "Z"},
    {KEY_ZERO, "0"}, {KEY_ONE, "1"}, {KEY_TWO, "2"}, {KEY_THREE, "3"}, {KEY_FOUR, "4"}, {KEY_FIVE, "5"}, {KEY_SIX, "6"},
    {KEY_SEVEN, "7"}, {KEY_EIGHT, "8"}, {KEY_NINE, "9"},
    {KEY_F1, "F1"}, {KEY_F2, "F2"}, {KEY_F3, "F3"}, {KEY_F4, "F4"}, {KEY_F5, "F5"}, {KEY_F6, "F6"}, {KEY_F7, "F7"}, {KEY_F8, "F8"},
    {KEY_F9, "F9"}, {KEY_F10, "F10"}, {KEY_F11, "F11"}, {KEY_F12, "F12"},
    {KEY_ESCAPE, "Esc"}, {KEY_ENTER, "Enter"}, {KEY_TAB, "Tab"}, {KEY_BACKSPACE, "Backspace"}, {KEY_INSERT, "Insert"}, {KEY_DELETE, "Del"},
    {KEY_HOME, "Home"}, {KEY_END, "End"}, {KEY_PAGE_UP, "PageUp"}, {KEY_PAGE_DOWN, "PageDown"}, {KEY_SPACE, "Space"},
    {KEY_UP, "Up"}, {KEY_DOWN, "Down"}, {KEY_LEFT, "Left"}, {KEY_RIGHT, "Right"},
    {KEY_MINUS, "-"}, {KEY_EQUAL, "="}, {KEY_LEFT_BRACKET, "["}, {KEY_RIGHT_BRACKET, "]"}, {KEY_SEMICOLON, ";"}, {KEY_APOSTROPHE, "'"},
    {KEY_COMMA, ","}, {KEY_PERIOD, "."}, {KEY_SLASH, "/"}, {KEY_BACKSLASH, "\\"}, {KEY_GRAVE, "`"},
    {KEY_KP_0, "Num0"}, {KEY_KP_1, "Num1"}, {KEY_KP_2, "Num2"}, {KEY_KP_3, "Num3"}, {KEY_KP_4, "Num4"}, {KEY_KP_5, "Num5"},
    {KEY_KP_6, "Num6"}, {KEY_KP_7, "Num7"}, {KEY_KP_8, "Num8"}, {KEY_KP_9, "Num9"}, {KEY_KP_DECIMAL, "Num."}, {KEY_KP_ADD, "Num+"},
    {KEY_KP_SUBTRACT, "Num-"}, {KEY_KP_MULTIPLY, "Num*"}, {KEY_KP_DIVIDE, "Num/"}, {KEY_KP_ENTER, "NumEnter"},
};

const char* nameOf(int key) {
    for (const Name& n : kNames)
        if (n.key == key) return n.name;
    return nullptr;
}

Chord ch(int key, bool ctrl = false, bool shift = false, bool alt = false) { return {key, ctrl, shift, alt}; }

struct State {
    std::vector<Command> commands;
    std::map<std::string, std::string, std::less<>> labels; // label()'s text, kept alive
    std::filesystem::path file;
    nlohmann::json saved = nlohmann::json::object(); // the user's file, for commands added later (plugins)
    std::string recId;
    int recSlot = 0;
    char search[96] = "";
};

State& state() {
    static State s = [] {
        State st;
        const auto cmd = [&](const char* id, const char* cat, const char* label, const char* tip, Chord a, Chord b = {}) -> Command& {
            return st.commands.emplace_back(Command{id, cat, label, tip, {a, b}, {a, b}});
        };
        // Play
        cmd("play.toggle", "Play", "Play / Stop", "Start the level, or stop it", ch(KEY_F5));
        cmd("play.stop", "Play", "Stop (in Play)", "While playing: stop and get the mouse back", ch(KEY_ESCAPE)).playOnly = true;
        cmd("play.freeMouse", "Play", "Free / Take the Mouse", "While playing: let go of the mouse without stopping", ch(KEY_F1, false, true)).playOnly = true;
        cmd("play.pause", "Play", "Pause / Resume", "While playing", ch(KEY_F6)).playOnly = true;
        cmd("play.step", "Play", "Step a Frame", "While playing: pause and advance one frame", ch(KEY_F7)).playOnly = true;
        cmd("play.coop", "Play", "Co-op Editing", "Every controller gets its own view to build together", ch(KEY_F8));
        cmd("view.debugOverlay", "Play", "Debug Overlay", "Debug drawing, debug-only meshes and collision during Play", ch(KEY_F2, false, true));
        // File
        cmd("file.save", "File", "Save Scene", "", ch(KEY_S, true));
        cmd("app.quit", "File", "Quit", "", ch(KEY_Q, true));
        // Edit
        cmd("edit.undo", "Edit", "Undo", "", ch(KEY_Z, true));
        cmd("edit.redo", "Edit", "Redo", "", ch(KEY_Y, true), ch(KEY_Z, true, true));
        cmd("edit.cut", "Edit", "Cut", "", ch(KEY_X, true));
        cmd("edit.copy", "Edit", "Copy", "", ch(KEY_C, true));
        cmd("edit.paste", "Edit", "Paste", "", ch(KEY_V, true));
        cmd("edit.duplicate", "Edit", "Duplicate", "", ch(KEY_D, true));
        cmd("edit.delete", "Edit", "Delete", "", ch(KEY_DELETE));
        cmd("edit.rename", "Edit", "Rename", "", ch(KEY_F2));
        cmd("edit.group", "Edit", "Group", "Attach the selection under a new empty", ch(KEY_G, true));
        cmd("edit.drop", "Edit", "Drop to Surface", "Move the selection straight down onto what's under it", ch(KEY_END));
        cmd("edit.selectAll", "Edit", "Select All", "", ch(KEY_A, true));
        cmd("edit.selectNone", "Edit", "Select None", "", ch(KEY_ESCAPE));
        cmd("edit.openAsset", "Edit", "Open Asset", "Search the project's assets and open one in its editor (Unreal's Ctrl+P)", ch(KEY_P, true));
        cmd("edit.palette", "Edit", "Command Palette", "Search actions, entities, assets and settings (Rider's Find Action)", ch(KEY_A, true, true));
        cmd("edit.materialPick", "Edit", "Material for the Selection", "Pick a material for the selected meshes", ch(KEY_M, true));
        cmd("edit.browseTo", "Edit", "Browse to Asset", "Show the selected entity's asset in the Content Browser", ch(KEY_B, true));
        // Viewport
        cmd("viewport.translate", "Viewport", "Move Tool", "", ch(KEY_W));
        cmd("viewport.rotate", "Viewport", "Rotate Tool", "", ch(KEY_E));
        cmd("viewport.scale", "Viewport", "Scale Tool", "", ch(KEY_R));
        cmd("viewport.focus", "Viewport", "Focus Selection", "Frame the selection in the view (from the viewport or the Hierarchy)", ch(KEY_F));
        cmd("view.fullscreen", "Viewport", "Fullscreen", "The viewport fills the screen (the window goes fullscreen, panels hide); again to come back", ch(KEY_F11),
            ch(KEY_F, true));
        cmd("viewport.gizmos", "Viewport", "Show Gizmos", "Grid, helpers, selection boxes and the transform gizmo", ch(KEY_G));
        cmd("viewport.hide", "Viewport", "Hide / Show Selection", "In the editor's view only", ch(KEY_H));
        cmd("viewport.showAll", "Viewport", "Show Everything", "Everything hidden comes back", ch(KEY_H, true));
        cmd("viewport.pilot", "Viewport", "Pilot Camera", "Look through the selected camera and fly it (again: stop)", ch(KEY_P, true, true));
        cmd("view.wireframe", "View Modes", "Wireframe", "", ch(KEY_TWO, false, false, true));
        cmd("view.unlit", "View Modes", "Unlit", "", ch(KEY_THREE, false, false, true));
        cmd("view.lit", "View Modes", "Lit", "", ch(KEY_FOUR, false, false, true));
        cmd("view.lightingOnly", "View Modes", "Lighting Only", "", ch(KEY_SIX, false, false, true));
        // Modes (Unreal's Shift+1..9): the slot an editor mode takes
        for (int i = 1; i <= 9; ++i) {
            const std::string id = "mode.slot" + std::to_string(i), label = "Mode Slot " + std::to_string(i);
            Command c{id, "Modes", label, "The editor mode in this slot (Selection, Landscape, Modeling...)", {ch(KEY_ONE + i - 1, false, true), {}}, {}};
            c.chords = c.defaults;
            st.commands.push_back(std::move(c));
        }
        return st;
    }();
    return s;
}

Command* findMut(std::string_view id) {
    auto& cs = state().commands;
    const auto it = std::ranges::find(cs, id, &Command::id);
    return it == cs.end() ? nullptr : &*it;
}

void applySaved(Command& c) {
    const auto& j = state().saved;
    const auto it = j.find(c.id);
    if (it == j.end() || !it->is_array()) return;
    for (size_t i = 0; i < 2 && i < it->size(); ++i)
        if ((*it)[i].is_string()) c.chords[i] = Chord::parse((*it)[i].get<std::string>());
}

bool held(int a, int b) { return IsKeyDown(a) || IsKeyDown(b); }

} // namespace

bool ctrlDown() { return held(KEY_LEFT_CONTROL, KEY_RIGHT_CONTROL) || held(KEY_LEFT_SUPER, KEY_RIGHT_SUPER); }
bool shiftDown() { return held(KEY_LEFT_SHIFT, KEY_RIGHT_SHIFT); }
bool altDown() { return held(KEY_LEFT_ALT, KEY_RIGHT_ALT); }

std::string Chord::text() const {
    const char* n = nameOf(key);
    if (!n) return {};
    std::string s;
    if (ctrl) s += "Ctrl+";
    if (shift) s += "Shift+";
    if (alt) s += "Alt+";
    return s + n;
}

Chord Chord::parse(std::string_view s) {
    Chord c;
    while (true) {
        const size_t plus = s.find('+', 1); // "Num+" and "+" alone stay keys
        if (plus == std::string_view::npos || plus + 1 >= s.size()) break;
        const std::string_view mod = s.substr(0, plus);
        if (mod == "Ctrl" || mod == "Cmd") c.ctrl = true;
        else if (mod == "Shift") c.shift = true;
        else if (mod == "Alt") c.alt = true;
        else break;
        s.remove_prefix(plus + 1);
    }
    for (const Name& n : kNames)
        if (s == n.name) return c.key = n.key, c;
    return {};
}

void add(Command c) {
    c.chords = c.defaults;
    applySaved(c);
    state().labels.erase(c.id);
    if (Command* old = findMut(c.id)) *old = std::move(c);
    else state().commands.push_back(std::move(c));
}

const std::vector<Command>& all() { return state().commands; }
const Command* find(std::string_view id) { return findMut(id); }

bool pressed(std::string_view id) {
    if (recording()) return false;
    const Command* c = find(id);
    if (!c) return false;
    const bool ctrl = ctrlDown(), shift = shiftDown(), alt = altDown();
    for (const Chord& k : c->chords)
        if (!k.empty() && k.ctrl == ctrl && k.shift == shift && k.alt == alt && IsKeyPressed(k.key)) return true;
    return false;
}

const char* label(std::string_view id) {
    const Command* c = find(id);
    if (!c) return "";
    std::string text = c->chords[0].text();
    if (const std::string second = c->chords[1].text(); !second.empty()) text += text.empty() ? second : ", " + second;
    auto& labels = state().labels;
    const auto it = labels.find(id);
    if (it != labels.end() && it->second == text) return it->second.c_str();
    return labels.insert_or_assign(std::string(id), std::move(text)).first->second.c_str();
}

void bind(std::string_view id, int slot, Chord k) {
    if (Command* c = findMut(id); c && slot >= 0 && slot < 2) c->chords[static_cast<size_t>(slot)] = k;
}

void reset(std::string_view id) {
    if (Command* c = findMut(id)) c->chords = c->defaults;
}

void resetAll() {
    for (Command& c : state().commands) c.chords = c.defaults;
}

std::vector<const Command*> conflicts(const Chord& k, std::string_view except) {
    std::vector<const Command*> out;
    const Command* self = find(except);
    if (k.empty()) return out;
    for (const Command& c : state().commands)
        if (c.id != except && (c.chords[0] == k || c.chords[1] == k) && (!self || self->playOnly == c.playOnly)) out.push_back(&c);
    return out;
}

void load(const std::filesystem::path& file) {
    State& s = state();
    s.file = file;
    std::ifstream in(file);
    if (!in) return;
    try {
        const nlohmann::json j = nlohmann::json::parse(in);
        if (j.contains("bindings") && j["bindings"].is_object()) s.saved = j["bindings"];
    } catch (const nlohmann::json::exception&) {
        TraceLog(LOG_WARNING, "EDITOR: %s isn't valid JSON: default shortcuts", file.string().c_str());
        return;
    }
    for (Command& c : s.commands) applySaved(c);
}

void save() {
    State& s = state();
    if (s.file.empty()) return;
    for (const Command& c : s.commands) { // only what differs from the defaults (new defaults reach everyone else)
        if (c.chords == c.defaults) s.saved.erase(c.id);
        else s.saved[c.id] = nlohmann::json::array({c.chords[0].text(), c.chords[1].text()});
    }
    std::error_code ec;
    std::filesystem::create_directories(s.file.parent_path(), ec);
    std::ofstream(s.file) << nlohmann::json{{"bindings", s.saved}}.dump(2);
}

bool recording() noexcept { return !state().recId.empty(); }

void window(bool* open) {
    if (!*open) return;
    State& s = state();
    ImGui::SetNextWindowSize({640, 560}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Keyboard Shortcuts", open)) {
        ImGui::End();
        return;
    }
    // Recording: the next key (with the modifiers down) is the chord; Esc cancels.
    if (recording()) {
        if (IsKeyPressed(KEY_ESCAPE)) s.recId.clear();
        else
            for (const Name& n : kNames)
                if (IsKeyPressed(n.key)) {
                    bind(s.recId, s.recSlot, {n.key, ctrlDown(), shiftDown(), altDown()});
                    s.recId.clear();
                    save();
                    break;
                }
    }
    ImGui::SetNextItemWidth(-130.0f);
    ImGui::InputTextWithHint("##search", "Search commands or keys", s.search, sizeof s.search);
    ImGui::SameLine();
    if (ImGui::Button("Reset All")) resetAll(), save(), s.recId.clear();
    ImGui::SetItemTooltip("Every command back to its default keys");
    ImGui::TextDisabled("Click a shortcut, then press the keys (Esc cancels). Right-click clears it.");
    std::string needle = s.search;
    std::ranges::transform(needle, needle.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    const auto lower = [](std::string t) {
        std::ranges::transform(t, t.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return t;
    };

    ImGui::BeginChild("##commands");
    std::vector<std::string> categories;
    for (const Command& c : s.commands)
        if (std::ranges::find(categories, c.category) == categories.end()) categories.push_back(c.category);
    for (const std::string& cat : categories) {
        std::vector<Command*> rows;
        for (Command& c : s.commands)
            if (c.category == cat && (needle.empty() || lower(c.label + " " + c.category + " " + c.chords[0].text() + " " + c.chords[1].text()).find(needle) != std::string::npos))
                rows.push_back(&c);
        if (rows.empty()) continue;
        ImGui::SetNextItemOpen(true, ImGuiCond_Once);
        if (!ImGui::CollapsingHeader(cat.c_str())) continue;
        if (!ImGui::BeginTable(cat.c_str(), 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) continue;
        ImGui::TableSetupColumn("Command", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("Shortcut", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("Second", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("##reset", ImGuiTableColumnFlags_WidthFixed, 56.0f);
        for (Command* c : rows) {
            ImGui::PushID(c->id.c_str());
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(c->label.c_str());
            if (!c->tip.empty()) ImGui::SetItemTooltip("%s", c->tip.c_str());
            std::vector<const Command*> clash;
            for (int slot = 0; slot < 2; ++slot) {
                ImGui::TableNextColumn();
                const Chord& k = c->chords[static_cast<size_t>(slot)];
                const bool rec = s.recId == c->id && s.recSlot == slot;
                const std::string text = rec ? "Press keys..." : k.empty() ? "-" : k.text();
                ImGui::PushID(slot);
                if (rec) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                if (ImGui::Button(text.c_str(), {-1, 0})) s.recId = c->id, s.recSlot = slot;
                if (rec) ImGui::PopStyleColor();
                if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) bind(c->id, slot, {}), save();
                ImGui::PopID();
                for (const Command* o : conflicts(k, c->id)) clash.push_back(o);
            }
            ImGui::TableNextColumn();
            if (c->chords != c->defaults) {
                if (ImGui::SmallButton("Reset")) reset(c->id), save();
                ImGui::SetItemTooltip("Back to %s", (c->defaults[0].empty() ? std::string("none") : c->defaults[0].text()).c_str());
            }
            if (!clash.empty()) { // the same keys do something else too: say what (both happen where both apply)
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                std::string also = "  also: ";
                for (size_t i = 0; i < clash.size(); ++i) also += (i ? ", " : "") + clash[i]->label + " (" + clash[i]->category + ")";
                ImGui::TextColored({1.0f, 0.65f, 0.3f, 1.0f}, "%s", also.c_str());
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    ImGui::End();
}

} // namespace editor::keymap
