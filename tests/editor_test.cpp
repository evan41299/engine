// Editor pieces that work on a scene: selection, multi-entity property edits (PropertyEdit), drop to
// surface and box selection (ViewportTools). Needs a GL context for meshes (a hidden window).
#include <cmath>
#include <cstdio>
#include <functional>

#include <imgui.h>
#include <ImGuizmo.h>
#include <nlohmann/json.hpp>
#include <raylib.h>
#include <raymath.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/core/Application.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>

#include "PropertyEdit.hpp"
#include "Selection.hpp"
#include "ViewportTools.hpp"

using namespace eng;
using json = nlohmann::json;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

void selection() {
    entt::registry reg;
    const entt::entity a = reg.create(), b = reg.create(), c = reg.create();
    Selection s;
    s.set(a);
    s.add(b);
    check(s.size() == 2 && s.primary() == b, "the last picked is the primary");
    s.toggle(a);
    check(s.size() == 1 && !s.contains(a), "Ctrl+click toggles");
    s.add(a);
    s.add(b);
    check(s.primary() == b && s.size() == 2, "picking a selected one again makes it the primary");
    reg.destroy(b);
    s.prune(reg);
    check(s.size() == 1 && s.primary() == a, "destroyed entities drop out");
    s.setAll(std::vector{a, c});
    const auto roots = s.roots([&](entt::entity anc, entt::entity e) { return anc == a && e == c; }); // c is under a
    check(roots.size() == 1 && roots[0] == a, "roots skip entities under another selected one");
}

void changes() {
    json target = json::parse(R"({"position":[5,6,7],"mass":1,"tag":"x","old":true})");
    editor::applyChange(json::parse(R"({"position":[1,2,3],"mass":1,"old":true})"), json::parse(R"({"position":[9,2,3],"mass":2})"), target);
    check(target == json::parse(R"({"position":[9,6,7],"mass":2,"tag":"x"})"),
          "an edit carries only what changed: one array element, a value, a removed key; the rest stays");
}

void multiEdit(AssetManager& assets) {
    Scene scene(assets);
    auto& reg = scene.registry();
    std::vector<entt::entity> crates;
    for (int i = 0; i < 3; ++i) {
        const entt::entity e = scene.create("Crate");
        reg.get<TransformComponent>(e).position = {static_cast<float>(i) * 3, 0, static_cast<float>(i)};
        reg.emplace<RigidBody>(e).friction = 0.2f + 0.1f * static_cast<float>(i);
        crates.push_back(e);
    }
    {
        editor::ComponentEdit edit(scene, "RigidBody", crates);
        check(edit.mixed("friction") && !edit.mixed("density"), "values that differ between the selected show as mixed");
        reg.get<RigidBody>(crates[0]).friction = 0.9f; // what a widget does on the primary
        edit.finish(true);
    }
    check(std::ranges::all_of(crates, [&](entt::entity e) { return reg.get<RigidBody>(e).friction == 0.9f; }), "an edit on the primary goes to every selected entity");
    {
        editor::ComponentEdit edit(scene, "Transform", crates);
        reg.get<TransformComponent>(crates[0]).position.y = 4.0f;
        edit.finish(true);
    }
    check(reg.get<TransformComponent>(crates[1]).position.x == 3.0f && reg.get<TransformComponent>(crates[2]).position.y == 4.0f &&
              reg.get<TransformComponent>(crates[2]).position.z == 2.0f,
          "editing Y of Position sets every Y and leaves their X and Z");
    {
        editor::ComponentEdit edit(scene, "RigidBody", crates);
        check(edit.differsFromDefault("friction") && !edit.differsFromDefault("density"), "a changed value is marked, a default one isn't");
        edit.reset("friction");
        check(edit.finish(false), "...and a reset counts as an edit");
    }
    const float def = RigidBody{}.friction;
    check(std::ranges::all_of(crates, [&](entt::entity e) { return reg.get<RigidBody>(e).friction == def; }), "Reset to Default resets every selected entity");
    {
        editor::ComponentEdit edit(scene, "RigidBody", std::span(crates).first(1));
        reg.get<RigidBody>(crates[0]).restitution = 0.7f;
        edit.finish(true);
    }
    {
        editor::ComponentEdit edit(scene, "RigidBody", std::span(crates).first(1));
        edit.copy("restitution");
    }
    {
        editor::ComponentEdit edit(scene, "RigidBody", std::span(crates).subspan(1));
        check(edit.canPaste("restitution") && !edit.canPaste("lockRotation"), "Paste takes a value of the same kind only");
        edit.paste("restitution");
    }
    check(std::fabs(reg.get<RigidBody>(crates[2]).restitution - 0.7f) < 1e-6f, "Copy on one entity, Paste on others");
}

void viewportTools(AssetManager& assets) {
    Scene scene(assets);
    auto& reg = scene.registry();
    const entt::entity floor = scene.create("Floor");
    reg.get<TransformComponent>(floor).position = {15, 0, 0}; // its centre well away from what a box test drags around
    reg.get<TransformComponent>(floor).scale = {40, 1, 40};    // top at y = 0.5, under everything but `floating`
    reg.emplace<MeshRenderer>(floor, assets.model("builtin:cube"));
    const entt::entity table = scene.create("Table");
    reg.get<TransformComponent>(table).position = {4, 1.0f, 0}; // top at 1.5
    reg.emplace<MeshRenderer>(table, assets.model("builtin:cube"));
    const entt::entity box = scene.create("Box"), cup = scene.create("Cup"), floating = scene.create("Floating");
    reg.get<TransformComponent>(box).position = {0, 7, 0};
    reg.get<TransformComponent>(box).scale = {1, 2, 1};
    reg.emplace<MeshRenderer>(box, assets.model("builtin:cube"));
    reg.get<TransformComponent>(cup).position = {4, 9, 0};
    reg.get<TransformComponent>(cup).scale = {0.5f, 0.5f, 0.5f};
    reg.emplace<MeshRenderer>(cup, assets.model("builtin:cube"));
    reg.get<TransformComponent>(floating).position = {60, 5, 0}; // nothing under it
    reg.emplace<MeshRenderer>(floating, assets.model("builtin:cube"));

    Selection sel;
    sel.setAll(std::vector{box, cup, floating});
    const int moved = viewport::dropToSurface(scene, sel);
    const auto bottom = [&](entt::entity e) { return viewport::worldBounds(scene, e).min.y; };
    std::printf("     bottoms after End: box %.3f, cup %.3f, floating %.3f\n", bottom(box), bottom(cup), bottom(floating));
    check(moved == 2 && std::fabs(bottom(box) - 0.5f) < 1e-3f, "End drops onto the floor (its bottom on the floor's top)");
    check(std::fabs(bottom(cup) - 1.5f) < 1e-3f, "...or onto the first thing under it (the table)");
    check(reg.get<TransformComponent>(floating).position.y == 5.0f, "with nothing under it, it stays");

    // Box selection, with simulated mouse input.
    ImGuiIO& io = ImGui::GetIO();
    const Camera3D cam{{0, 20, 30}, {0, 0, 0}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
    viewport::Picker picker;
    Selection picked;
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGuizmo::BeginFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({800, 600});
        ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs);
        picker.update(scene, picked, cam, {0, 0}, {800, 600}, true);
        ImGui::End();
        ImGui::Render();
    };
    const Vector2 boxAt = GetWorldToScreenEx({0, 1.5f, 0}, cam, 800, 600), cupAt = GetWorldToScreenEx({4, 1.75f, 0}, cam, 800, 600);
    const auto drag = [&](Vector2 from, Vector2 to, bool shift) {
        io.AddKeyEvent(ImGuiMod_Shift, shift);
        io.AddMousePosEvent(from.x, from.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        for (int i = 1; i <= 5; ++i) {
            io.AddMousePosEvent(from.x + (to.x - from.x) * static_cast<float>(i) / 5, from.y + (to.y - from.y) * static_cast<float>(i) / 5);
            frame();
        }
        io.AddMouseButtonEvent(0, false);
        frame();
        io.AddKeyEvent(ImGuiMod_Shift, false);
        frame();
    };
    // A box around the dropped box only (from left of it to just short of the cup).
    drag({boxAt.x - 30, boxAt.y - 30}, {boxAt.x + 30, boxAt.y + 30}, false);
    check(picked.size() == 1 && picked.contains(box), "dragging a box selects what's inside it");
    drag({cupAt.x - 4, cupAt.y - 4}, {cupAt.x + 4, cupAt.y + 4}, true); // tight: the table's centre is just below the cup's
    check(picked.size() == 2 && picked.contains(box) && picked.contains(cup), "Shift+drag adds to the selection");
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(64, 64, "editor tests");
    {
        ImGui::CreateContext(); // the clipboard and the simulated viewport go through it
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = {800, 600};
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        unsigned char* px;
        int w, h;
        io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
        AssetManager assets(defaultAssetRoot());
        selection();
        changes();
        multiEdit(assets);
        viewportTools(assets);
        ImGui::DestroyContext();
    }
    CloseWindow();
    std::printf(failures ? "FAILED (%d failed)\n" : "ALL PASSED\n", failures);
    return failures ? 1 : 0;
}
