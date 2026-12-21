// The quick menu's wheel (picking by direction, keys, release, Esc, memory), its place commands, the
// project's quick menu settings round trip, and a draw with the ImGui theme. Headless.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

#include <imgui.h>

#include <engine/project/Project.hpp>
#include <engine/scene/Particles.hpp>

#include "EditorExtensions.hpp"
#include "quickmenu/QuickMenuSettings.hpp"
#include "quickmenu/RadialMenu.hpp"

using namespace quickmenu;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) ++failures;
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
}

std::vector<Section> sample() {
    return {{"Shapes", IM_COL32(90, 140, 210, 255), {{"Cube", "cube"}, {"Wall", "wall"}, {"Ramp", "ramp"}, {"Stairs", "stairs"}}},
            {"Prefabs", IM_COL32(200, 140, 80, 255), {}},
            {"World", IM_COL32(110, 180, 120, 255), {{"Noon", "sun"}, {"Night", "moon"}}},
            {"VFX", IM_COL32(190, 110, 200, 255), {{"Sparks", "vfx"}}}};
}

ImVec2 at(const RadialMenu& m, float radius, float angle) {
    return {m.center().x + radius * std::cos(angle), m.center().y + radius * std::sin(angle)};
}

void wheel() {
    RadialMenu m;
    m.open({400, 300}, sample());
    check(m.isOpen() && m.highlighted() == Choice{}, "opens with nothing highlighted");
    // Up (screen -y) is the first section; right is the second (four sections: a quarter turn each).
    m.update({at(m, 60, -1.5708f), 0.016f});
    check(m.highlighted().section == 0 && m.highlighted().item == -1, "inside the ring: the section that way");
    m.update({at(m, 60, 0.0f), 0.016f});
    check(m.highlighted().section == 1, "...turning picks the next one");
    m.update({at(m, 60, 3.1416f), 0.016f});
    check(m.highlighted().section == 3, "...and the one on the left");
    m.update({at(m, 60, 1.5708f), 0.016f}); // World, at the bottom
    m.update({at(m, 170, m.itemAngle(2, 1)), 0.016f});
    check(m.highlighted() == Choice{2, 1}, "past the ring: that section's nearest item (by direction)");
    m.update({at(m, 260, m.itemAngle(2, 1) + 0.6f), 0.016f});
    check(m.highlighted().section == 2, "...and the section stays while you're out there (no slipping into the next)");
    m.update({at(m, 5, 0.0f), 0.016f});
    check(m.highlighted().section == 2 && m.highlighted().item == -1, "the middle highlights nothing, keeps the section");
    MenuInput release{at(m, 5, 0.0f), 0.016f};
    release.release = true;
    check(!m.update(release) && !m.isOpen(), "releasing over nothing closes without a choice");

    m.open({400, 300}, sample());
    MenuInput keys{{400, 300}, 0.016f};
    keys.right = true;
    m.update(keys);
    check(m.highlighted() == Choice{0, 0}, "Right: first section, first item");
    keys.right = false, keys.down = true;
    m.update(keys), m.update(keys);
    check(m.highlighted() == Choice{0, 2}, "Down: the next items");
    keys.down = false, keys.number = 4;
    m.update(keys);
    check(m.highlighted() == Choice{0, 3}, "a number key: that item");
    keys.number = 0, keys.release = true;
    const auto chosen = m.update(keys);
    check(chosen && *chosen == Choice{0, 3} && !m.isOpen(), "release chooses what's highlighted");

    m.open({400, 300}, sample(), Choice{2, 1});
    check(m.highlighted() == Choice{2, 1}, "reopens with the last choice highlighted");
    MenuInput again{{400, 300}, 0.016f};
    again.release = true;
    check(m.update(again) == Choice{2, 1}, "...so press-and-release does it again");

    m.open({400, 300}, sample(), Choice{0, 1});
    MenuInput esc{{400, 300}, 0.016f};
    esc.cancel = true;
    check(!m.update(esc) && !m.isOpen(), "Esc closes without choosing");

    m.open({400, 300}, sample());
    m.update({at(m, 60, 0.0f), 0.016f});   // Prefabs: empty
    m.update({at(m, 170, 0.0f), 0.016f});
    MenuInput rel{at(m, 170, 0.0f), 0.016f};
    rel.release = true;
    check(!m.update(rel), "an empty section offers nothing to choose");

    // Items fan out symmetrically around their section and don't overlap.
    m.open({400, 300}, sample());
    const float step = m.itemAngle(0, 1) - m.itemAngle(0, 0);
    check(std::abs((m.itemAngle(0, 0) + m.itemAngle(0, 3)) / 2.0f - m.sectionAngle(0)) < 1e-4f && step * RadialMenu::kItems > 26.0f,
          "items fan out centred on their section, a chip apart");
}

void commands() {
    const auto a = parsePlace(R"(editor.place("builtin:wedge"))");
    const auto b = parsePlace(R"(editor.placeScaled("builtin:cube", 4, 3, 0.25))");
    check(a && a->asset == "builtin:wedge" && a->scale.x == 1.0f, "editor.place(...) parses");
    check(b && b->asset == "builtin:cube" && b->scale.x == 4.0f && b->scale.y == 3.0f && b->scale.z == 0.25f, "editor.placeScaled(...) parses");
    check(!parsePlace("world.timeOfDay = 12") && !parsePlace(R"(editor.place("a"); world.fog = 1)"), "anything else isn't a placement");
    check(placeCommand(*a) == R"(editor.place("builtin:wedge"))" && placeCommand(*b) == R"(editor.placeScaled("builtin:cube", 4, 3, 0.25))",
          "and writes back the same");
}

void settings() {
    const auto dir = std::filesystem::temp_directory_path() / "eng_quickmenu_project";
    std::filesystem::remove_all(dir);
    auto p = eng::Project::create(dir, "Q");
    check(p && p->quickMenu == eng::QuickMenu::defaults(), "a project starts with the default quick menu");
    const auto d = eng::QuickMenu::defaults();
    check(d.sections.size() == 5 && d.sections[0].name == "Shapes" && d.sections[3].name == "Lights" && !d.sections[4].hidden && d.sections[0].items.size() == 8,
          "defaults: Shapes, Prefabs, World, Lights and VFX");
    bool lights = !d.sections[3].items.empty();
    for (const auto& i : d.sections[3].items) lights = lights && parsePlaceLight(i.command) && lightPreset(*parsePlaceLight(i.command));
    check(lights && placeLightCommand("Torch") == R"(editor.placeLight("Torch"))" && lightPreset("torch") && lightPreset("Torch")->flame,
          "every default Lights item places a preset (Torch with a flame)");
    for (const auto& i : d.sections[4].items)
        if (!parsePlaceVfx(i.command) || !eng::particles::preset(*parsePlaceVfx(i.command))) check(false, "every default VFX item places a built-in effect");
    check(parsePlaceVfx(R"(editor.placeVfx("Fire"))") == "Fire" && placeVfxCommand("Smoke") == R"(editor.placeVfx("Smoke"))" &&
              !parsePlaceVfx(R"(editor.place("Fire"))"),
          "editor.placeVfx(...) parses and writes back");
    for (const auto& s : d.sections)
        for (const auto& i : s.items)
            if (i.kind == "shape" && !parsePlace(i.command)) check(false, "every default shape is a place command");
    p->quickMenu.sections[1].items.push_back({"Tree", "prefab", "prefab", R"(editor.place("prefabs/Tree.prefab.json"))"});
    p->quickMenu.sections[1].folder = "prefabs/blockout";
    p->save();
    auto back = eng::Project::load(dir);
    check(back && back->quickMenu == p->quickMenu, "a customized quick menu round trips through project.json");
    back->quickMenu = eng::QuickMenu::defaults();
    back->save();
    std::ifstream in(dir / "project.json");
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    check(text.find("quickMenu") == std::string::npos, "the defaults aren't written (so they can improve)");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void draws() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = {800, 600};
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    unsigned char* px;
    int w, h;
    io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
    ImGui::NewFrame();
    RadialMenu m;
    m.open({400, 300}, sample(), Choice{0, 2});
    for (int i = 0; i < 10; ++i) m.update({{400, 300}, 0.016f});
    ImDrawList& dl = *ImGui::GetForegroundDrawList();
    const int before = dl.VtxBuffer.Size;
    m.draw(dl);
    check(dl.VtxBuffer.Size > before + 500, "it draws (ring, chips, icons, text)");
    for (const char* icon : {"cube", "wall", "floor", "ramp", "stairs", "cylinder", "pillar", "sphere", "cone", "prefab", "sun", "sunset", "moon", "drop",
                             "rotate", "grid", "vfx", "whatever"}) {
        const int n = dl.VtxBuffer.Size;
        drawIcon(dl, icon, {50, 50}, 16.0f, IM_COL32_WHITE);
        if (dl.VtxBuffer.Size == n) check(false, icon);
    }
    ImGui::EndFrame();
    ImGui::DestroyContext();
    check(true, "every icon draws something");
}

} // namespace

/// Editor modes: the toolbar's Mode menu lists them by slot (Shift+slot); one mode per slot.
void editorModes() {
    namespace ext = editor::extensions;
    const auto make = [] { return std::make_unique<editor::EditorMode>(); };
    ext::addMode({"Modeling", 5, "", make});
    ext::addMode({"Selection", 1, "", make});
    ext::addMode({"Landscape", 2, "", make});
    const auto names = [] {
        std::string out;
        for (const auto& m : ext::modes()) out += m.name + std::to_string(m.slot) + " ";
        return out;
    };
    check(names() == "Selection1 Landscape2 Modeling5 ", "modes are listed by their Shift+number");
    ext::addMode({"Sculpt", 5, "", make});
    check(names() == "Selection1 Landscape2 Sculpt5 ", "a mode taking a slot replaces the one there");
    ext::removeMode("Landscape");
    check(names() == "Selection1 Sculpt5 ", "a plugin's mode goes when it's removed");
    const editor::EditorMode base;
    check(base.picking() && base.gizmo() && base.editorKeys() && !base.busy() && base.status().empty(), "a plain mode is the usual editor (Selection)");
}

int main() {
    editorModes();
    wheel();
    commands();
    settings();
    draws();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
