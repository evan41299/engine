// The quick menu (hold Space over the viewport), editor commands and placing by pointing.
#include "EditorLayer.hpp"

#include <algorithm>
#include <cfloat>
#include <charconv>
#include <cmath>
#include <fstream>

#include <imgui.h>
#include <raymath.h>

#include <engine/core/Console.hpp>
#include <engine/core/Platform.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Particles.hpp>

#include "quickmenu/QuickMenuSettings.hpp"
#include <engine/scene/SceneSerializer.hpp>

#include "Assets.hpp"
#include "ModelMaterial.hpp"
#include "Pivot.hpp"

using namespace eng;

namespace {

constexpr const char* kBlockoutMaterial = "engine:materials/Blockout.mat.json";
constexpr double kHoldToOpen = 0.16; // seconds Space is held before the wheel opens (shorter: a tap)
constexpr float kMoveToOpen = 8.0f;  // ...or this far the mouse moves while it's held

ImU32 toImColor(Color c) { return IM_COL32(c.r, c.g, c.b, 255); }

std::string titleCase(std::string s) {
    if (!s.empty()) s[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

} // namespace

// ---- the `editor` device ---------------------------------------------------------------------------

const std::vector<CommandDevice>& EditorLayer::editorDevices() {
    if (!editorDevices_.empty()) return editorDevices_;
    using Args = std::span<const ScriptValue>;
    const auto place = [this](const std::string& asset, Vector3 scale, std::string& err) -> CommandResult {
        std::string key = asset;
        std::error_code ec;
        if (!key.starts_with("builtin:") && !std::filesystem::exists(project_.assets() / key, ec)) { // "prefabs/Tree" is enough
            if (std::filesystem::exists(project_.assets() / (key + ".prefab.json"), ec)) key += ".prefab.json";
            else if (std::filesystem::exists(project_.assets() / "prefabs" / (key + ".prefab.json"), ec)) key = "prefabs/" + key + ".prefab.json";
        }
        std::string label = pendingLabel_;
        if (label.empty()) label = titleCase(std::filesystem::path(key.substr(key.find(':') + 1)).stem().stem().string());
        if (!placeInto_->begin(*scene_, {key, scale, label})) err = "Can't place '" + asset + "': no such shape, prefab or model";
        return {};
    };
    CommandDevice editor{"editor", {}};
    auto& f = editor.functions;
    f.push_back({"place", {"asset:string"}, "", "Place a shape (builtin:cube, builtin:wedge...), prefab (prefabs/Tree) or model by pointing: click to put it down",
                 [place](Args a, std::string& err) { return place(std::get<std::string>(a[0]), {1, 1, 1}, err); }});
    f.push_back({"placeScaled", {"asset:string", "x:float", "y:float", "z:float"}, "", "Place it at a size (meters for the built-in shapes)",
                 [place](Args a, std::string& err) {
                     return place(std::get<std::string>(a[0]),
                                  {static_cast<float>(std::get<double>(a[1])), static_cast<float>(std::get<double>(a[2])), static_cast<float>(std::get<double>(a[3]))},
                                  err);
                 }});
    f.push_back({"placeLight", {"preset:string"}, "", "Place a point light by pointing: Warm, Cool, Bright, Candle, Torch (with a flame), Neon, Spot, Leafy (dappled spot), Siren (turning beam)",
                 [this](Args a, std::string& err) -> CommandResult {
                     const std::string& name = std::get<std::string>(a[0]);
                     const quickmenu::LightPreset* p = quickmenu::lightPreset(name);
                     if (!p) err = "There's no light preset called '" + name + "'";
                     else if (!placeInto_->begin(*scene_, {"light:" + std::string(p->name), {1, 1, 1}, pendingLabel_.empty() ? std::string(p->name) + " Light" : pendingLabel_}))
                         err = "Can't place '" + name + "'";
                     return {};
                 }});
    f.push_back({"placeVfx", {"effect:string"}, "",
                 "Place a particle effect by pointing: a built-in one (Fire, Smoke, Sparks, Embers, Magic, Dust, Confetti, Explosion, Poof) or a prefab (vfx/Torch)",
                 [this, place](Args a, std::string& err) -> CommandResult {
                     const std::string& effect = std::get<std::string>(a[0]);
                     if (!particles::preset(effect)) return place(effect, {1, 1, 1}, err);
                     if (!placeInto_->begin(*scene_, {"vfx:" + effect, {1, 1, 1}, pendingLabel_.empty() ? effect : pendingLabel_}))
                         err = "Can't place '" + effect + "'";
                     return {};
                 }});
    f.push_back({"getSelection", {}, "entities", "Everything selected (foreach e in editor.selection)", [this](Args, std::string&) -> CommandResult {
                     std::vector<EntityRef> out;
                     for (const entt::entity e : ctx_->selection.all())
                         if (scene_->registry().valid(e)) out.push_back(EntityRef{scene_->idOf(e)});
                     return out;
                 }});
    f.push_back({"getSelected", {}, "Entity", "The main selected entity, or null", [this](Args, std::string&) -> CommandResult {
                     const entt::entity e = ctx_->selection.primary();
                     return ScriptValue{EntityRef{scene_->registry().valid(e) ? scene_->idOf(e) : EntityId{}}};
                 }});
    f.push_back({"select", {"entity:Entity"}, "", "Select this entity (only it)", [this](Args a, std::string&) -> CommandResult {
                     if (const entt::entity e = scene_->find(std::get<EntityRef>(a[0]).id); e != entt::null) ctx_->selection.set(e);
                     return {};
                 }});
    f.push_back({"addToSelection", {"entity:Entity"}, "", "Select this one too", [this](Args a, std::string&) -> CommandResult {
                     if (const entt::entity e = scene_->find(std::get<EntityRef>(a[0]).id); e != entt::null) ctx_->selection.add(e);
                     return {};
                 }});
    f.push_back({"selectNone", {}, "", "Clear the selection", [this](Args, std::string&) -> CommandResult {
                     ctx_->selection.clear();
                     return {};
                 }});
    f.push_back({"dropSelection", {}, "", "Move the selection straight down onto what's under it", [this](Args, std::string&) -> CommandResult {
                     viewport::dropToSurface(*scene_, ctx_->selection);
                     return {};
                 }});
    f.push_back({"frameSelection", {}, "", "Point the camera at the selection (F)", [this](Args, std::string&) -> CommandResult {
                     focusSelection();
                     return {};
                 }});
    f.push_back({"getSnap", {}, "bool", "Snapping on (moving, turning, sizing, placing)",
                 [this](Args, std::string&) -> CommandResult { return ScriptValue{workspace_->prefs().snap}; }});
    f.push_back({"setSnap", {"on:bool"}, "", "", [this](Args a, std::string&) -> CommandResult {
                     workspace_->prefs().snap = std::get<bool>(a[0]);
                     return {};
                 }});
    f.push_back({"getGrid", {}, "float", "The snap grid in meters", [this](Args, std::string&) -> CommandResult {
                     return ScriptValue{static_cast<double>(workspace_->prefs().snapMove)};
                 }});
    f.push_back({"setGrid", {"meters:float"}, "", "", [this](Args a, std::string&) -> CommandResult {
                     workspace_->prefs().snapMove = std::max(0.01f, static_cast<float>(std::get<double>(a[0])));
                     return {};
                 }});
    // Running the level (deferred to the next frame: not from inside the command that asks).
    const auto run = [this](RunRequest r) { return [this, r](Args, std::string&) -> CommandResult { runRequest_ = r; return {}; }; };
    f.push_back({"simulate", {}, "", "Run the level with nobody in it: scripts, physics, AI tick (Stop goes back)", run(RunRequest::Simulate)});
    f.push_back({"play", {}, "", "Play: in co-op, a player for each of you, where you're looking from", run(RunRequest::Play)});
    f.push_back({"stop", {}, "", "Back to editing the level as it was", run(RunRequest::Stop)});
    f.push_back({"pivot", {"where:string"}, "int", "The selected meshes' pivot: \"center\", \"bottom\", \"top\", \"reset\" (they stay put)",
                 [this](Args a, std::string& err) -> CommandResult {
                     return ScriptValue{static_cast<int64_t>(setPivot(std::get<std::string>(a[0]), &err))};
                 }});
    f.push_back({"toggleSnap", {}, "", "Snap on / off for placing with a controller (to the grid, by the snap angle and size)",
                 [this](Args, std::string&) -> CommandResult {
                     bool& on = workspace_->prefs().padSnap;
                     on = !on;
                     eng::console().print(std::string("Controller snap ") + (on ? "on" : "off"));
                     return {};
                 }});
    f.push_back({"restart", {}, "", "Start the simulation or Play again from the level as it was", run(RunRequest::Restart)});
    f.push_back({"coop", {"on:bool"}, "", "Co-op editing: every controller gets its own view, cursor and quick menu (F8)",
                 [this](Args a, std::string&) -> CommandResult {
                     runRequest_ = std::get<bool>(a[0]) ? RunRequest::CoopOn : RunRequest::CoopOff;
                     return {};
                 }});
    editorDevices_.push_back(std::move(editor));
    return editorDevices_;
}

void EditorLayer::runEditorCommand(const std::string& command, const std::string& label, quickmenu::PlacementTool* into) {
    if ((playing() && !coop_) || command.empty()) return; // co-op: placing into a running simulation too
    quickmenu::PlacementTool& tool = into ? *into : placement_;
    tool.cancel(*scene_); // whatever was being placed goes: this replaces it
    pendingLabel_ = label;
    placeInto_ = &tool;
    const CommandOutcome out = scripts_->runCommand(*scene_, command, editorDevices());
    placeInto_ = &placement_;
    pendingLabel_.clear();
    for (const ScriptMessage& m : out.messages)
        if (m.kind == ScriptMessage::Kind::Error) TraceLog(LOG_WARNING, "QUICK MENU: %s: %s", label.c_str(), m.text.c_str());
    if (!tool.active() && !playing()) actions_->commit(); // a placement records its step when it's put down
}

// ---- what gets placed ----------------------------------------------------------------------------

entt::entity EditorLayer::spawnForPlacement(Scene& scene, const quickmenu::PlacementRequest& r) {
    auto& reg = scene.registry();
    if (r.asset.starts_with("light:")) { // a point light preset (quickmenu::lightPreset)
        const quickmenu::LightPreset* p = quickmenu::lightPreset(r.asset.substr(6));
        if (!p) return entt::null;
        const entt::entity e = scene.create(r.label.empty() ? std::string(p->name) + " Light" : r.label);
        reg.emplace<Light>(e, p->light);
        if (p->light.type == Light::Type::Spot) reg.get<TransformComponent>(e).rotation = QuaternionFromAxisAngle({1, 0, 0}, -PI / 2); // facing down
        if (p->flame) { // a small flame: the Fire effect, torch-sized
            ParticleEmitter fire = *particles::preset("Fire");
            fire.sizeStart *= 0.45f, fire.sizeEnd *= 0.45f, fire.radius *= 0.4f, fire.speed *= 0.7f, fire.rate *= 0.6f;
            reg.emplace<ParticleEmitter>(e, fire);
        }
        return e;
    }
    if (r.asset.starts_with("vfx:")) { // a built-in particle effect (particles::preset)
        const auto fx = particles::preset(r.asset.substr(4));
        if (!fx) return entt::null;
        const entt::entity e = scene.create(r.label.empty() ? r.asset.substr(4) : r.label);
        reg.emplace<ParticleEmitter>(e, *fx);
        return e;
    }
    if (r.asset.starts_with("builtin:")) { // a blockout shape: grid material, static, with a collider that fits
        const std::string shape = r.asset.substr(8);
        if (std::ranges::find(AssetManager::kBuiltinModels, r.asset) == AssetManager::kBuiltinModels.end()) return entt::null;
        const entt::entity e = scene.create(r.label.empty() ? titleCase(shape) : r.label);
        reg.emplace<MeshRenderer>(e, MeshRenderer{scene.assets().model(r.asset), WHITE, kBlockoutMaterial, true});
        reg.emplace<RigidBody>(e, RigidBody{.type = BodyType::Static});
        Collider& col = reg.emplace<Collider>(e);
        if (shape == "sphere") col.shape = ColliderShape::Sphere, col.radius = 0.5f;
        else if (shape == "plane") col.halfExtents = {0.5f, 0.01f, 0.5f};
        else if (shape != "cube") col.shape = ColliderShape::Hull; // wedge, stairs, cylinder, cone: their own shape
        return e;
    }
    const std::filesystem::path file = project_.assets() / r.asset;
    switch (kindOf(file, false)) {
    case AssetKind::Prefab: {
        std::ifstream in(file, std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        try {
            return scene_io::instantiate(scene, text);
        } catch (const std::exception& ex) {
            TraceLog(LOG_ERROR, "EDITOR: %s: %s", r.asset.c_str(), ex.what());
            return entt::null;
        }
    }
    case AssetKind::Model3D: {
        const entt::entity e = scene.create(file.stem().string());
        reg.emplace<MeshRenderer>(e, scene.assets().model(r.asset)).material = editor::modelMaterial(project_.assets(), r.asset); // a glTF's own look
        return e;
    }
    default: return entt::null;
    }
}

// ---- the wheel -------------------------------------------------------------------------------------

void EditorLayer::buildQuickMenu() { buildQuickMenu(radial_, quickItems_, spaceDownMouse_, lastChoice_, false); }

void EditorLayer::buildQuickMenu(quickmenu::RadialMenu& radial, std::vector<std::vector<QuickItem>>& quickItems, ImVec2 at,
                                 std::optional<quickmenu::Choice> last, bool coop) {
    std::vector<quickmenu::Section> sections;
    quickItems.clear();
    if (coop) { // first: running the level, together
        quickmenu::Section sec{"Co-op", IM_COL32(255, 196, 60, 255), {}, ""};
        std::vector<QuickItem> items;
        const auto add = [&](const char* label, const char* icon, const char* command) {
            sec.items.push_back({label, icon});
            items.push_back({label, command});
        };
        if (!playing()) add("Simulate", "play", "editor.simulate()"), add("Play", "player", "editor.play()");
        else add("Stop", "stop", "editor.stop()"), add("Restart", "restart", "editor.restart()"), add("Play", "player", "editor.play()");
        add(workspace_->prefs().padSnap ? "Snap: on" : "Snap: off", "grid", "editor.toggleSnap()");
        add("Leave co-op", "close", "editor.coop(false)");
        sections.push_back(std::move(sec));
        quickItems.push_back(std::move(items));
    } else if (pad_.active()) { // opened with a controller: its snap
        sections.push_back({"Controller", IM_COL32(255, 196, 60, 255), {{workspace_->prefs().padSnap ? "Snap: on" : "Snap: off", "grid"}}, ""});
        quickItems.push_back({{"Snap", "editor.toggleSnap()"}});
    }
    for (const QuickMenuSection& s : project_.quickMenu.sections) {
        if (s.hidden) continue;
        quickmenu::Section sec{s.name, toImColor(s.color), {}, "Add some in Project Settings > Quick Menu"};
        std::vector<QuickItem> items;
        for (const QuickMenuItem& i : s.items) {
            if (sec.items.size() >= QuickMenu::kMaxItems) break;
            sec.items.push_back({i.label, i.icon});
            items.push_back({i.label, i.command});
        }
        if (!s.folder.empty()) { // every prefab in the folder too, by name
            std::error_code ec;
            std::vector<std::filesystem::path> found;
            for (const auto& entry : std::filesystem::directory_iterator(project_.assets() / s.folder, ec))
                if (entry.path().string().ends_with(".prefab.json")) found.push_back(entry.path());
            std::ranges::sort(found);
            for (const auto& p : found) {
                if (sec.items.size() >= QuickMenu::kMaxItems) break;
                const std::string name = p.filename().string().substr(0, p.filename().string().size() - 12);
                sec.items.push_back({name, "prefab"});
                items.push_back({name, "editor.place(\"" + s.folder + "/" + name + ".prefab.json\")"});
            }
        }
        sections.push_back(std::move(sec));
        quickItems.push_back(std::move(items));
    }
    if (last && (last->section >= static_cast<int>(sections.size()) ||
                 last->item >= static_cast<int>(sections[static_cast<size_t>(last->section)].items.size())))
        last.reset();
    radial.open(at, std::move(sections), last);
}

bool EditorLayer::holdToDelete(float& held, bool down, float dt, ImDrawList& dl, ImVec2 at, ImU32 color) {
    return editor::holdRing(held, down, dt, dl, at, color);
}

bool EditorLayer::quickMenuFrame(ImVec2 min, ImVec2 size, bool imageHovered) {
    ImGuiIO& io = ImGui::GetIO();
    const Workspace::Prefs& prefs = workspace_->prefs();

    // Space: press over the viewport, hold to open the wheel, release to choose. A quick tap: the last again.
    if (!spaceHeld_ && !radial_.isOpen() && imageHovered && !io.WantTextInput && !camera_.capturingMouse() && !ImGui::IsAnyItemActive() &&
        ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
        spaceHeld_ = true;
        spaceDownAt_ = ImGui::GetTime();
        spaceDownMouse_ = io.MousePos;
    }
    // LT: the wheel in the middle of the view, the left stick picks (see EditorGamepad).
    const ImVec2 middle{min.x + size.x / 2.0f, min.y + size.y / 2.0f};
    if (pad_.pressed(EditorGamepad::LT) && !spaceHeld_) {
        if (radial_.isOpen()) {
            radial_.close();
        } else {
            placement_.cancel(*scene_);
            spaceDownMouse_ = padCursor_ = middle;
            buildQuickMenu();
            padMenu_ = radial_.isOpen();
            return true;
        }
    }
    if (spaceHeld_) {
        const bool down = ImGui::IsKeyDown(ImGuiKey_Space);
        const float dx = io.MousePos.x - spaceDownMouse_.x, dy = io.MousePos.y - spaceDownMouse_.y;
        if (!radial_.isOpen() && down && (ImGui::GetTime() - spaceDownAt_ > kHoldToOpen || dx * dx + dy * dy > kMoveToOpen * kMoveToOpen))
            buildQuickMenu();
        if (!down) {
            spaceHeld_ = false;
            if (radial_.isOpen() && !padMenu_ && !menuKeys_ && dx * dx + dy * dy < 36.0f) { // let go without pointing (a trackpad
                menuSticky_ = true;                                                         // is often off while a key is held):
                radial_.setClickToChoose(true);                                             // it stays open, click to choose
            }
            if (!radial_.isOpen() && !lastCommand_.empty()) runEditorCommand(lastCommand_, lastLabel_);
        }
    }

    if (radial_.isOpen()) {
        if (padMenu_) { // a half push points at a section, a full one at its items; letting go keeps the pick
            const Vector2 st = pad_.leftStick();
            if (const float l = EditorGamepad::len(st); l > 0.35f) {
                const float r = l < 0.8f ? (quickmenu::RadialMenu::kHole + quickmenu::RadialMenu::kRing) / 2.0f : quickmenu::RadialMenu::kItems;
                padCursor_ = {middle.x + st.x / l * r, middle.y + st.y / l * r};
            }
        }
        quickmenu::MenuInput in{padMenu_ ? padCursor_ : io.MousePos, io.DeltaTime};
        in.left = ImGui::IsKeyPressed(ImGuiKey_LeftArrow), in.right = ImGui::IsKeyPressed(ImGuiKey_RightArrow);
        in.up = ImGui::IsKeyPressed(ImGuiKey_UpArrow), in.down = ImGui::IsKeyPressed(ImGuiKey_DownArrow);
        for (int k = 0; k < 9; ++k)
            if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + k), false) || ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_Keypad1 + k), false))
                in.number = k + 1;
        in.cancel = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        menuKeys_ |= in.left || in.right || in.up || in.down || in.number > 0;
        in.release = padMenu_      ? pad_.pressed(EditorGamepad::RT) || pad_.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN)
                     : menuSticky_ ? ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsKeyPressed(ImGuiKey_Space, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false)
                                   : !ImGui::IsKeyDown(ImGuiKey_Space);
        in.cancel |= menuSticky_ && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        in.cancel |= padMenu_ && pad_.pressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT);
        in.left |= pad_.pressed(GAMEPAD_BUTTON_LEFT_FACE_LEFT), in.right |= pad_.pressed(GAMEPAD_BUTTON_LEFT_FACE_RIGHT);
        in.up |= pad_.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP), in.down |= pad_.pressed(GAMEPAD_BUTTON_LEFT_FACE_DOWN);
        if (const auto choice = radial_.update(in)) {
            lastChoice_ = *choice;
            const QuickItem& item = quickItems_[static_cast<size_t>(choice->section)][static_cast<size_t>(choice->item)];
            if (item.command != "editor.toggleSnap()") lastCommand_ = item.command, lastLabel_ = item.label; // RT repeats placing, not toggling
            runEditorCommand(item.command, item.label);
        }
        if (!radial_.isOpen()) padMenu_ = menuSticky_ = menuKeys_ = false;
        radial_.draw(*ImGui::GetForegroundDrawList()); // over everything: near an edge it may pass the viewport
        return true;
    }
    padMenu_ = menuSticky_ = menuKeys_ = false;

    if (placement_.active()) {
        quickmenu::PlacementInput in;
        const bool pad = pad_.active(); // the crosshair aims
        const ImVec2 aim = pad ? middle : io.MousePos;
        in.ray = GetScreenToWorldRayEx({aim.x - min.x, aim.y - min.y}, renderCam_, viewportW_, viewportH_);
        in.hovered = imageHovered || pad;
        in.click = imageHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        in.enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
        in.cancel = (imageHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        in.shift = io.KeyShift, in.alt = io.KeyAlt;
        in.wheel = imageHovered ? io.MouseWheel : 0.0f;
        in.toggleAlign = ImGui::IsKeyPressed(ImGuiKey_N, false) || pad_.pressed(GAMEPAD_BUTTON_RIGHT_FACE_UP);
        // Pad: A / RT put it down, X and keep placing, B cancel (something moved goes back), LB / RB and
        // D-pad left/right turn, D-pad up/down size.
        const bool keepOn = pad_.pressed(GAMEPAD_BUTTON_RIGHT_FACE_LEFT);
        in.click |= pad_.pressed(EditorGamepad::RT) || keepOn;
        if (pad_.active()) padPlaceA_.update(pad_.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN), pad_.down(GAMEPAD_BUTTON_RIGHT_FACE_DOWN), io.DeltaTime, in); // tap: down; held: into the air
        in.shift |= keepOn;
        in.cancel |= pad_.pressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT);
        if (const int turn = pad_.pressed(GAMEPAD_BUTTON_LEFT_FACE_RIGHT) - pad_.pressed(GAMEPAD_BUTTON_LEFT_FACE_LEFT)) in.wheel = static_cast<float>(turn); // a snap step
        in.turn = pad_.shoulderTurn(io.DeltaTime); // LB / RB: smooth while held
        if (const int grow = pad_.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP) - pad_.pressed(GAMEPAD_BUTTON_LEFT_FACE_DOWN)) in.wheel = static_cast<float>(grow), in.shift = true;
        in.snap = pad_.active() ? prefs.padSnap : prefs.snap != io.KeyCtrl; // Ctrl inverts, as for the gizmo; a controller has its own
        in.snapMove = prefs.snapMove, in.snapRotate = prefs.snapRotate, in.snapScale = prefs.snapScale;
        const auto placed = placement_.update(*scene_, in);
        if (placed != quickmenu::PlacementTool::Result::Active) padPlaceA_ = {}; // the next thing starts on the surface
        if (placed == quickmenu::PlacementTool::Result::Placed) {
            ctx_->selection.set(placement_.placed());
            actions_->commit();
            if (placement_.again()) placement_.begin(*scene_, placement_.request()); // Shift-click: the next one
        }
        placement_.drawHint(*ImGui::GetWindowDrawList(), min, size, pad);
        return true;
    }

    // Pad, nothing on: RT does the last choice again; A picks what's under the crosshair and moves it; B held deletes
    // it; D-pad left / right undo / redo (as in co-op editing).
    ImDrawList& dl = *ImGui::GetWindowDrawList();
    if (const double left = padToastUntil_ - ImGui::GetTime(); left > 0.0 && pad_.active()) {
        const auto a = static_cast<unsigned char>(std::min(left / 0.4, 1.0) * 255.0);
        const ImVec2 ts = ImGui::CalcTextSize(padToast_.c_str()), tp{middle.x - ts.x / 2.0f, min.y + size.y * 0.68f};
        dl.AddRectFilled({tp.x - 8, tp.y - 4}, {tp.x + ts.x + 8, tp.y + ts.y + 4}, IM_COL32(10, 12, 16, a * 200 / 255), 5.0f);
        dl.AddText(tp, IM_COL32(255, 255, 255, a), padToast_.c_str());
    }
    const auto toast = [this](std::string text) { padToast_ = std::move(text), padToastUntil_ = ImGui::GetTime() + 1.8; };
    auto& reg = scene_->registry();
    const auto nameOf = [&](entt::entity e) { const auto* tag = reg.try_get<eng::Tag>(e); return tag ? tag->name : std::string("it"); };
    const auto aimed = [&] { return viewport::pick(*scene_, renderCam_, {size.x / 2.0f, size.y / 2.0f}, viewportW_, viewportH_); };
    ctx_->selection.prune(reg);
    // The pad's mode (R3: the wheel): Build is what follows; the others are editor::PadModes, through the editor's undo.
    if (pad_.active()) {
        editor::PadTarget target{*scene_, renderCam_, size, dl, middle, IM_COL32(110, 190, 255, 255)};
        target.selected = ctx_->selection.primary();
        target.aimed = [&](bool whole) {
            entt::entity e = aimed();
            if (whole)
                for (entt::entity up = e; up != entt::null; up = eng::hierarchy::parentOf(reg, up)) e = up;
            return e;
        };
        target.free = [](entt::entity) { return true; };
        target.edited = [this](entt::entity, const std::string&, const std::string&) { actions_->commit(); };
        target.remove = [this, &toast, &nameOf](entt::entity e) {
            toast("Deleted " + nameOf(e) + "   (D-pad left: undo)");
            ctx_->selection.set(e);
            actions_->remove();
        };
        target.say = [&toast](const std::string& text) { toast(text); };
        padModes_.drawChip(dl, {middle.x, min.y}, IM_COL32(110, 190, 255, 255));
        const entt::entity before = target.selected;
        const bool mine = padModes_.wheel(pad_, target, middle) || padModes_.update(pad_, target, io.DeltaTime);
        if (target.selected != before) target.selected != entt::null && reg.valid(target.selected) ? ctx_->selection.set(target.selected) : ctx_->selection.clear();
        if (mine) return true;
    }
    const entt::entity sel = ctx_->selection.primary();
    const float bWas = padBHeld_;
    if (pad_.active() && holdToDelete(padBHeld_, pad_.down(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT), io.DeltaTime, dl, middle, IM_COL32(235, 80, 70, 255))) {
        // B held: delete what's picked, or what's under the crosshair
        if (const entt::entity e = sel != entt::null ? sel : aimed(); e != entt::null) {
            toast("Deleted " + nameOf(e) + "   (D-pad left: undo)");
            if (sel == entt::null) ctx_->selection.set(e);
            actions_->remove();
        } else {
            toast("Nothing there");
        }
        return true;
    }
    if (pad_.active() && !pad_.down(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT) && bWas > 0.0f && sel != entt::null) return ctx_->selection.clear(), true; // B tapped: let go
    if (padBHeld_ != 0.0f) return true; // B down: the sticks still fly, the buttons wait
    if (pad_.pressed(GAMEPAD_BUTTON_RIGHT_FACE_LEFT)) { // X: a copy beside the pick (or what's aimed at), picked
        if (const entt::entity e = sel != entt::null ? sel : aimed(); e != entt::null) {
            const entt::entity copy = duplicateBeside(e, renderCam_);
            ctx_->selection.set(copy);
            actions_->commit();
            toast("Copy of " + nameOf(e) + "   (X again: another)");
        }
        return true;
    }
    if (pad_.pressed(GAMEPAD_BUTTON_LEFT_FACE_LEFT) || pad_.pressed(GAMEPAD_BUTTON_LEFT_FACE_RIGHT)) {
        const bool undo = pad_.pressed(GAMEPAD_BUTTON_LEFT_FACE_LEFT);
        if (undo ? !mode().undo(*ctx_) : !mode().redo(*ctx_)) undo ? actions_->undo() : actions_->redo();
        ctx_->selection.prune(scene_->registry());
        toast(undo ? "Undo" : "Redo");
        return true;
    }
    if (pad_.pressed(EditorGamepad::RT) && !lastCommand_.empty()) {
        runEditorCommand(lastCommand_, lastLabel_);
        return true;
    }
    // A: tap picks the part under the crosshair (selects it), hold (kCoopHoldWhole) the whole thing it's part of; a tap
    // on what's picked already moves it, on nothing lets go.
    if (padAHeld_ >= 0.0f || pad_.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) {
        padAHeld_ = padAHeld_ < 0.0f ? 0.0f : padAHeld_ + io.DeltaTime;
        const bool whole = padAHeld_ >= kCoopHoldWhole;
        if (!whole && pad_.down(GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) return true;
        padAHeld_ = -1.0f;
        entt::entity e = aimed();
        if (whole)
            for (entt::entity up = e; up != entt::null; up = eng::hierarchy::parentOf(reg, up)) e = up;
        bool onPick = false;
        for (entt::entity x = e; x != entt::null && sel != entt::null && !whole; x = eng::hierarchy::parentOf(reg, x)) onPick |= x == sel;
        if (e == entt::null) {
            if (sel != entt::null) ctx_->selection.clear(), toast("Let go");
        } else if (onPick) {
            if (placement_.adopt(*scene_, sel, nameOf(sel))) return true;
        } else {
            ctx_->selection.set(e);
            toast((whole ? "Whole " : "") + nameOf(e) + ":  A move   X duplicate   hold B delete");
        }
        return true;
    }
    return false;
}

entt::entity EditorLayer::duplicateBeside(entt::entity e, const Camera3D& view) {
    auto& reg = scene_->registry();
    const entt::entity copy = eng::scene_io::instantiate(*scene_, eng::scene_io::entityToJson(*scene_, e));
    if (const entt::entity parent = eng::hierarchy::parentOf(reg, e); parent != entt::null) reg.emplace<eng::Parent>(copy, parent); // local pose copied as-is
    BoundingBox b{{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    for (const entt::entity x : eng::hierarchy::subtree(reg, e))
        if (reg.all_of<eng::MeshRenderer>(x)) {
            const BoundingBox xb = viewport::worldBounds(*scene_, x);
            b.min = Vector3Min(b.min, xb.min), b.max = Vector3Max(b.max, xb.max);
        }
    if (b.min.x > b.max.x) b = {{-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}}; // nothing drawn: a metre
    const Vector3 f = Vector3Subtract(view.target, view.position);
    const bool alongX = std::abs(f.z) >= std::abs(f.x); // the view's right (-f.z, 0, f.x), snapped to a level axis
    const float sign = alongX ? (-f.z >= 0.0f ? 1.0f : -1.0f) : (f.x >= 0.0f ? 1.0f : -1.0f);
    const Vector3 step = alongX ? Vector3{sign * (b.max.x - b.min.x), 0, 0} : Vector3{0, 0, sign * (b.max.z - b.min.z)};
    eng::hierarchy::setWorldPosition(reg, copy, Vector3Add(eng::hierarchy::worldPose(reg, copy).position, step));
    return copy;
}

int EditorLayer::setPivot(std::string_view where, std::string* why) {
    auto& reg = scene_->registry();
    std::vector<std::string_view> words;
    for (size_t at = 0; at < where.size();) {
        const size_t end = std::min(where.find(' ', at), where.size());
        if (end > at) words.push_back(where.substr(at, end - at));
        at = end + 1;
    }
    const std::string_view how = words.empty() ? std::string_view{} : words[0];
    Vector3 point{};
    if (how == "set") {
        float v[3]{};
        for (int i = 0; i < 3; ++i)
            if (static_cast<size_t>(i + 1) >= words.size() || std::from_chars(words[static_cast<size_t>(i + 1)].data(), words[static_cast<size_t>(i + 1)].data() + words[static_cast<size_t>(i + 1)].size(), v[i]).ec != std::errc{}) {
                if (why) *why = "pivot.set needs x y z";
                return 0;
            }
        point = {v[0], v[1], v[2]};
    } else if (how != "center" && how != "bottom" && how != "top" && how != "reset") {
        if (why) *why = "Pivot: center, bottom, top, reset or set x y z";
        return 0;
    }
    int n = 0;
    for (const entt::entity e : ctx_->selection.all()) {
        const auto* mr = reg.valid(e) ? reg.try_get<MeshRenderer>(e) : nullptr;
        const Model* model = mr ? scene_->assets().get(mr->model) : nullptr;
        if (!model) continue;
        const std::optional<Vector3> p = how == "set" ? point : how == "reset" ? Vector3{} : editor::pivotOf(*model, how);
        if (p && editor::movePivot(*scene_, e, *p)) ++n;
    }
    if (n == 0 && why) *why = ctx_->selection.size() ? "Nothing to change (no mesh selected, or the pivot is there already)" : "Select a mesh first";
    if (n) actions_->commit();
    return n;
}
