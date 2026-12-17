// Command palette (editor/src/CommandPalette): fuzzy matching, prefixes, and driving it with keys.
#include <cstdio>
#include <string>

#include <imgui.h>

#include "CommandPalette.hpp"

using editor::PaletteItem;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

} // namespace

int main() {
    using editor::fuzzyScore;
    check(fuzzyScore("Duplicate", "dup") > 0 && fuzzyScore("Duplicate", "dpl") > 0 && fuzzyScore("Duplicate", "xyz") < 0, "letters in order match, others don't");
    check(fuzzyScore("Drop to Surface", "dts") > fuzzyScore("Select Studio", "dts"), "word starts count more (D-t-S)");
    check(fuzzyScore("Save Scene", "save") > fuzzyScore("Reset Layout Save", "save"), "a match at the start beats one later on");
    check(fuzzyScore("Project Settings", "proj set") > 0, "spaces separate words in the query");
    check(fuzzyScore("Anything", "") == 0, "an empty query matches everything");

    int ran = 0;
    std::vector<PaletteItem> items{
        {PaletteItem::Action, "Duplicate", {}, "Ctrl+D", [&] { ran = 1; }},
        {PaletteItem::Action, "Delete", {}, "Del", [&] { ran = 2; }},
        {PaletteItem::Action, "Redo", {}, "Ctrl+Y", [&] { ran = 3; }, false},
        {PaletteItem::Entity, "Door", "under House", {}, [&] { ran = 4; }},
        {PaletteItem::Asset, "Dungeon.scene.json", "scenes/Dungeon.scene.json", {}, [&] { ran = 5; }},
        {PaletteItem::Setting, "Global Illumination", "Project Settings > Rendering", {}, [&] { ran = 6; }},
    };
    const auto first = [&](const char* q) {
        const auto r = editor::CommandPalette::filter(items, q);
        return r.empty() ? std::string("-") : r.front()->label;
    };
    check(first("dup") == "Duplicate" && first("@d") == "Door" && first("/d") == "Dungeon.scene.json" && first("#gi") == "Global Illumination",
          "prefixes narrow it: > actions, @ entities, / assets, # settings");
    check(first("redo") == "Redo" && editor::CommandPalette::filter(items, "d").back()->label == "Redo", "unavailable actions are listed, last");

    // Driven like a person would: Ctrl+P opens it, type, arrows, Enter.
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = {1200, 800};
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    unsigned char* px;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
    editor::CommandPalette palette;
    const auto frame = [&] {
        ImGui::NewFrame();
        palette.draw([&](std::vector<PaletteItem>& out) { out = items; });
        ImGui::Render();
    };
    const auto key = [&](ImGuiKey k) {
        io.AddKeyEvent(k, true);
        frame();
        io.AddKeyEvent(k, false);
        frame();
    };
    palette.open();
    frame();
    frame();
    io.AddInputCharactersUTF8("de");
    frame();
    key(ImGuiKey_Enter);
    check(ran == 2 && !palette.isOpen(), "typing \"de\" and Enter runs the best match (Delete) and closes");
    palette.open();
    frame();
    frame();
    io.AddInputCharactersUTF8("d");
    frame();
    key(ImGuiKey_DownArrow);
    key(ImGuiKey_Enter);
    const std::string second = editor::CommandPalette::filter(items, "d")[1]->label;
    const char* labels[] = {"", "Duplicate", "Delete", "Redo", "Door", "Dungeon.scene.json", "Global Illumination"};
    check(ran > 0 && second == labels[ran] && !palette.isOpen(), "Down moves to the next match");
    palette.open();
    frame();
    frame();
    ran = 0;
    key(ImGuiKey_Escape);
    check(ran == 0 && !palette.isOpen(), "Esc closes without running anything");
    ImGui::DestroyContext();

    std::printf(failures ? "FAILED (%d failed)\n" : "ALL PASSED\n", failures);
    return failures ? 1 : 0;
}
