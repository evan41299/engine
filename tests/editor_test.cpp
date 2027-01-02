// Editor pieces that work on a scene: selection, multi-entity property edits (PropertyEdit), drop to
// surface and box selection (ViewportTools). Needs a GL context for meshes (a hidden window).
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>

#include <imgui.h>
#include <ImGuizmo.h>
#include <nlohmann/json.hpp>
#include <raylib.h>
#include <raymath.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/core/Application.hpp>
#include <engine/anim/Animator.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>

#include <engine/audio/AudioEngine.hpp>
#include <engine/core/Input.hpp>
#include <engine/script/ScriptSystem.hpp>
#include <engine/render/RenderPipeline.hpp>
#include <engine/render/MaterialLibrary.hpp>
#include <engine/project/Project.hpp>

#include "EditActions.hpp"
#include "modeling/EditMesh.hpp"
#include "modeling/ModelingMode.hpp"
#include "PoseEditing.hpp"
#include "SelectionMode.hpp"
#include "PadModes.hpp"
#include "Keymap.hpp"
#include "DockTabs.hpp"
#include "Hiding.hpp"
#include "sequencer/Sequencer.hpp"
#include "AssetPicker.hpp"
#include <imgui_internal.h>
#include "paint/PixelEditor.hpp"
#include "panels/Panels.hpp"
#include "PlayChanges.hpp"
#include "PropertyEdit.hpp"
#include "Selection.hpp"
#include "ViewportTools.hpp"
#include "code/SwagAssist.hpp"
#include <engine/game/Interaction.hpp>
#include "quickmenu/PlacementTool.hpp"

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

void playChanges(AssetManager& assets) {
    Scene scene(assets);
    auto& reg = scene.registry();
    const entt::entity crate = scene.create("Crate"), door = scene.create("Door");
    reg.emplace<RigidBody>(crate).friction = 0.3f;
    const std::string before = scene_io::toJson(scene); // what Play snapshots

    editor::PlayChanges changes;
    changes.start(scene);
    editor::PlayChanges::active() = &changes;
    {
        editor::ComponentEdit edit(scene, "RigidBody", std::vector{crate});
        reg.get<RigidBody>(crate).friction = 0.8f; // an Inspector edit during Play
        edit.finish(true);
    }
    reg.get<TransformComponent>(crate).position = {0, 5, 0}; // a gizmo drag...
    editor::noteEdit(crate, "Transform");
    reg.get<TransformComponent>(crate).position = {0, 1, 0}; // ...then the game moves it (not kept)
    reg.get<TransformComponent>(door).position = {9, 9, 9};  // the game moving something nobody edited
    reg.get<Tag>(door).name = "Front Door";
    editor::noteEdit(door, "Tag");
    editor::PlayChanges::active() = nullptr;
    changes.stop();
    editor::noteEdit(crate, "Collider"); // after Play: not recorded
    std::printf("     summary: %s\n", changes.summary().c_str());
    check(changes.size() == 3, "edits made during Play are recorded (one entry per edited component)");
    check(changes.summary().find("Crate (RigidBody, Transform)") != std::string::npos && changes.summary().find("Front Door (Tag)") != std::string::npos,
          "...and listed for the prompt");

    scene_io::fromJson(scene, before); // Stop: back to before Play
    const entt::entity c = scene.find(scene.idOf(crate)), d = scene.find(scene.idOf(door));
    check(reg.get<RigidBody>(c).friction == 0.3f, "Stop restores the level first");
    check(changes.apply(scene) == 3, "Keep writes them back");
    check(reg.get<RigidBody>(c).friction == 0.8f && reg.get<TransformComponent>(c).position.y == 5.0f,
          "...as they were right after the edit (not where the game moved them afterwards)");
    check(reg.get<Tag>(d).name == "Front Door" && reg.get<TransformComponent>(d).position.x == 0.0f,
          "what the game changed by itself isn't kept");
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

    // What the editor uses to bring gizmos back on a pick and hide them on a click into the sky.
    const auto click = [&](Vector2 at) {
        io.AddMousePosEvent(at.x, at.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        const auto result = picker.picked();
        io.AddMouseButtonEvent(0, false);
        frame();
        return result;
    };
    check(click(boxAt) == viewport::Picker::Picked::Something && picked.size() == 1, "a click on an object reports a pick");
    check(click({400, 20}) == viewport::Picker::Picked::Nothing && picked.empty(), "a click on the sky reports nothing (and selects nothing)");
    frame();
    check(picker.picked() == viewport::Picker::Picked::None, "frames without a click report neither");
}

// ---- Modeling mode, driven by scripted keys and mouse --------------------------------------------

std::set<int> gDown, gPressed;
bool keyPressed(int k) { return gPressed.contains(k); }
bool keyDown(int k) { return gDown.contains(k) || gPressed.contains(k); }

std::string slurp(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

void modeling() {
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "eng_modeling_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "assets" / "meshes");
    {
        std::ofstream(root / "assets" / "meshes" / "Box.obj") << editor::mesh::toObj(editor::mesh::cube()); // someone's mesh, shared
    }
    AssetManager assets(root / "assets");
    Scene scene(assets);
    AudioEngine audio(AudioEngine::Output::Offline);
    Input input;
    ScriptSystem scripts(root / "assets", input, audio);
    EditorContext ctx{scene, scripts, {}, entt::null, {}, nullptr, {}, {}, {}, {}, nullptr, {}, {}, {}, {}, {}, {}, entt::null, {}, {}, {}};
    EditActions actions(ctx);
    ctx.actions = &actions;
    auto& reg = scene.registry();
    const auto make = [&](const char* name, const char* model, Vector3 at) {
        const entt::entity e = scene.create(name);
        reg.get<TransformComponent>(e).position = at;
        reg.emplace<MeshRenderer>(e, assets.model(model));
        return e;
    };
    const entt::entity a = make("A", "builtin:cube", {0, 0, 0});
    const entt::entity b = make("B", "builtin:cube", {0, 0, -6});
    const entt::entity c = make("C", "meshes/Box.obj", {-6, 0, 0});
    const entt::entity d = make("D", "meshes/Box.obj", {-6, 0, -6});
    actions.reset(false);
    const auto keyOf = [&](entt::entity e) { return std::string(assets.key(reg.get<MeshRenderer>(e).model)); };

    editor::ModelingMode::setKeySource(keyPressed, keyDown);
    editor::ModelingMode mode;
    Camera3D cam{{4, 3, 6}, {0, 0, 0}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
    ImGuiIO& io = ImGui::GetIO();
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({800, 600});
        ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs);
        mode.frame({ctx, cam, {0, 0}, {800, 600}, true, true, {}});
        ImGui::End();
        ImGui::Render();
        gPressed.clear();
    };
    const auto tap = [&](int key, std::initializer_list<int> mods = {}) {
        for (const int m : mods) gDown.insert(m);
        gPressed.insert(key);
        frame();
        for (const int m : mods) gDown.erase(m);
        frame();
    };
    const auto type = [&](const char* text) {
        for (const char* p = text; *p; ++p) tap(*p == '.' ? KEY_PERIOD : *p == '-' ? KEY_MINUS : KEY_ZERO + (*p - '0'));
    };
    const auto click = [&](Vector3 world) {
        const Vector2 at = GetWorldToScreenEx(world, cam, 800, 600);
        io.AddMousePosEvent(at.x, at.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
    };
    const auto extent = [&](int axis) {
        float hi = -1e30f;
        for (const Vector3 v : mode.editMesh()->verts) hi = std::max(hi, axis == 0 ? v.x : axis == 1 ? v.y : v.z);
        return hi;
    };
    io.AddMousePosEvent(700, 100); // away from the meshes
    frame();

    // Object mode: G, X, 3, Enter moves it 3 m along X.
    ctx.selection.set(a);
    tap(KEY_G), tap(KEY_X), type("3"), tap(KEY_ENTER);
    check(std::fabs(reg.get<TransformComponent>(a).position.x - 3.0f) < 1e-4f && !mode.busy(), "Modeling: G X 3 Enter moves the object 3 m along X");
    tap(KEY_G), tap(KEY_Z), type("2"), tap(KEY_ENTER);
    const float up = reg.get<TransformComponent>(a).position.y;
    tap(KEY_G), tap(KEY_Y), type("1"), tap(KEY_ENTER);
    const float forward = reg.get<TransformComponent>(a).position.z;
    tap(KEY_G), tap(KEY_Z), type("-2"), tap(KEY_ENTER), tap(KEY_G), tap(KEY_Y), type("-1"), tap(KEY_ENTER);
    check(std::fabs(up - 2.0f) < 1e-4f && std::fabs(forward - 1.0f) < 1e-4f && std::fabs(reg.get<TransformComponent>(a).position.y) < 1e-4f,
          "Blender's axes: G Z moves up (the engine's Y), G Y along the engine's Z");
    tap(KEY_R), tap(KEY_Z), type("90"), tap(KEY_ESCAPE);
    check(std::fabs(reg.get<TransformComponent>(a).rotation.w - 1.0f) < 1e-4f, "...Esc cancels a rotation");

    { // Selection mode has Blender's G and R too (the gizmo's toggle is H now)
        editor::SelectionMode select;
        const auto selFrame = [&] {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize({800, 600});
            ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs);
            select.frame({ctx, cam, {0, 0}, {800, 600}, true, true, {}});
            ImGui::End();
            ImGui::Render();
            gPressed.clear();
        };
        const auto selTap = [&](int key) { gPressed.insert(key), selFrame(), selFrame(); };
        selTap(KEY_G), selTap(KEY_X), selTap(KEY_FIVE), selTap(KEY_ENTER); // G is the gizmos now: nothing
        check(!select.busy(), "Selection mode: G doesn't grab (it shows / hides the gizmos)");
        selTap(KEY_M), selTap(KEY_X), selTap(KEY_FIVE), selTap(KEY_ENTER);
        const float x = reg.get<TransformComponent>(a).position.x;
        selTap(KEY_R), selTap(KEY_Z), selTap(KEY_NINE), selTap(KEY_ZERO), selTap(KEY_ENTER);
        const Vector3 turned = Vector3RotateByQuaternion({1, 0, 0}, reg.get<TransformComponent>(a).rotation);
        check(std::fabs(x - 8.0f) < 1e-4f && std::fabs(turned.x - 1.0f) < 1e-4f && !select.busy(),
              "Selection mode: M X 5 Enter moves it; R isn't a modal rotate (it's the scale gizmo)");
        selTap(KEY_M), selTap(KEY_X), selTap(KEY_MINUS), selTap(KEY_FIVE), selTap(KEY_ENTER);
    }

    // Tab: edit a copy; the other users of the built-in cube keep theirs.
    tap(KEY_TAB);
    check(mode.editing() && keyOf(a).starts_with("meshes/") && keyOf(b) == "builtin:cube", "Tab edits a copy (meshes/...); B still uses the built-in cube");
    const std::string copy = keyOf(a);
    tap(KEY_A), tap(KEY_S), type("2"), tap(KEY_ENTER);
    check(std::fabs(extent(0) - 1.0f) < 1e-4f && std::fabs(extent(1) - 1.0f) < 1e-4f, "A S 2 Enter scales the mesh 2x about its middle");
    tap(KEY_THREE);
    click({3, 1, 0}); // the top face's middle
    tap(KEY_E), type("1"), tap(KEY_ENTER);
    check(mode.editMesh()->faces.size() == 10 && std::fabs(extent(1) - 2.0f) < 1e-4f, "3, click the top face, E 1 Enter extrudes it 1 m up");
    const bool ownUndo = mode.undo(ctx); // Ctrl+Z: the editor asks the mode first
    const size_t undone = mode.editMesh()->faces.size();
    mode.redo(ctx);
    check(ownUndo && undone == 6 && mode.editMesh()->faces.size() == 10, "Ctrl+Z takes the extrude back (the mesh's undo, not the level's), Ctrl+Shift+Z brings it again");
    // Ctrl+Z after a plain move (G) in edit mode, and Esc on a move takes back just that move.
    const float topBefore = extent(1);
    tap(KEY_A), tap(KEY_G), tap(KEY_Z), type("1"), tap(KEY_ENTER);
    const float moved = extent(1);
    tap(KEY_G), tap(KEY_Z), type("5"), tap(KEY_ESCAPE);
    const float afterEsc = extent(1);
    mode.undo(ctx);
    check(std::fabs(moved - topBefore - 1.0f) < 1e-4f && std::fabs(afterEsc - moved) < 1e-4f && std::fabs(extent(1) - topBefore) < 1e-4f,
          "edit mode: Ctrl+Z undoes a G move; Esc on another move takes back only that one");
    mode.redo(ctx), mode.undo(ctx);
    tap(KEY_TAB);
    const auto saved = editor::mesh::fromObj(slurp(root / "assets" / copy));
    check(!mode.editing() && saved && saved->faces.size() == 10 && slurp(root / "assets" / copy).find("# source: builtin:cube") != std::string::npos,
          "Tab back: the copy is saved, remembering it came from builtin:cube");
    tap(KEY_TAB);
    check(keyOf(a) == copy, "editing it again edits the same copy (it's A's own now)");
    tap(KEY_P, {KEY_LEFT_SHIFT});
    check(keyOf(b) == copy, "Shift+P with a built-in original: the level's other users of it take the edit");
    tap(KEY_TAB);

    // A shared project mesh: the copy's edit pushed into the file; the copy goes.
    ctx.selection.set(c);
    tap(KEY_TAB);
    const std::string copyC = keyOf(c);
    tap(KEY_A), tap(KEY_S), type("2"), tap(KEY_ENTER);
    const auto boxBefore = editor::mesh::fromObj(slurp(root / "assets" / "meshes" / "Box.obj"));
    tap(KEY_P, {KEY_LEFT_SHIFT});
    const auto boxAfter = editor::mesh::fromObj(slurp(root / "assets" / "meshes" / "Box.obj"));
    check(copyC != "meshes/Box.obj" && boxBefore && std::fabs(boxBefore->verts[0].x) == 0.5f, "the shared Box.obj stays untouched while its copy is edited");
    check(boxAfter && std::fabs(std::fabs(boxAfter->verts[0].x) - 1.0f) < 1e-4f && keyOf(c) == "meshes/Box.obj" && keyOf(d) == "meshes/Box.obj" &&
              !std::filesystem::exists(root / "assets" / copyC),
          "Shift+P writes the edit into Box.obj (C and D both have it) and drops the spent copy");
    tap(KEY_TAB);

    // Edit + push, again and again: no copies pile up in meshes/.
    const auto objCount = [&] {
        int n = 0;
        for (const auto& e : std::filesystem::directory_iterator(root / "assets" / "meshes")) n += e.path().extension() == ".obj" ? 1 : 0;
        return n;
    };
    const int filesBefore = objCount();
    for (int round = 0; round < 3; ++round) {
        ctx.selection.set(b); // B shares A's mesh (since the built-in push)
        tap(KEY_TAB), tap(KEY_A), tap(KEY_S), type("1.1"), tap(KEY_ENTER), tap(KEY_P, {KEY_LEFT_SHIFT}), tap(KEY_TAB);
    }
    check(objCount() == filesBefore && keyOf(b) == copy && keyOf(a) == copy, "edit + Shift+P three times over: back on the shared mesh, no copies left behind");

    // Shift+A's menu choice: a new mesh entity; Ctrl+R loop cuts round a cylinder.
    ctx.selection.clear();
    mode.addShape({ctx, cam, {0, 0}, {800, 600}, true, true, {}}, "Cylinder", {700, 500});
    const entt::entity cyl = ctx.selection.primary();
    check(reg.valid(cyl) && keyOf(cyl).starts_with("meshes/Cylinder") && reg.all_of<Collider>(cyl), "Add > Cylinder: a new entity with its own mesh and a collider");
    reg.get<TransformComponent>(cyl).position = {0, 0, 0};
    reg.get<TransformComponent>(a).position = {50, 0, 0}, reg.get<TransformComponent>(b).position = {50, 0, 50};
    tap(KEY_TAB);
    const size_t faces = mode.editMesh()->faces.size();
    gDown.insert(KEY_LEFT_CONTROL);
    tap(KEY_R);
    gDown.erase(KEY_LEFT_CONTROL);
    frame();
    const float ang = 2.0f * PI * 2.0f / 16.0f; // a vertical edge facing the camera
    click({0.5f * std::cos(ang), 0.0f, 0.5f * std::sin(ang)});
    check(mode.editMesh()->faces.size() == faces + 16 && mode.editMesh()->verts.size() == 48, "Ctrl+R, click a side edge: a loop cut round the 16 sides");
    if (const char* dir = std::getenv("ENGINE_TEST_SHOTS")) { // how edit mode looks: the cut loop selected, a face tinted
        tap(KEY_THREE);
        click({0.5f * std::cos(ang + 0.2f), 0.25f, 0.5f * std::sin(ang + 0.2f)});
        tap(KEY_E), type("0.3"), tap(KEY_ENTER);
        MaterialLibrary materials(assets);
        RenderPipeline pipeline(materials);
        pipeline.configure(ProjectSettings{});
        cam.position = {2.2f, 1.6f, 2.6f};
        RenderPipeline::Overlays overlays;
        overlays.world = [&] { DrawGrid(20, 1.0f), mode.drawWorld(ctx, cam); };
        (void)pipeline.render(scene, 1.0f, cam, 640, 400, overlays);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, 640, 400, overlays));
        ImageFlipVertical(&img);
        ExportImage(img, TextFormat("%s/modeling_edit.png", dir));
        UnloadImage(img);
    }
    tap(KEY_TAB);

    // Esc: cancel the whole edit and go back to Selection mode.
    std::string askedMode;
    ctx.setMode = [&](const std::string& name) { askedMode = name; };
    ctx.selection.set(d);
    tap(KEY_TAB);
    const std::string copyD = keyOf(d);
    tap(KEY_A), tap(KEY_S), type("3"), tap(KEY_ENTER);
    tap(KEY_ESCAPE);
    check(!mode.editing() && keyOf(d) == "meshes/Box.obj" && copyD != keyOf(d) && !std::filesystem::exists(root / "assets" / copyD) && askedMode == "Selection",
          "Esc while editing a copy: back on the original, the copy gone, back to Selection mode");
    const std::string cylFile = slurp(root / "assets" / keyOf(cyl));
    ctx.selection.set(cyl);
    askedMode.clear();
    tap(KEY_TAB), tap(KEY_A), tap(KEY_G), tap(KEY_Y), type("2"), tap(KEY_ENTER), tap(KEY_ESCAPE);
    check(slurp(root / "assets" / keyOf(cyl)) == cylFile && askedMode == "Selection", "Esc while editing its own mesh: the shape before Tab comes back");
    askedMode.clear();
    tap(KEY_ESCAPE);
    check(askedMode == "Selection", "Esc in object mode goes back to Selection too");
    check(!mode.selectionBoxes(), "Modeling hides the selection boxes (selected meshes show as a wireframe)");
    std::filesystem::remove_all(root);
}

} // namespace


// ---- Pixel Editor: paint with the mouse, save, open, the level's texture follows ---------------------

void pixelEditor() {
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "eng_pixel_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "assets");
    AssetManager assets(root / "assets");
    Scene scene(assets);
    AudioEngine audio(AudioEngine::Output::Offline);
    Input input;
    ScriptSystem scripts(root / "assets", input, audio);
    EditorContext ctx{scene, scripts, {}, entt::null, {}, nullptr, {}, {}, {}, {}, nullptr, {}, {}, {}, {}, {}, {}, entt::null, {}, {}, {}};
    EditActions actions(ctx);
    ctx.actions = &actions;
    editor::PixelEditor px;
    px.newPicture("Hero", 16, 16);
    ImGuiIO& io = ImGui::GetIO();
    bool open = true;
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({800, 600});
        px.draw(ctx, &open);
        ImGui::Render();
    };
    frame(), frame();
    // The picture fits the canvas, centred: its middle is about the canvas's middle (right of the toolbox).
    const float canvasMidX = (ImGui::GetFontSize() * 15.5f + 800.0f) * 0.5f, canvasMidY = 315.0f;
    io.AddMousePosEvent(canvasMidX, canvasMidY);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMousePosEvent(canvasMidX + 60, canvasMidY);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    int painted = 0;
    for (const Color p : px.canvas().pixels()) painted += p.a == 255 ? 1 : 0;
    std::printf("     painted %d pixels\n", painted);
    check(painted >= 3 && px.dirty(), "Pixel Editor: a drag with the pencil paints a run of pixels");
    io.AddKeyEvent(ImGuiMod_Ctrl, true), io.AddKeyEvent(ImGuiKey_Z, true);
    frame();
    io.AddKeyEvent(ImGuiKey_Z, false), io.AddKeyEvent(ImGuiMod_Ctrl, false);
    frame();
    int after = 0;
    for (const Color p : px.canvas().pixels()) after += p.a == 255 ? 1 : 0;
    check(after == 0 && px.redo(), "Ctrl+Z (window focused) takes the stroke back; redo brings it again");
    io.AddKeyEvent(ImGuiMod_Ctrl, true), io.AddKeyEvent(ImGuiKey_S, true);
    frame();
    io.AddKeyEvent(ImGuiKey_S, false), io.AddKeyEvent(ImGuiMod_Ctrl, false);
    frame();
    const std::filesystem::path png = root / "assets" / "textures" / "Hero.png";
    check(px.key() == "textures/Hero.png" && !px.dirty() && std::filesystem::exists(png) && AssetManager::pointFiltered(png),
          "Ctrl+S saves textures/Hero.png with sharp (point) filtering");

    // The level's texture follows: same size updates the same GL texture; a resize makes a new one.
    const Texture2D before = *assets.get(assets.texture("textures/Hero.png"));
    px.push();
    px.canvas().set(0, 0, Color{1, 2, 3, 255});
    px.save(ctx);
    const Texture2D same = *assets.get(assets.texture("textures/Hero.png"));
    const uint64_t rev = assets.textureRevision();
    px.push();
    px.canvas() = px.canvas().resized(32, 16);
    px.save(ctx);
    const Texture2D bigger = *assets.get(assets.texture("textures/Hero.png"));
    check(same.id == before.id && bigger.width == 32 && assets.textureRevision() == rev + 1, "saving updates the level's texture (a new one when its size changed)");

    editor::PixelEditor other;
    check(other.open(ctx, "textures/Hero.png") && other.canvas() == px.canvas() && other.canvas().at(0, 0).r == 1 && !other.dirty(),
          "opening it again gives the same pixels, alpha and all");

    // Flipbook: frames save as one sheet (with its layout in the sidecar) and open as frames again.
    editor::PixelEditor fb;
    fb.newPicture("Walk", 8, 8);
    fb.canvas().set(0, 0, Color{255, 0, 0, 255});
    fb.addFrame(true);  // a copy...
    fb.canvas().set(1, 0, Color{0, 255, 0, 255});
    fb.addFrame(false); // ...and a blank one
    fb.canvas().set(2, 0, Color{0, 0, 255, 255});
    int cols = 0, rows = 0;
    const editor::paint::Canvas strip = fb.sheet(cols, rows);
    check(fb.frameCount() == 3 && fb.frame() == 2 && cols == 3 && rows == 1 && strip.width() == 24 && strip.at(8, 0).r == 255 && strip.at(9, 0).g == 255 &&
              strip.at(16, 0).r == 0 && strip.at(18, 0).b == 255,
          "Flipbook: three frames (a copy, a blank) lay out as a 24x8 strip");
    fb.moveFrame(-1);
    check(fb.frame() == 1 && fb.canvas().at(2, 0).b == 255, "...a frame moves earlier in the order");
    fb.undo();
    check(fb.frame() == 2 && fb.canvas().at(2, 0).b == 255 && fb.frameCount() == 3, "...and undo puts it back");
    fb.save(ctx);
    const std::string sideText = slurp(root / "assets" / "textures" / "Walk.png.texture.json");
    editor::PixelEditor back;
    check(sideText.find("\"flipbook\"") != std::string::npos && back.open(ctx, "textures/Walk.png") && back.frameCount() == 3 && back.canvas().at(0, 0).r == 255,
          "saved as a sheet with its layout; opening it gives the 3 frames back");
    for (int i = 0; i < 7; ++i) back.addFrame(false);
    (void)back.sheet(cols, rows);
    check(back.frameCount() == 10 && cols == 4 && rows == 3, "past 8 frames the sheet is a grid (4x3, the last cells left over)");
    editor::PixelEditor cut;
    cut.newPicture("Sheet", 32, 16);
    cut.canvas().set(17, 9, Color{9, 9, 9, 255});
    cut.split(4, 2, 7);
    check(cut.frameCount() == 7 && cut.canvas().width() == 8 && cut.canvas().height() == 8, "Split cuts a 32x16 sheet into 7 frames of 8x8");
    cut.setFrame(6);
    check(cut.canvas().at(1, 1).r == 9, "...in reading order (the 7th frame: second row, third column)");
    std::filesystem::remove_all(root);
}

// ---- Ctrl+Tab: the focused dock area's tabs --------------------------------------------------------

void dockTabs() {
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    const char* names[]{"Tab A", "Tab B", "Tab C"};
    bool cycled = false;
    const auto frame = [&](bool build, int cycle = 0) { // cycle: +1 / -1 at the frame's start, as the editor does
        ImGui::NewFrame();
        if (cycle) cycled = editor::cycleDockTabs(cycle > 0);
        const ImGuiID space = ImGui::GetID("TestDock");
        if (build) { // three windows docked as tabs of one area
            ImGui::DockBuilderRemoveNode(space);
            ImGui::DockBuilderAddNode(space, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(space, {800, 600});
            for (const char* n : names) ImGui::DockBuilderDockWindow(n, space);
            ImGui::DockBuilderFinish(space);
        }
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({800, 600});
        ImGui::Begin("Host", nullptr, ImGuiWindowFlags_NoDecoration);
        ImGui::DockSpace(space);
        ImGui::End();
        for (const char* n : names) {
            ImGui::Begin(n);
            ImGui::TextUnformatted(n);
            ImGui::End();
        }
        ImGui::Render();
    };
    frame(true), frame(false);
    ImGui::SetWindowFocus("Tab A");
    frame(false), frame(false);
    const auto focused = [] { return std::string(GImGui->NavWindow ? GImGui->NavWindow->Name : ""); };
    const std::string first = focused();
    const auto cycle = [&](bool fwd) {
        frame(false, fwd ? 1 : -1), frame(false), frame(false);
        return cycled;
    };
    const bool a = cycle(true);
    const std::string second = focused();
    cycle(true), cycle(true);
    const std::string wrapped = focused();
    cycle(false);
    const std::string back = focused();
    std::printf("     tabs: %s -> %s, round to %s, back to %s\n", first.c_str(), second.c_str(), wrapped.c_str(), back.c_str());
    check(a && first == "Tab A" && second == "Tab B" && wrapped == "Tab A" && back == "Tab C", "Ctrl+Tab cycles the focused dock area's tabs (Shift: backwards), wrapping round");
    io.ConfigFlags &= ~ImGuiConfigFlags_DockingEnable;
}

/// Placing by pointing (the quick menu's shapes): sits on what's under the mouse, snaps, turns, sizes,
/// places, cancels; blockout ramps and stairs collide as their own shape (convex hulls).
void placement(AssetManager& assets) {
    Scene scene(assets);
    auto& reg = scene.registry();
    const entt::entity floor = scene.create("Floor");
    reg.get<TransformComponent>(floor).position = {0, -0.5f, 0};
    reg.get<TransformComponent>(floor).scale = {20, 1, 20};
    reg.emplace<MeshRenderer>(floor).model = assets.model("builtin:cube");
    const entt::entity box = scene.create("Box");
    reg.get<TransformComponent>(box).position = {5, 1, 0};
    reg.get<TransformComponent>(box).scale = {2, 2, 2};
    reg.emplace<MeshRenderer>(box).model = assets.model("builtin:cube");

    quickmenu::PlacementTool tool([](Scene& s, const quickmenu::PlacementRequest& r) {
        const entt::entity e = s.create(r.label);
        s.registry().emplace<MeshRenderer>(e).model = s.assets().model(r.asset);
        return e;
    });
    check(tool.begin(scene, {"builtin:cube", {4, 3, 0.25f}, "Wall"}) && tool.active(), "placement starts with the thing itself");
    quickmenu::PlacementInput in;
    in.hovered = true;
    in.ray = {{1.2f, 10, 2.3f}, {0, -1, 0}};
    tool.update(scene, in);
    const entt::entity ghost = [&] {
        for (auto [e, tag] : reg.view<const Tag>().each())
            if (tag.name == "Wall") return e;
        return entt::entity{entt::null};
    }();
    const TransformComponent& t = reg.get<TransformComponent>(ghost);
    check(std::abs(t.position.y - 1.5f) < 1e-3f && std::abs(t.position.x - 1.2f) < 1e-3f && t.scale.y == 3.0f, "it sits on the floor under the mouse, at its size");
    in.ray = {{5.3f, 10, 0.2f}, {0, -1, 0}};
    tool.update(scene, in);
    check(std::abs(reg.get<TransformComponent>(ghost).position.y - (2.0f + 1.5f)) < 1e-3f, "...and on top of the box when over it");
    in.ray = {{1.2f, 10, 2.3f}, {0, -1, 0}};
    in.snap = true, in.snapMove = 0.5f, in.snapRotate = 15.0f;
    in.wheel = 1.0f;
    tool.update(scene, in);
    const TransformComponent& s = reg.get<TransformComponent>(ghost);
    Vector3 axis;
    float angle;
    QuaternionToAxisAngle(s.rotation, &axis, &angle);
    check(s.position.x == 1.0f && s.position.z == 2.5f && std::abs(angle * RAD2DEG - 15.0f) < 0.1f, "snap: the grid in x/z; the wheel turns by the snap angle");
    in.wheel = 0.0f, in.click = true, in.shift = true;
    check(tool.update(scene, in) == quickmenu::PlacementTool::Result::Placed && tool.placed() == ghost && tool.again() && !tool.active(),
          "click puts it down (Shift: the caller starts another)");
    { // A held (PadPlaceA): lifted off the surface and left there when let go: it keeps its distance from the camera
      // and follows the aim through the air (no holding needed), until a tap puts it down where it is
        tool.begin(scene, tool.request());
        quickmenu::PadPlaceA a;
        const auto frame = [&](bool pressed, bool down, Vector3 dir) {
            quickmenu::PlacementInput pad;
            pad.hovered = true, pad.ray = {{0, 2, 10}, Vector3Normalize(dir)};
            a.update(pressed, down, 0.1f, pad);
            return tool.update(scene, pad);
        };
        frame(true, true, {0, 0, -1});
        const entt::entity lifted = tool.target();
        const Vector3 first = reg.get<TransformComponent>(lifted).position;
        for (int f = 0; f < 4; ++f) frame(false, true, {0, 0, -1}); // held: into the air
        frame(false, false, {0, 0, -1});                              // let go: it stays up
        const Vector3 still = reg.get<TransformComponent>(lifted).position;
        const bool stays = tool.active() && a.air;
        frame(false, false, {0.3f, 0.2f, -1}); // look up and right, A up: it follows
        const Vector3 moved = reg.get<TransformComponent>(lifted).position;
        frame(true, true, {0.3f, 0.2f, -1});
        const bool placed = frame(false, false, {0.3f, 0.2f, -1}) == quickmenu::PlacementTool::Result::Placed; // a tap: down there
        const Vector3 at = reg.get<TransformComponent>(lifted).position;
        check(stays && placed && Vector3Distance(still, first) < 1e-3f && moved.y > first.y + 1.0f && moved.x > first.x + 1.5f && Vector3Distance(at, moved) < 1e-4f,
              "A held: into the air, and it stays there let go, following the aim; a tap puts it down there");
        quickmenu::PadPlaceA tapper;
        quickmenu::PlacementInput t1, t2;
        tapper.update(true, true, 0.016f, t1);
        tapper.update(false, false, 0.016f, t2);
        check(!t1.click && !t1.air && t2.click && !t2.air, "...and a tap puts it down on the surface, on release");
    }
    tool.begin(scene, tool.request());
    in.click = false, in.shift = false, in.cancel = true;
    const size_t before = reg.view<const Tag>().size();
    check(tool.update(scene, in) == quickmenu::PlacementTool::Result::Cancelled && reg.view<const Tag>().size() == before - 1 && reg.valid(ghost),
          "cancel removes only what was being placed");

    // A blockout ramp collides as a ramp: a ray down its middle meets the slope halfway up.
    const entt::entity ramp = scene.create("Ramp");
    reg.get<TransformComponent>(ramp).position = {-5, 0.5f, 0};
    reg.get<TransformComponent>(ramp).scale = {2, 1, 2};
    reg.emplace<MeshRenderer>(ramp).model = assets.model("builtin:wedge");
    reg.emplace<RigidBody>(ramp, RigidBody{.type = BodyType::Static});
    reg.emplace<Collider>(ramp).shape = ColliderShape::Hull;
    scene.setSimulating(true);
    scene.fixedUpdate(1.0f / 60.0f);
    const auto hit = scene.physics().raycast({-5, 5, 0}, {0, -10, 0});
    std::printf("     ramp hit at y %.3f\n", hit ? static_cast<double>(hit->point.y) : -1.0);
    check(hit && std::abs(hit->point.y - 0.5f) < 0.05f, "a Hull collider follows the mesh (the ramp's slope, not its box)");
    scene.setSimulating(false);
}

void hiding(AssetManager& assets) {
    Scene scene(assets);
    auto& reg = scene.registry();
    AudioEngine audio(AudioEngine::Output::Offline);
    Input input;
    ScriptSystem scripts(defaultAssetRoot(), input, audio);
    EditorContext ctx{scene, scripts, {}, entt::null, {}, nullptr, {}, {}, {}, {}, nullptr, {}, {}, {}, {}, {}, {}, entt::null, {}, {}, {}};
    const entt::entity box = scene.create("Box"), lid = scene.create("Lid"), other = scene.create("Other");
    reg.emplace<MeshRenderer>(box, assets.model("builtin:cube"));
    reg.emplace<MeshRenderer>(other, assets.model("builtin:cube"));
    reg.get<TransformComponent>(other).position = {5, 0, 0};
    (void)hierarchy::attach(reg, lid, box);
    const Camera3D cam{{0, 0, 6}, {0, 0, 0}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
    check(viewport::pick(scene, cam, {400, 300}, 800, 600) == box, "the box is picked before hiding");
    ctx.selection.set(box);
    editor::toggleHidden(ctx, ctx.selection.all());
    check(reg.all_of<Hidden>(box) && reg.all_of<Hidden>(lid) && !reg.all_of<Hidden>(other) && ctx.selection.empty(),
          "H hides the selection and what's attached to it, and deselects it");
    check(viewport::pick(scene, cam, {400, 300}, 800, 600) != box, "hidden things can't be picked");
    // Undo remakes entities: the hidden set (by id) puts it back.
    scene_io::fromJson(scene, scene_io::toJson(scene));
    check(!scene_io::toJson(scene).contains("Hidden"), "hiding isn't saved");
    editor::syncHidden(ctx, false);
    check(reg.view<Hidden>().size() == 2, "still hidden after the scene is reloaded (box and lid)");
    editor::syncHidden(ctx, true);
    check(reg.view<Hidden>().empty(), "Play shows everything");
    editor::syncHidden(ctx, false);
    entt::entity box2 = entt::null;
    for (auto [e, tag] : reg.view<Tag>().each())
        if (tag.name == "Box") box2 = e;
    editor::toggleHidden(ctx, std::span(&box2, 1));
    check(!reg.all_of<Hidden>(box2) && reg.view<Hidden>().empty(), "H again shows it (and its children)");
    editor::setHidden(ctx, std::span(&box2, 1), true);
    editor::showAll(ctx);
    check(reg.view<Hidden>().empty() && ctx.hidden.empty(), "Ctrl+H shows everything");

    // Browse to (Ctrl+B / the magnifier): only real files go to the Content Browser.
    std::vector<std::string> browsed;
    editor::bindBrowseTo([&](const std::string& k) { browsed.push_back(k); });
    editor::browseTo("builtin:cube"), editor::browseTo(""), editor::browseTo("materials/Brick.mat.json");
    check(browsed == std::vector<std::string>{"materials/Brick.mat.json"}, "browsing skips built-in and empty keys");
    editor::bindBrowseTo({});
}

void sequencerPreview(AssetManager& assets) {
    Scene scene(assets);
    auto& reg = scene.registry();
    AudioEngine audio(AudioEngine::Output::Offline);
    Input input;
    ScriptSystem scripts(defaultAssetRoot(), input, audio);
    EditorContext ctx{scene, scripts, {}, entt::null, {}, nullptr, {}, {}, {}, {}, nullptr, {}, {}, {}, {}, {}, {}, entt::null, {}, {}, {}};
    const entt::entity lamp = scene.create("Lamp");
    reg.emplace<Light>(lamp).intensity = 6.0f;
    editor::Sequencer sq;
    sq.open(ctx, "sequences/__test.sequence.json");
    sq.sequence().length = 2.0f;
    sq.update(ctx, 0.0f, true);
    check(sq.previewing(), "the Sequencer previews while it's open");
    ctx.selection.set(lamp);
    sq.autoKey = true;
    sq.setTime(1.0f);
    sq.update(ctx, 0.0f, true); // the selection's baseline
    reg.get<Light>(lamp).intensity = 20.0f; // as the Inspector would
    sq.update(ctx, 0.0f, true);
    const auto& tracks = sq.sequence().tracks;
    check(tracks.size() == 1 && tracks[0].component == "Light" && tracks[0].property == "intensity" && tracks[0].keys.size() == 2 &&
              tracks[0].keys[0].value.v[0] == 6.0f && tracks[0].keys[1].time == 1.0f && tracks[0].keys[1].value.v[0] == 20.0f && sq.dirty(),
          "Auto-key: changing the selection keys it at the playhead (and what it was at 0)");
    sq.restoreScene(ctx);
    check(reg.get<Light>(lamp).intensity == 6.0f, "undo steps / saving see the level's own value");
    sq.reapply(ctx);
    check(reg.get<Light>(lamp).intensity == 20.0f, "...and the preview comes back");
    sq.setTime(0.5f);
    sq.update(ctx, 0.0f, true);
    const float mid = reg.get<Light>(lamp).intensity;
    check(mid > 6.0f && mid < 20.0f, "scrubbing previews the curve");
    sq.autoKey = false;
    reg.get<Light>(lamp).intensity = 3.0f;
    sq.update(ctx, 0.0f, true);
    check(tracks[0].keys.size() == 2 && reg.get<Light>(lamp).intensity == 3.0f, "Auto-key off: an edit isn't keyed (it shows until the playhead moves)");
    sq.update(ctx, 0.0f, false); // the panel closed / Play
    check(!sq.previewing() && reg.get<Light>(lamp).intensity == 6.0f, "closing it puts the level back");
    std::filesystem::remove(assets.path("sequences/__test.sequence.json"));
}

void swagAssist() {
    const auto dir = std::filesystem::temp_directory_path() / "eng_swag_assist";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "scripts");
    std::ofstream(dir / "scripts" / "helpers.swag") << "// Adds one.\nint inc(int n)\n    return n + 1\n";
    AudioEngine audio(AudioEngine::Output::Offline);
    Input input;
    ScriptSystem scripts(dir, input, audio);
    eng::Interactions::registerTypes(); // C++ components show in the headers too
    const std::string text = R"(include "helpers"
arg Entity target
screen is hud
b is world.player(1)
// Counts up.
void bump(int times, string why)
    print why
when me.hit(other)
    other.
when tick
    hud.text("hi", 10, 
    bump(3, 
    screen.wi
)";
    code::SwagAssist a;
    a.update(scripts, "/test.swag", text);
    const auto line = [&](int n) { // 0-based line n of text
        std::stringstream ss(text);
        std::string l;
        for (int i = 0; i <= n; ++i) std::getline(ss, l);
        return l;
    };
    const auto text10 = line(10);
    const auto info = a.describe(10, text10.find("text") + 1);
    check(info && info->title.find("void text(") != std::string::npos && info->reference == "hud.text" && !info->doc.empty(),
          "Swag assist: a built-in's declaration and doc (hud.text)");
    const auto call = a.callAt(10, text10.size());
    check(call && call->name == "hud.text" && call->arg == 2 && call->params.size() >= 3, "inside a call: which function and which parameter");
    const auto mine = a.callAt(11, line(11).size());
    check(mine && mine->name == "bump" && mine->arg == 1 && mine->params[1].first == "why" && mine->doc == "Counts up.",
          "...a script's own function, with its // comment as the doc");
    const auto inc = a.describe(0, 0);
    (void)inc;
    const auto lib = a.describe(5, 6); // "bump" declaration line
    check(lib && lib->line == 6 && lib->title.find("bump") != std::string::npos, "a function declared here: its line");
    const auto members = a.complete(8, line(8).size(), "");
    const bool entityMembers = std::ranges::any_of(members, [](const code::SwagCompletion& c) { return c.insert == "destroy()" || c.insert == "x"; });
    check(entityMembers, "after a dot on a handler's parameter (other: Entity): Entity's members");
    const auto widths = a.complete(12, line(12).find("wi"), "wi");
    check(!widths.empty() && widths.front().insert == "width", "a variable aliasing a device (screen is hud) completes that device's members");
    const auto everything = a.complete(12, 4, "inc");
    check(std::ranges::any_of(everything, [](const code::SwagCompletion& c) { return c.insert == "inc("; }), "an included library's functions complete");
    const auto var = a.describe(3, 0);

    check(var && var->title.starts_with("Entity b"), "b is world.player(1): its type comes from what player() returns");
    // The headers.
    const auto headers = dir / "api";
    code::SwagAssist::writeHeaders(scripts.api(), headers, dir / "game_api");
    const auto h = code::SwagAssist::header("hud.text");
    std::string atLine;
    if (h) {
        std::ifstream f(h->first);
        for (int i = 0; i < h->second; ++i) std::getline(f, atLine);
    }
    check(h && atLine.find("void text(") != std::string::npos, "the Swag header for hud has text at the line the index says");
    const auto hands = code::SwagAssist::header("hands.strength");
    check(hands && std::filesystem::exists(headers / "Hands.swag"), "C++ game components get headers too (Hands, its fields)");
    std::ifstream hud(headers / "hud.swag");
    const std::string hudText{std::istreambuf_iterator<char>(hud), {}};
    const size_t cppAt = hudText.find("// C++ ");
    const auto link = code::SwagAssist::cppLink(hudText.substr(cppAt, hudText.find('\n', cppAt) - cppAt), scripts.api().sourceRoot);
    check(link && link->second > 0 && link->first.filename() == "ScriptSystem.cpp" && std::filesystem::exists(link->first),
          "each name links to the C++ that implements it");
    std::filesystem::remove_all(dir);
}

// Controller edit modes (editor::PadModes, R3's wheel): Precise nudges, turns, raises and copies a pick, a step at a
// time (one undo step a gesture); Paint paints and takes materials and tints; Light places, brightens and colours lights.
void padModes(AssetManager& assets) {
    using editor::PadMode;
    Scene scene(assets);
    auto& reg = scene.registry();
    const entt::entity cube = scene.create("Cube");
    reg.emplace<MeshRenderer>(cube, MeshRenderer{assets.model("builtin:cube"), WHITE, "", false});
    const Camera3D view{{0, 2, 8}, {0, 0.5f, 0}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE}; // looking down -Z: right is +X
    ImGui::NewFrame();
    ImDrawList dl(ImGui::GetDrawListSharedData());
    dl._ResetForNewFrame();
    entt::entity aim = cube;
    std::vector<std::string> steps;
    std::vector<entt::entity> removed;
    editor::PadTarget t{scene, view, {640, 360}, dl, {320, 180}, IM_COL32(255, 255, 255, 255)};
    t.aimed = [&](bool) { return aim; };
    t.free = [](entt::entity) { return true; };
    t.edited = [&](entt::entity, const std::string&, const std::string& label) { steps.push_back(label); };
    t.remove = [&](entt::entity e) { removed.push_back(e), scene.destroy(e); };
    t.say = [](const std::string&) {};
    EditorGamepad pad;
    editor::PadModes modes;
    const auto frame = [&](std::initializer_list<int> down, std::initializer_list<int> pressed, Vector2 ls = {}, Vector2 rs = {}) {
        pad.simulate(down, pressed, ls, rs);
        if (!modes.wheel(pad, t, {320, 180})) modes.update(pad, t, 1.0f / 60.0f);
    };
    // R3: the wheel; the right stick at 2 o'clock is the second slice (Precise, Build at the top); A picks it
    frame({}, {GAMEPAD_BUTTON_RIGHT_THUMB});
    const bool opened = modes.wheelOpen();
    frame({}, {}, {}, {0.866f, -0.5f});
    frame({}, {GAMEPAD_BUTTON_RIGHT_FACE_DOWN}, {}, {0.866f, -0.5f});
    check(opened && !modes.wheelOpen() && modes.mode() == PadMode::Precise, "Pad modes: R3 opens the wheel, the right stick points, A picks (Precise)");

    // Precise: A picks, the stick nudges a step (25 cm) along the level axis nearest the view, held repeats; let go: one undo step
    frame({}, {GAMEPAD_BUTTON_RIGHT_FACE_DOWN});
    const bool picked = t.selected == cube && modes.holdsLeftStick(true);
    frame({}, {}, {1, 0}); // right: +X, at once
    const float once = reg.get<TransformComponent>(cube).position.x;
    for (int f = 0; f < 30; ++f) frame({}, {}, {1, 0}); // held half a second: repeats after 0.3 s
    const float held = reg.get<TransformComponent>(cube).position.x;
    frame({}, {});
    check(picked && std::abs(once - 0.25f) < 1e-4f && held > 0.6f && std::abs(std::fmod(held, 0.25f)) < 1e-3f && steps.size() == 1,
          "Precise: A picks, the left stick nudges it a step at a time (held: repeats), one undo step when let go");
    frame({}, {GAMEPAD_BUTTON_LEFT_FACE_UP});
    frame({}, {GAMEPAD_BUTTON_RIGHT_FACE_DOWN}); // the step: 50 cm
    frame({}, {}, {0, -1});                      // up: away from the camera (-Z)
    frame({}, {});
    const Vector3 p = reg.get<TransformComponent>(cube).position;
    frame({}, {EditorGamepad::LT}); // turn -15
    const float yaw = QuaternionToEuler(reg.get<TransformComponent>(cube).rotation).y * RAD2DEG;
    check(std::abs(p.y - 0.25f) < 1e-4f && std::abs(p.z + 0.5f) < 1e-4f && std::abs(yaw + 15.0f) < 0.1f && steps.size() == 4,
          "...D-pad up raises it a step, A cycles the step, the stick forward moves it away, LT turns it 15 degrees");
    frame({}, {GAMEPAD_BUTTON_RIGHT_FACE_LEFT}); // X: a copy a step over, along the last nudge
    const entt::entity copy = t.selected;
    check(copy != cube && reg.valid(copy) && std::abs(reg.get<TransformComponent>(copy).position.z - (p.z - 0.5f)) < 1e-4f && steps.back().starts_with("Duplicate"),
          "...X copies it a step over (picked: X again, a row)");

    // Paint: RT the next material, A paints what's aimed at with it and the tint, Y takes them off something
    modes.setMode(PadMode::Paint, &t);
    frame({}, {GAMEPAD_BUTTON_RIGHT_FACE_LEFT});   // tint: red
    frame({GAMEPAD_BUTTON_RIGHT_FACE_DOWN}, {GAMEPAD_BUTTON_RIGHT_FACE_DOWN});
    const MeshRenderer& mr = reg.get<MeshRenderer>(cube);
    const bool painted = mr.tint.r == 230 && mr.tint.g == 70;
    frame({}, {});
    reg.get<MeshRenderer>(copy).tint = WHITE;
    aim = copy;
    frame({}, {GAMEPAD_BUTTON_RIGHT_FACE_UP}); // take white off the copy
    aim = cube;
    frame({GAMEPAD_BUTTON_RIGHT_FACE_DOWN}, {GAMEPAD_BUTTON_RIGHT_FACE_DOWN});
    frame({}, {});
    check(painted && ColorToInt(reg.get<MeshRenderer>(cube).tint) == ColorToInt(WHITE), "Paint: A paints the tint on, Y takes another thing's look");

    // Light: A on nothing places a light where it's aimed (6 m ahead), RT held brightens it, X changes its colour
    modes.setMode(PadMode::Light, &t);
    aim = entt::null;
    frame({}, {GAMEPAD_BUTTON_RIGHT_FACE_DOWN});
    const entt::entity lamp = t.selected;
    const bool placed = lamp != entt::null && reg.all_of<Light>(lamp);
    const float before = placed ? reg.get<Light>(lamp).intensity : 0.0f;
    for (int f = 0; f < 30; ++f) frame({EditorGamepad::RT}, {});
    frame({}, {});
    const Color was = placed ? reg.get<Light>(lamp).color : WHITE;
    frame({}, {GAMEPAD_BUTTON_RIGHT_FACE_LEFT});
    check(placed && reg.get<Light>(lamp).intensity > before * 1.5f && ColorToInt(reg.get<Light>(lamp).color) != ColorToInt(was),
          "Light: A places a light at the aim, RT held brightens it, X cycles its colour");
    // B tapped: lets go; tapped again (nothing picked): back to Build
    frame({GAMEPAD_BUTTON_RIGHT_FACE_RIGHT}, {GAMEPAD_BUTTON_RIGHT_FACE_RIGHT});
    frame({}, {});
    frame({GAMEPAD_BUTTON_RIGHT_FACE_RIGHT}, {GAMEPAD_BUTTON_RIGHT_FACE_RIGHT});
    frame({}, {});
    check(t.selected == entt::null && modes.mode() == PadMode::Build, "...B lets go of it, again goes back to Build");
    ImGui::EndFrame();
}

// Keyboard shortcuts (editor::keymap): chords read and written as text, rebound, clashes found, reset; the user's file
// keeps only what differs from the defaults, and comes back on load.
void keymapTest() {
    namespace km = editor::keymap;
    const km::Chord pilot = km::Chord::parse("Ctrl+Shift+P");
    check(pilot.key == KEY_P && pilot.ctrl && pilot.shift && !pilot.alt && pilot.text() == "Ctrl+Shift+P" && km::Chord::parse("Num+").key == KEY_KP_ADD &&
              km::Chord::parse("Alt+2").text() == "Alt+2" && km::Chord::parse("Hyper+Q").empty(),
          "Keymap: chords to text and back (modifiers, numpad keys); nonsense is none");
    check(std::string(km::label("edit.redo")) == "Ctrl+Y, Ctrl+Shift+Z" && std::string(km::label("file.save")) == "Ctrl+S", "...menus show a command's keys, both");
    const auto file = std::filesystem::temp_directory_path() / "eng_keymap_test.json";
    std::filesystem::remove(file);
    km::load(file);
    km::bind("file.save", 0, km::Chord::parse("Ctrl+Alt+S"));
    km::bind("viewport.focus", 0, km::Chord::parse("W")); // the Move tool's key too
    km::save();
    const auto clash = km::conflicts(km::Chord::parse("W"), "viewport.focus");
    check(std::string(km::label("file.save")) == "Ctrl+Alt+S" && clash.size() == 1 && clash[0]->id == "viewport.translate",
          "...rebinding changes it everywhere; the same keys on another command are a clash");
    check(km::conflicts(km::Chord::parse("Esc"), "edit.selectNone").empty(), "...but Esc to stop (only in Play) and to select none aren't");
    nlohmann::json saved = nlohmann::json::parse(std::ifstream(file));
    check(saved["bindings"].size() == 2 && saved["bindings"]["file.save"][0] == "Ctrl+Alt+S", "...the user's file keeps only what differs from the defaults");
    km::resetAll();
    km::load(file);
    const bool back = std::string(km::label("file.save")) == "Ctrl+Alt+S";
    km::reset("file.save"), km::reset("viewport.focus");
    km::save();
    saved = nlohmann::json::parse(std::ifstream(file));
    check(back && std::string(km::label("file.save")) == "Ctrl+S" && saved["bindings"].empty(), "...loading brings them back; reset returns the defaults (and empties the file)");
    km::add({"plugin.thing", "Plugins", "Do the Thing", "", {km::Chord::parse("Ctrl+T"), {}}, {}});
    check(km::find("plugin.thing") && std::string(km::label("plugin.thing")) == "Ctrl+T", "...plugins add their own commands");
    std::filesystem::remove(file);
}

/// Posing in the viewport (PoseEditing) and keying it (Sequencer::keyPose): the Demo's dummy.
void posing() {
    AssetManager assets(ENGINE_DEMO_ASSETS);
    Scene scene(assets);
    auto& reg = scene.registry();
    AudioEngine audio(AudioEngine::Output::Offline);
    Input input;
    ScriptSystem scripts(defaultAssetRoot(), input, audio);
    EditorContext ctx{scene, scripts, {}, entt::null, {}, nullptr, {}, {}, {}, {}, nullptr, {}, {}, {}, {}, {}, {}, entt::null, {}, {}, {}};
    const entt::entity hero = scene.create("Hero");
    reg.emplace<MeshRenderer>(hero).model = assets.model("models/Dummy.glb");
    ctx.selection.set(hero);
    PoseEditing pose;
    pose.enabled = true;
    const Camera3D cam{{0, 1.2f, 4}, {0, 1.0f, 0}, {0, 1, 0}, 45, CAMERA_PERSPECTIVE};
    ImGuiIO& io = ImGui::GetIO();
    const auto frame = [&] {
        ImGui::NewFrame();
        ImGuizmo::BeginFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({800, 600});
        ImGui::Begin("Viewport", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs);
        pose.frame(scene, ctx.selection, cam, {0, 0}, {800, 600}, true);
        ImGui::End();
        ImGui::Render();
    };
    frame();
    const SkinPose* p = reg.try_get<SkinPose>(hero);
    check(p && p->bones.size() == 89, "Pose on: the selected rigged character is posed outside Play (its skeleton shows)");
    const int hand = p->model->skeleton->find("hand_r");
    const Vector2 at = GetWorldToScreenEx({p->bones[static_cast<size_t>(hand)].m12, p->bones[static_cast<size_t>(hand)].m13, p->bones[static_cast<size_t>(hand)].m14}, cam, 800, 600);
    io.AddMousePosEvent(at.x, at.y);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    check(pose.boneSelected() && pose.bone() == "hand_r", "clicking a joint picks its bone (its gizmo replaces the entity's)");

    editor::Sequencer sq;
    sq.open(ctx, "sequences/__pose.sequence.json");
    sq.sequence().length = 1.0f;
    sq.update(ctx, 0.0f, true);
    sq.setTime(1.0f);
    sq.update(ctx, 0.0f, true);
    const Quaternion up = QuaternionFromAxisAngle({0, 0, 1}, -PI / 2);
    reg.emplace<BonePose>(hero).bones["upperarm_r"].rotation = up; // as a gizmo drag leaves it
    sq.keyPose(ctx, hero, "bones.upperarm_r.rotation", nlohmann::json{0, 0, 0, 1}, nlohmann::json{up.x, up.y, up.z, up.w});
    const auto& tracks = sq.sequence().tracks;
    check(tracks.size() == 1 && tracks[0].component == "BonePose" && tracks[0].kind == seq::Kind::Quat && tracks[0].keys.size() == 2,
          "a posed bone is keyed at the playhead (Auto-key or not), a rotation track from where it was");
    sq.setTime(0.5f);
    sq.update(ctx, 0.0f, true);
    const Quaternion mid = reg.get<BonePose>(hero).bones["upperarm_r"].rotation;
    check(mid.z < -0.1f && mid.z > up.z + 0.1f, "scrubbing plays the pose between its keys");
    sq.update(ctx, 0.0f, false);
    std::filesystem::remove(assets.path("sequences/__pose.sequence.json"));
}

// A click picks the top of the tree, then steps down towards what was clicked.
void clickTargets() {
    entt::registry reg;
    const entt::entity root = reg.create(), arm = reg.create(), hand = reg.create(), lone = reg.create();
    for (const entt::entity e : {root, arm, hand, lone}) reg.emplace<TransformComponent>(e);
    (void)hierarchy::attach(reg, arm, root), (void)hierarchy::attach(reg, hand, arm);
    check(viewport::clickTarget(reg, hand, entt::null) == root && viewport::clickTarget(reg, hand, lone) == root, "a click on a part selects the top");
    check(viewport::clickTarget(reg, hand, root) == arm && viewport::clickTarget(reg, hand, arm) == hand && viewport::clickTarget(reg, hand, hand) == hand,
          "clicking again steps down to what was clicked");
    check(viewport::clickTarget(reg, lone, root) == lone && viewport::clickTarget(reg, entt::null, root) == entt::null, "on its own: itself; nothing: nothing");
}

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
        clickTargets();
        changes();
        multiEdit(assets);
        playChanges(assets);
        viewportTools(assets);
        placement(assets);
        modeling();
        pixelEditor();
        dockTabs();
        hiding(assets);
        sequencerPreview(assets);
        swagAssist();
        padModes(assets);
        keymapTest();
        posing();
        ImGui::DestroyContext();
    }
    CloseWindow();
    std::printf(failures ? "FAILED (%d failed)\n" : "ALL PASSED\n", failures);
    return failures ? 1 : 0;
}
