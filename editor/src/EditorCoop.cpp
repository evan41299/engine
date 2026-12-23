// Running the level (simulate / play / restart), the console's editor commands, and co-op editing:
// every controller gets its own view, cursor, quick menu and placement, split screen, full window (F8).
#include "EditorLayer.hpp"

#include <algorithm>
#include <charconv>

#include <imgui.h>
#include <raymath.h>

#include <engine/core/Application.hpp>
#include <engine/core/Console.hpp>
#include <engine/render/GameView.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/script/ScriptSystem.hpp>

#include "EditActions.hpp"
#include "ViewportTools.hpp"
#include "RenderImage.hpp"
#include "panels/Panels.hpp"

using namespace eng;

namespace {
constexpr Color kMemberColors[]{{70, 150, 255, 255}, {255, 90, 80, 255}, {90, 220, 110, 255}, {255, 205, 60, 255}};
ImU32 im(Color c, unsigned char a = 255) { return IM_COL32(c.r, c.g, c.b, a); }
} // namespace

// ---- running the level ----------------------------------------------------------------------------

void EditorLayer::simulate() { play({.players = 0}); }

void EditorLayer::restart() {
    const RunMode again = runMode_;
    if (playing()) stop();
    if (again == RunMode::Simulate) simulate();
    else if (again == RunMode::CoopPlay && coop_ && !coopMembers_.empty()) playCoop();
    else play();
}

void EditorLayer::playCoop() {
    PlayStart how;
    how.players = std::clamp(static_cast<int>(coopMembers_.size()), 1, kMaxPlayers);
    for (size_t i = 0; i < coopMembers_.size() && i < kMaxPlayers; ++i) { // where each was looking from, facing that way
        const Camera3D& cam = coopMembers_[i]->camera.camera();
        const Vector3 fwd = Vector3Subtract(cam.target, cam.position);
        const float yaw = std::atan2(-fwd.x, -fwd.z);
        how.at[i] = std::pair{Vector3Subtract(cam.position, {0, 0.6f, 0}), QuaternionFromAxisAngle({0, 1, 0}, yaw)};
    }
    play(how);
}

void EditorLayer::applyRunRequest() {
    const RunRequest r = std::exchange(runRequest_, RunRequest::None);
    if (r == RunRequest::None) return;
    for (auto& m : coopMembers_) m->placement.cancel(*scene_), m->radial.close(); // nothing half-placed across a reload
    switch (r) {
    case RunRequest::Simulate:
        if (playing()) stop();
        simulate();
        break;
    case RunRequest::Play:
        if (playing()) stop();
        if (coop_ && !coopMembers_.empty()) playCoop();
        else play();
        break;
    case RunRequest::Stop:
        if (playing()) stop();
        break;
    case RunRequest::Restart: restart(); break;
    case RunRequest::CoopOn: setCoop(true); break;
    case RunRequest::CoopOff: setCoop(false); break;
    case RunRequest::None: break;
    }
}

// ---- the console's editor commands ----------------------------------------------------------------

void EditorLayer::registerConsole() {
    Console& c = console();
    const auto request = [this](RunRequest r) { return [this, r](Console::Args) { runRequest_ = r; }; };
    c.add({"play", "", "Play the level (in co-op: a player for each controller, where they're looking from)", request(RunRequest::Play)});
    c.add({"simulate", "", "Run the level with nobody in it: scripts, physics and AI tick; you keep editing", request(RunRequest::Simulate)});
    c.add({"stop", "", "Back to editing, the level as it was", request(RunRequest::Stop)});
    c.add({"restart", "", "Stop and start the same way again (Play, simulate or co-op Play)", request(RunRequest::Restart)});
    c.add({"pause", "", "Pause or resume Play", [this](Console::Args) { paused_ = playing() && !paused_; }});
    c.add({"step", "", "One step while paused", [this](Console::Args) { paused_ = stepOnce_ = playing(); }});
    c.add({"coop", "[0/1]", "Co-op editing: every controller gets its own view, cursor and quick menu (F8)", [this](Console::Args a) {
               const bool on = a.empty() ? !coop_ : a[0] == "1" || a[0] == "on" || a[0] == "true";
               runRequest_ = on ? RunRequest::CoopOn : RunRequest::CoopOff;
           }});
    c.add({"timescale", "<scale>", "Game speed in Play: 0.5 half, 2 double", [this](Console::Args a) {
               float s = 1.0f;
               if (!a.empty() && std::from_chars(a[0].data(), a[0].data() + a[0].size(), s).ec == std::errc{} && playing()) scene_->setTimeScale(s);
               console().print("timescale = " + std::to_string(playing() ? scene_->timeScale() : 1.0f) + (playing() ? "" : " (only in Play)"));
           }});
    c.add({"save", "", "Save the level", [this](Console::Args) { save(); }});
    c.add({"open", "<scenes/Level.scene.json>", "Open a level", [this](Console::Args a) {
               if (a.empty()) return console().error("open which? (a path under assets)");
               openScene(project_.assets() / a[0]);
           }});
    // Anything else: a line of Swag, with the editor device (editor.setGrid(0.25), editor.place("builtin:cube")).
    c.setFallback([this](std::string_view line) {
        const CommandOutcome out = scripts_->runCommand(*scene_, std::string(line), editorDevices());
        for (const ScriptMessage& m : out.messages) m.kind == ScriptMessage::Kind::Error ? console().error(m.text) : console().print(m.text);
        if (!playing()) actions_->commit();
        return true;
    });
}

// ---- co-op editing --------------------------------------------------------------------------------

void EditorLayer::setCoop(bool on) {
    if (coop_ == on) return;
    if (on) {
        if (modeName_ != "Selection") setMode("Selection");
        placement_.cancel(*scene_), radial_.close();
        coop_ = true;
        if (!IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE) && !IsWindowFullscreen()) ToggleBorderlessWindowed(), coopBorderless_ = true;
        console().print("Co-op editing: each controller gets a view. LT quick menu, A grab, RT repeat, L3 play. F8 leaves.");
    } else {
        for (auto& m : coopMembers_) m->placement.cancel(*scene_);
        coopMembers_.clear();
        coop_ = false;
        if (coopBorderless_) ToggleBorderlessWindowed(), coopBorderless_ = false;
    }
}

void EditorLayer::coopUpdate(float dt) {
    // One member per connected controller, in pad order; they keep their camera while connected.
    for (int g = 0; g < 4; ++g) {
        const auto it = std::ranges::find_if(coopMembers_, [g](const auto& m) { return m->pad == g; });
        const bool there = IsGamepadAvailable(g);
        if (there && it == coopMembers_.end()) {
            auto m = std::make_unique<CoopMember>([this](Scene& s, const quickmenu::PlacementRequest& r) { return spawnForPlacement(s, r); });
            m->pad = g, m->color = kMemberColors[g], m->camera = camera_;
            coopMembers_.push_back(std::move(m));
            std::ranges::sort(coopMembers_, {}, [](const auto& x) { return x->pad; });
        } else if (!there && it != coopMembers_.end()) {
            (*it)->placement.cancel(*scene_);
            coopMembers_.erase(it);
        }
    }
    for (auto& m : coopMembers_) m->input.update(m->pad);
    if (playing() && runMode_ == RunMode::CoopPlay) { // the game has the pads; Share (Back + Start): back to editing
        if (std::ranges::any_of(coopMembers_, [](const auto& m) { return m->input.sharePressed(); })) runRequest_ = RunRequest::Stop;
        return;
    }
    for (auto& m : coopMembers_) {
        EditorGamepad& in = m->input;
        if (in.pressed(GAMEPAD_BUTTON_LEFT_THUMB)) runRequest_ = RunRequest::Play; // L3: play, all of us
        if (in.pressed(GAMEPAD_BUTTON_RIGHT_THUMB)) m->fast = !m->fast;
        if (m->radial.isOpen()) continue; // the wheel has the stick
        const bool placing = m->placement.active(); // LB / RB and the D-pad turn and size it
        const float rise = placing ? 0.0f : (in.down(GAMEPAD_BUTTON_RIGHT_TRIGGER_1) ? 1.0f : 0.0f) - (in.down(GAMEPAD_BUTTON_LEFT_TRIGGER_1) ? 1.0f : 0.0f);
        m->camera.padFly(in.leftStick(), in.rightStick(), rise, m->fast, dt);
        if (!placing) {
            if (in.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP)) m->camera.scaleFlySpeed(1.25f);
            if (in.pressed(GAMEPAD_BUTTON_LEFT_FACE_DOWN)) m->camera.scaleFlySpeed(0.8f);
        }
    }
}

bool EditorLayer::coopRender(float blend) {
    if (playing() && runMode_ == RunMode::CoopPlay) return false; // the game's own split screen
    std::vector<Camera3D> cams;
    for (const auto& m : coopMembers_) cams.push_back(m->camera.camera());
    if (cams.empty()) cams.push_back(camera_.camera());
    const viewport::OverlayFlags flags = overlayFlags();
    viewportImage_ = gameView_->renderCameras(*scene_, blend, std::max(viewportW_, 1), std::max(viewportH_, 1), cams, [this, flags](size_t) {
        if (!playing()) DrawGrid(40, 1.0f);
        for (const auto& m : coopMembers_) m->placement.drawWorld(*scene_);
        viewport::drawHelpers(*scene_, ctx_->selection, flags);
    });
    renderCam_ = cams.front();
    gameCamActive_ = false;
    return true;
}

void EditorLayer::coopImGui() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                       ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse;
    ImGui::Begin("##coop", nullptr, flags);
    ImGui::PopStyleVar(2);
    const ImVec2 size = ImGui::GetContentRegionAvail();
    viewportW_ = static_cast<int>(size.x), viewportH_ = static_cast<int>(size.y);
    const bool gameRunning = playing() && runMode_ == RunMode::CoopPlay;
    if (viewportImage_.id) renderImage(viewportImage_, size);
    else ImGui::Dummy(size);
    const ImVec2 min = ImGui::GetItemRectMin();
    viewportHovered_ = ImGui::IsItemHovered();
    if (gameRunning && !console_.open()) app_->allowInputThroughUi(); // keyboard players too
    ImDrawList& dl = *ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const Workspace::Prefs& prefs = workspace_->prefs();
    const auto views = gameView_->views();

    for (size_t i = 0; i < coopMembers_.size() && !gameRunning; ++i) {
        CoopMember& m = *coopMembers_[i];
        if (i >= views.size()) break;
        const Rectangle r = views[i].rect;
        const ImVec2 o{min.x + r.x, min.y + r.y}, sz{r.width, r.height}, c{o.x + sz.x / 2.0f, o.y + sz.y / 2.0f};
        const ImU32 col = im(m.color);
        // Their frame, name and cursor.
        dl.AddRect(o, {o.x + sz.x, o.y + sz.y}, col, 0.0f, 0, 3.0f);
        const std::string tag = "P" + std::to_string(m.pad + 1) + (m.fast ? "  fast" : "");
        dl.AddRectFilled({o.x + 6, o.y + 6}, {o.x + 16 + ImGui::CalcTextSize(tag.c_str()).x, o.y + 10 + ImGui::GetFontSize()}, im(m.color, 200), 4.0f);
        dl.AddText({o.x + 11, o.y + 8}, IM_COL32(15, 15, 20, 255), tag.c_str());
        if (!m.radial.isOpen())
            for (const ImU32 cc : {IM_COL32(0, 0, 0, 170), col}) {
                const float w = cc == col ? 2.0f : 4.0f;
                dl.AddLine({c.x - 11, c.y}, {c.x - 4, c.y}, cc, w), dl.AddLine({c.x + 4, c.y}, {c.x + 11, c.y}, cc, w);
                dl.AddLine({c.x, c.y - 11}, {c.x, c.y - 4}, cc, w), dl.AddLine({c.x, c.y + 4}, {c.x, c.y + 11}, cc, w);
            }

        EditorGamepad& in = m.input;
        // LT: their wheel, in the middle of their view, with the Co-op section.
        if (in.pressed(EditorGamepad::LT)) {
            if (m.radial.isOpen()) {
                m.radial.close();
            } else {
                m.placement.cancel(*scene_);
                m.menuCursor = c;
                buildQuickMenu(m.radial, m.items, c, m.lastChoice, true);
                continue;
            }
        }
        if (m.radial.isOpen()) {
            if (const Vector2 st = in.leftStick(); EditorGamepad::len(st) > 0.35f) {
                const float l = EditorGamepad::len(st);
                const float rr = l < 0.8f ? (quickmenu::RadialMenu::kHole + quickmenu::RadialMenu::kRing) / 2.0f : quickmenu::RadialMenu::kItems;
                m.menuCursor = {c.x + st.x / l * rr, c.y + st.y / l * rr};
            }
            quickmenu::MenuInput mi{m.menuCursor, io.DeltaTime};
            mi.release = in.pressed(EditorGamepad::RT) || in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
            mi.cancel = in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT);
            mi.left = in.pressed(GAMEPAD_BUTTON_LEFT_FACE_LEFT), mi.right = in.pressed(GAMEPAD_BUTTON_LEFT_FACE_RIGHT);
            mi.up = in.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP), mi.down = in.pressed(GAMEPAD_BUTTON_LEFT_FACE_DOWN);
            if (const auto choice = m.radial.update(mi)) {
                m.lastChoice = *choice;
                const QuickItem& item = m.items[static_cast<size_t>(choice->section)][static_cast<size_t>(choice->item)];
                if (choice->section != 0) m.lastCommand = item.command, m.lastLabel = item.label; // RT repeats placing, not running
                runEditorCommand(item.command, item.label, &m.placement);
            }
            m.radial.draw(*ImGui::GetForegroundDrawList());
            continue;
        }
        if (m.placement.active()) { // their crosshair aims
            quickmenu::PlacementInput pi;
            pi.ray = GetScreenToWorldRayEx({sz.x / 2.0f, sz.y / 2.0f}, m.camera.camera(), static_cast<int>(sz.x), static_cast<int>(sz.y));
            pi.hovered = true;
            const bool keepOn = in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_LEFT);
            pi.click = in.pressed(EditorGamepad::RT) || in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN) || keepOn;
            pi.shift = keepOn;
            pi.cancel = in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT);
            pi.toggleAlign = in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_UP);
            const int turn = in.pressed(GAMEPAD_BUTTON_LEFT_FACE_RIGHT) + in.pressed(GAMEPAD_BUTTON_RIGHT_TRIGGER_1) -
                             in.pressed(GAMEPAD_BUTTON_LEFT_FACE_LEFT) - in.pressed(GAMEPAD_BUTTON_LEFT_TRIGGER_1);
            if (turn) pi.wheel = static_cast<float>(turn);
            if (const int grow = in.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP) - in.pressed(GAMEPAD_BUTTON_LEFT_FACE_DOWN)) pi.wheel = static_cast<float>(grow), pi.shift = true;
            pi.snap = prefs.snap, pi.snapMove = prefs.snapMove, pi.snapRotate = prefs.snapRotate, pi.snapScale = prefs.snapScale;
            if (m.placement.update(*scene_, pi) == quickmenu::PlacementTool::Result::Placed) {
                ctx_->selection.set(m.placement.placed());
                if (!playing()) actions_->commit();
                if (m.placement.again()) m.placement.begin(*scene_, m.placement.request());
            }
            m.placement.drawHint(dl, o, sz, true);
            continue;
        }
        if (in.pressed(EditorGamepad::RT) && !m.lastCommand.empty()) {
            runEditorCommand(m.lastCommand, m.lastLabel, &m.placement);
        } else if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) { // A: grab what's under their cursor
            entt::entity e = viewport::pick(*scene_, m.camera.camera(), {sz.x / 2.0f, sz.y / 2.0f}, static_cast<int>(sz.x), static_cast<int>(sz.y));
            auto& reg = scene_->registry();
            for (entt::entity up = e; up != entt::null; up = hierarchy::parentOf(reg, up)) e = up;
            if (e != entt::null) {
                const auto* tagc = reg.try_get<Tag>(e);
                ctx_->selection.set(e);
                m.placement.adopt(*scene_, e, tagc ? tagc->name : "it");
            }
        }
    }

    // The bar along the bottom: what's going on and the controls.
    const char* state = gameRunning ? "Playing  (Share or Back + Start: back to editing)"
                      : playing()   ? "Simulating"
                                    : "Editing";
    const std::string bar = std::string("CO-OP  ") + state +
                            (gameRunning ? "" : "    LT quick menu   A grab   RT again   L3 play   R3 fast   LB/RB down/up") + "    F8 leave   ` console";
    const ImVec2 bs = ImGui::CalcTextSize(bar.c_str());
    const ImVec2 bp{min.x + (size.x - bs.x) / 2.0f, min.y + size.y - bs.y - 10.0f};
    dl.AddRectFilled({bp.x - 10, bp.y - 4}, {bp.x + bs.x + 10, bp.y + bs.y + 4}, IM_COL32(10, 12, 16, 200), 6.0f);
    dl.AddText(bp, IM_COL32(235, 235, 235, 255), bar.c_str());
    if (coopMembers_.empty()) {
        const char* hint = "Plug in controllers: each gets its own view, cursor and quick menu.";
        const ImVec2 hs = ImGui::CalcTextSize(hint);
        dl.AddText({min.x + (size.x - hs.x) / 2.0f, min.y + size.y / 2.0f}, IM_COL32(255, 255, 255, 230), hint);
    }
    ImGui::End();
}
