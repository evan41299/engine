// Running the level (simulate / play / restart), the console's editor commands, and co-op editing:
// every controller gets its own view, cursor, quick menu and placement, split screen, full window (F8).
#include "EditorLayer.hpp"

#include <algorithm>
#include <charconv>
#include <ctime>
#include <filesystem>
#include <fstream>

#include <imgui.h>
#include <raymath.h>

#include <engine/core/Application.hpp>
#include <engine/core/Console.hpp>
#include <engine/render/GameView.hpp>
#include <engine/core/Platform.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/script/ScriptSystem.hpp>

#include "EditActions.hpp"
#include "FieldInspector.hpp"
#include "ViewportTools.hpp"
#include "RenderImage.hpp"
#include "panels/Panels.hpp"

using namespace eng;

namespace {
struct CoopView {
    const char* name;
    ViewMode mode;
    bool collision = false;
};
constexpr CoopView kCoopViews[]{{"Lit", ViewMode::Lit},       {"Unlit", ViewMode::Unlit},     {"Wireframe", ViewMode::Wireframe},
                                {"Lighting only", ViewMode::LightingOnly}, {"Collision", ViewMode::Lit, true}, {"Normals", ViewMode::Normals}};
constexpr Color kMemberColors[]{{70, 150, 255, 255}, {255, 90, 80, 255}, {90, 220, 110, 255}, {255, 205, 60, 255}};
ImU32 im(Color c, unsigned char a = 255) { return IM_COL32(c.r, c.g, c.b, a); }
} // namespace

// ---- running the level ----------------------------------------------------------------------------

void EditorLayer::simulate() { play({.players = 0}); }

void EditorLayer::restart() {
    const RunMode again = runMode_;
    std::vector<int> pads; // co-op: whoever was playing starts again, fresh
    for (const auto& m : coopMembers_)
        if (m->player >= 0) pads.push_back(m->pad);
    if (playing()) stop();
    if (coop_ && !pads.empty()) {
        for (const int pad : pads)
            for (auto& m : coopMembers_)
                if (m->pad == pad) coopPlay(*m);
    } else if (again == RunMode::Simulate) {
        simulate();
    } else {
        play();
    }
}

void EditorLayer::coopPlay(CoopMember& m) {
    if (m.player >= 0) return;
    const Camera3D& cam = m.camera.camera(); // they appear where they were looking from, facing that way
    const Vector3 fwd = Vector3Subtract(cam.target, cam.position);
    const std::pair at{Vector3Subtract(cam.position, {0, 0.6f, 0}), QuaternionFromAxisAngle({0, 1, 0}, std::atan2(-fwd.x, -fwd.z))};
    const PlayerDevices pad{false, static_cast<uint8_t>(1u << m.pad)};
    coopFinish(m), m.radial.close();
    if (!playing()) { // nobody in yet: a fresh start, with just them
        PlayStart how;
        how.players = 1, how.at[0] = at;
        play(how);
        app_->input().setDevices(0, pad);
        m.player = 0;
    } else if (const int p = session_->addPlayer(pad, at); p >= 0) { // the world's running: they join it as it is
        m.player = p;
    } else {
        return m.say("No room for another player");
    }
    m.say("Playing: Share (Back + Start) to come back");
}

void EditorLayer::coopLeave(CoopMember& m) {
    if (m.player < 0) return;
    const PlayerId p = static_cast<PlayerId>(std::exchange(m.player, -1));
    const bool others = std::ranges::any_of(coopMembers_, [](const auto& x) { return x->player >= 0; });
    if (!others && runMode_ != RunMode::Simulate) runRequest_ = RunRequest::Stop; // the last one out: next Play starts fresh
    else if (playing()) session_->dropPlayer(p);
    m.say("Editing");
}

void EditorLayer::applyRunRequest() {
    const RunRequest r = std::exchange(runRequest_, RunRequest::None);
    if (r == RunRequest::None) return;
    if (r != RunRequest::Play) // (a join keeps the others' work in hand)
        for (auto& m : coopMembers_) coopFinish(*m), m->radial.close(); // nothing half-placed across a reload
    switch (r) {
    case RunRequest::Simulate:
        if (playing()) stop();
        simulate();
        break;
    case RunRequest::Play:
        if (coop_ && !coopMembers_.empty()) { // whoever asked joins (fresh if nobody's in, else into the running world)
            bool asked = false;
            for (auto& m : coopMembers_)
                if (m->pad == runPad_) coopPlay(*m), asked = true;
            if (!asked)
                for (auto& m : coopMembers_) coopPlay(*m);
            break;
        }
        if (playing()) stop();
        play();
        break;
    case RunRequest::Stop:
        for (auto& m : coopMembers_) m->player = -1;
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
    c.add({"bench.render", "", "What's slow: turn each rendering feature off in turn and time it (Profiler > What's slow?)", [this](Console::Args) { startBench(); }});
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
    // Pivots: where the selected meshes' origin is (they stay where they are; children too).
    const auto pivot = [this](std::string where) {
        return [this, where](Console::Args a) {
            std::string what = where;
            for (const std::string& w : a) what += " " + w;
            std::string why;
            if (const int n = setPivot(what, &why); n > 0) console().print("Pivot of " + std::to_string(n) + " moved (" + where + ")");
            else console().error(why);
        };
    };
    c.add({"pivot.center", "", "The selected meshes' pivot (origin) to the middle of their bounds: the mesh stays put", pivot("center")});
    c.add({"pivot.bottom", "", "The selected meshes' pivot to the middle of their bottom: they sit on what they're placed on", pivot("bottom")});
    c.add({"pivot.top", "", "The selected meshes' pivot to the middle of their top", pivot("top")});
    c.add({"pivot.reset", "", "Back to the model's own origin", pivot("reset")});
    c.add({"pivot.set", "<x> <y> <z>", "The pivot at this point of the model (its own space, meters)", pivot("set")});
    c.add({"backup", "", "A copy of the level in <project>/Backups, named with the date and time (co-op makes one on the way in)",
           [this](Console::Args) { coopBackup(); }});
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

void EditorLayer::coopBackup() {
    namespace fs = std::filesystem;
    const fs::path dir = project_.root / "Backups";
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::string level = scenePath_.empty() ? "Untitled" : eng::utf8(scenePath_.filename());
    if (const auto dot = level.find('.'); dot != std::string::npos) level.resize(dot); // Arena.scene.json: Arena
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char stamp[32];
    std::strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", &tm);
    const fs::path file = dir / eng::fromUtf8(level + "_" + stamp + ".scene.json");
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!(out << (playing() ? snapshot_ : scene_io::toJson(*scene_)))) return console().error("couldn't write " + eng::utf8(file));
    out.close();
    // Keep the newest 30 of this level's.
    std::vector<fs::path> mine;
    for (const auto& f : fs::directory_iterator(dir, ec))
        if (const std::string n = eng::utf8(f.path().filename()); n.starts_with(level + "_") && n.ends_with(".scene.json")) mine.push_back(f.path());
    std::ranges::sort(mine);
    for (size_t i = 0; i + 30 < mine.size(); ++i) fs::remove(mine[i], ec);
    console().print("Backed up the level: Backups/" + eng::utf8(file.filename()));
}

void EditorLayer::setCoop(bool on) {
    if (coop_ == on) return;
    if (on) {
        if (modeName_ != "Selection") setMode("Selection");
        placement_.cancel(*scene_), radial_.close();
        coopBackup(); // whatever happens next, the level as it was is in Backups
        coop_ = true;
        if (!IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE) && !IsWindowFullscreen()) ToggleBorderlessWindowed(), coopBorderless_ = true;
        console().print("Co-op editing: each controller gets a view. LT quick menu, A pick / move, X duplicate, Y edit, hold B delete, Left / Right undo / redo, R3 modes, L3 fast, Back frame (hold: ping), Start play. F8 leaves.");
    } else {
        for (auto& m : coopMembers_) coopFinish(*m);
        coopMembers_.clear();
        coopHistory_.clear();
        coopPings_.clear();
        coop_ = false;
        if (coopBorderless_) ToggleBorderlessWindowed(), coopBorderless_ = false;
    }
}

int EditorLayer::coopHolder(EntityId id, const CoopMember* except) const {
    if (!id) return -1;
    for (const auto& m : coopMembers_) {
        if (m.get() == except) continue;
        if (m->card.isOpen() && m->card.id() == id) return m->pad;
        if (const entt::entity t = m->placement.target(); t != entt::null && scene_->registry().valid(t) && scene_->idOf(t) == id) return m->pad;
    }
    return -1;
}

void EditorLayer::coopCloseCard(CoopMember& m, bool remove) {
    if (!m.card.isOpen()) return;
    const entt::entity e = scene_->find(m.card.id());
    if (remove && e != entt::null) scene_->destroy(e), ctx_->selection.prune(scene_->registry());
    editor::EditStep step{remove ? "Delete " + m.card.title() : m.card.title(), {}};
    step.edits.push_back({m.card.id(), {}, m.card.before(), editor::CoopHistory::capture(*scene_, scene_->find(m.card.id()))});
    if (e != entt::null && !remove)
        if (const entt::entity up = hierarchy::parentOf(scene_->registry(), e); up != entt::null) step.edits.back().parent = scene_->idOf(up);
    coopHistory_.record(m.pad, std::move(step));
    m.card.close();
    if (!playing()) actions_->commit();
}

void EditorLayer::coopFinish(CoopMember& m) {
    coopCloseCard(m);
    m.placement.cancel(*scene_);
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
            coopLeave(**it);
            coopFinish(**it);
            coopMembers_.erase(it); // their history stays: plugged back in, they can still undo
        }
    }
    for (auto& m : coopMembers_) m->input.update(m->pad);
    std::erase_if(coopPings_, [now = GetTime()](const CoopPing& p) { return p.until < now; });
    for (auto& m : coopMembers_) {
        EditorGamepad& in = m->input;
        if (m->player >= 0) { // in the game: it has their pad; Share (Back + Start) brings them back to editing
            if (in.sharePressed() || !playing() || !app_->input().playing(static_cast<PlayerId>(m->player))) coopLeave(*m); // (or the game let them go)
            continue;
        }
        if (in.pressed(GAMEPAD_BUTTON_MIDDLE_RIGHT) && !in.down(GAMEPAD_BUTTON_MIDDLE_LEFT)) { // Start: play (fresh if nobody's in, else join them)
            coopPlay(*m);
            continue;
        }
        if (in.pressed(GAMEPAD_BUTTON_LEFT_THUMB)) m->fast = !m->fast, m->say(m->fast ? "Fast" : "Normal speed"); // L3
        if (m->radial.isOpen() || (m->card.isOpen() && !m->card.picking()) || m->modes.wheelOpen()) continue; // they have the sticks
        const bool placing = m->placement.active(); // LB / RB turn it
        const float rise = placing ? 0.0f : (in.down(GAMEPAD_BUTTON_RIGHT_TRIGGER_1) ? 1.0f : 0.0f) - (in.down(GAMEPAD_BUTTON_LEFT_TRIGGER_1) ? 1.0f : 0.0f);
        m->sprint = EditorGamepad::len(in.leftStick()) > 0.92f ? m->sprint + dt : 0.0f; // held all the way: speeds up, like sprinting
        const bool nudging = m->modes.holdsLeftStick(m->selected && scene_->find(m->selected) != entt::null); // Precise: the stick moves their pick
        m->camera.padFly(nudging ? Vector2{} : in.leftStick(), in.rightStick(), rise, m->fast || m->sprint > 0.6f, dt);
    }
}

bool EditorLayer::coopRender(float blend) {
    std::vector<Camera3D> cams;
    std::vector<ViewOptions> options;
    std::vector<PlayerId> players;
    const ViewOptions base = viewOptions();
    bool anyPlaying = false;
    for (const auto& m : coopMembers_) {
        const bool inGame = m->player >= 0 && playing(); // through their character's camera, with their HUD
        anyPlaying |= inGame;
        cams.push_back(inGame ? eng::playerCamera(*scene_, static_cast<PlayerId>(m->player), blend).value_or(m->camera.camera()) : m->camera.camera());
        players.push_back(inGame ? static_cast<PlayerId>(m->player) : kAnyPlayer);
        ViewOptions o = base;
        if (inGame) {
            options.push_back(std::move(o));
            continue;
        }
        const CoopView& v = kCoopViews[static_cast<size_t>(m->view) % std::size(kCoopViews)];
        o.mode = v.mode, o.collision = o.collision || v.collision;
        options.push_back(std::move(o));
    }
    if (cams.empty()) cams.push_back(camera_.camera());
    const viewport::OverlayFlags flags = overlayFlags();
    viewportImage_ = gameView_->renderCameras(*scene_, blend, std::max(viewportW_, 1), std::max(viewportH_, 1), cams, [this, flags](size_t i) {
        const CoopMember* me = i < coopMembers_.size() ? coopMembers_[i].get() : nullptr;
        if (me && me->player >= 0 && playing()) return; // playing: the game as it looks
        const bool clean = me && me->clean;
        if (!clean) {
            if (!playing()) DrawGrid(40, 1.0f);
            viewport::drawHelpers(*scene_, ctx_->selection, flags);
        }
        for (const auto& m : coopMembers_) { // what everyone is holding, in their colour
            if (clean && m.get() != me) continue;
            m->placement.drawWorld(*scene_, m->color);
            if (const entt::entity e = m->card.isOpen() ? scene_->find(m->card.id()) : entt::null; e != entt::null)
                for (const entt::entity x : hierarchy::subtree(scene_->registry(), e)) viewport::drawSelectionBox(*scene_, x, m->color);
            if (const entt::entity e = m->selected ? scene_->find(m->selected) : entt::null; e != entt::null) // their pick
                for (const entt::entity x : hierarchy::subtree(scene_->registry(), e)) viewport::drawSelectionBox(*scene_, x, m->color);
        }
        for (const auto& m : coopMembers_) { // where the others are: a box and the way they're looking
            if (m.get() == me || clean || (m->player >= 0 && playing())) continue; // (players are their characters)
            const Camera3D& cam = m->camera.camera();
            const Vector3 ahead = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
            DrawCubeWires(cam.position, 0.35f, 0.35f, 0.35f, m->color);
            DrawLine3D(cam.position, Vector3Add(cam.position, Vector3Scale(ahead, 1.5f)), m->color);
        }
        for (const CoopPing& p : coopPings_) { // a beam and a ring where someone pinged
            const float t = static_cast<float>(std::fmod(GetTime() * 1.5, 1.0));
            DrawLine3D(p.at, Vector3Add(p.at, {0, 4, 0}), p.color);
            DrawCircle3D(Vector3Add(p.at, {0, 0.03f, 0}), 0.3f + t * 0.9f, {1, 0, 0}, 90.0f, Fade(p.color, 1.0f - t));
            DrawSphereWires(p.at, 0.12f, 6, 6, p.color);
        }
    }, options, players, anyPlaying ? GameView::HudFn([this](std::optional<PlayerId> only, int, int) { drawHud(scripts_->hud(), only); }) : GameView::HudFn{});
    if (anyPlaying) session_->viewsDrawn(*gameView_, std::max(viewportW_, 1), std::max(viewportH_, 1), &app_->audio()); // HUD sizes, listeners
    renderCam_ = cams.front();
    gameCamActive_ = false;
    return true;
}

entt::entity EditorLayer::coopPointedAt(const CoopMember& m, ImVec2 sz, bool whole) const {
    entt::entity e = viewport::pick(*scene_, m.camera.camera(), {sz.x / 2.0f, sz.y / 2.0f}, static_cast<int>(sz.x), static_cast<int>(sz.y));
    if (whole)
        for (entt::entity up = e; up != entt::null; up = hierarchy::parentOf(scene_->registry(), up)) e = up;
    return e;
}

bool EditorLayer::coopCard(CoopMember& m, ImVec2 sz) {
    EditorGamepad& in = m.input;
    if (m.card.picking()) { // an entity field: they fly and point; A picks, Y none, B never mind
        std::string why;
        if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) {
            if (const entt::entity e = coopPointedAt(m, sz, true); e == entt::null) m.say("Point at something");
            else if (m.card.pick(*scene_, e, &why)) m.say("Set");
            else m.say(why);
        } else if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_UP)) {
            m.card.pick(*scene_, entt::null), m.say("None");
        } else if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT)) {
            m.card.cancelPick();
        }
        return true;
    }
    if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_UP)) return coopCloseCard(m), false; // Y: done
    editor::CoopCard::Input ci;
    ci.move = in.pressed(GAMEPAD_BUTTON_LEFT_FACE_DOWN) - in.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP);
    ci.step = in.pressed(GAMEPAD_BUTTON_LEFT_FACE_RIGHT) - in.pressed(GAMEPAD_BUTTON_LEFT_FACE_LEFT);
    ci.adjust = in.leftStick().x + in.rightStick().x * 0.15f; // right stick: fine
    ci.press = in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
    ci.back = in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT); // B: out of the add list, else done
    ci.dt = ImGui::GetIO().DeltaTime;
    if (const auto stick = in.leftStick().y; std::abs(stick) > 0.7f) { // held up / down: scrolls
        m.sprint += ci.dt;
        if (m.sprint > 0.18f) ci.move = stick > 0 ? 1 : -1, m.sprint = 0.0f, ci.adjust = 0.0f;
    }
    switch (m.card.update(*scene_, ci)) {
    case editor::CoopCard::Outcome::Delete: return coopCloseCard(m, true), m.say("Deleted"), false;
    case editor::CoopCard::Outcome::Close: return coopCloseCard(m), false;
    case editor::CoopCard::Outcome::Pick: m.say("Point at it: A pick, Y none, B cancel"); break;
    default: break;
    }
    return m.card.isOpen();
}

void EditorLayer::coopIdle(CoopMember& m, ImVec2 sz) {
    EditorGamepad& in = m.input;
    const auto free = [&](entt::entity e) { // nobody else holds it, anything in it, or anything it's in
        auto& reg = scene_->registry();
        int who = -1;
        for (const entt::entity x : hierarchy::subtree(reg, e))
            if (who < 0) who = coopHolder(scene_->idOf(x), &m);
        for (entt::entity up = hierarchy::parentOf(reg, e); up != entt::null && who < 0; up = hierarchy::parentOf(reg, up)) who = coopHolder(scene_->idOf(up), &m);
        if (who >= 0) m.say("P" + std::to_string(who + 1) + " has it");
        return who < 0;
    };
    const auto blocked = [this, &m](EntityId id) { return coopHolder(id, &m) >= 0; };
    // Their mode (R3: the wheel): Build is what follows; the others are editor::PadModes, through their own undo.
    {
        const ImVec2 at{m.viewOrigin.x + sz.x / 2.0f, m.viewOrigin.y + sz.y / 2.0f};
        editor::PadTarget target{*scene_, m.camera.camera(), sz, *ImGui::GetForegroundDrawList(), at, im(m.color)};
        target.selected = m.selected ? scene_->find(m.selected) : entt::null;
        target.aimed = [&](bool whole) { return coopPointedAt(m, sz, whole); };
        target.free = free;
        target.edited = [&](entt::entity e, const std::string& before, const std::string& label) {
            if (e != entt::null) coopHistory_.record(m.pad, {label, {editor::CoopHistory::change(*scene_, e, before)}});
            if (!playing()) actions_->commit();
        };
        target.remove = [&](entt::entity e) {
            const std::string name = scene_->registry().all_of<Tag>(e) ? scene_->registry().get<Tag>(e).name : std::string("it");
            const entt::entity up = hierarchy::parentOf(scene_->registry(), e);
            editor::EntityEdit gone{scene_->idOf(e), up != entt::null ? scene_->idOf(up) : EntityId{}, editor::CoopHistory::capture(*scene_, e), {}};
            ctx_->selection.clear();
            scene_->destroy(e);
            coopHistory_.record(m.pad, {"Delete " + name, {std::move(gone)}});
            if (!playing()) actions_->commit();
            m.say("Deleted " + name + "   (D-pad left: undo)");
        };
        target.say = [&](const std::string& text) { m.say(text); };
        m.modes.drawChip(*ImGui::GetForegroundDrawList(), {at.x, m.viewOrigin.y}, im(m.color));
        const bool mine = m.modes.wheel(in, target, at) || m.modes.update(in, target, ImGui::GetIO().DeltaTime);
        m.selected = target.selected != entt::null && scene_->registry().valid(target.selected) ? scene_->idOf(target.selected) : EntityId{};
        if (mine) return;
    }
    // Back: a tap flies to their pick (or what they aim at), held pings where they're looking, for everyone
    if (in.down(GAMEPAD_BUTTON_MIDDLE_LEFT) && !in.down(GAMEPAD_BUTTON_MIDDLE_RIGHT)) {
        m.backHeld = m.backHeld < 0.0f ? 0.0f : m.backHeld + ImGui::GetIO().DeltaTime;
        if (m.backHeld >= 0.4f && m.backHeld - ImGui::GetIO().DeltaTime < 0.4f) {
            const Ray ray = GetScreenToWorldRayEx({sz.x / 2.0f, sz.y / 2.0f}, m.camera.camera(), static_cast<int>(sz.x), static_cast<int>(sz.y));
            if (const auto hit = viewport::raycastSurface(*scene_, ray)) {
                std::erase_if(coopPings_, [&](const CoopPing& p) { return p.pad == m.pad; }); // one each
                coopPings_.push_back({hit->point, m.color, m.pad, GetTime() + 6.0});
            }
        }
        return;
    }
    if (m.backHeld >= 0.0f) {
        if (m.backHeld < 0.4f)
            if (const entt::entity e = m.selected ? scene_->find(m.selected) : coopPointedAt(m, sz, false); e != entt::null) framePick(m.camera, e);
        m.backHeld = -1.0f;
    }
    // Select first: A picks (a box in their colour), A on what they picked moves it, X duplicates it, Y edits it, B lets
    // go of it, B held deletes it (or what they aim at); their undo takes any of it back (D-pad left).
    auto& reg = scene_->registry();
    entt::entity sel = m.selected ? scene_->find(m.selected) : entt::null;
    if (sel == entt::null) m.selected = {};
    const auto nameOf = [&](entt::entity e) { const auto* tag = reg.try_get<Tag>(e); return tag ? tag->name : std::string("it"); };
    const auto within = [&](entt::entity e, entt::entity root) { // e is root or inside it
        for (; e != entt::null; e = hierarchy::parentOf(reg, e))
            if (e == root) return true;
        return false;
    };
    const ImVec2 mid{m.viewOrigin.x + sz.x / 2.0f, m.viewOrigin.y + sz.y / 2.0f};
    const float bWas = m.bHeld;
    if (holdToDelete(m.bHeld, in.down(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT), ImGui::GetIO().DeltaTime, *ImGui::GetForegroundDrawList(), mid, im(m.color))) {
        if (const entt::entity e = sel != entt::null ? sel : coopPointedAt(m, sz, false); e != entt::null && free(e)) {
            const std::string name = nameOf(e);
            const entt::entity up = hierarchy::parentOf(reg, e);
            editor::EntityEdit gone{scene_->idOf(e), up != entt::null ? scene_->idOf(up) : EntityId{}, editor::CoopHistory::capture(*scene_, e), {}};
            ctx_->selection.clear();
            m.selected = {};
            scene_->destroy(e);
            coopHistory_.record(m.pad, {"Delete " + name, {std::move(gone)}});
            if (!playing()) actions_->commit();
            m.say("Deleted " + name + "   (D-pad left: undo)");
        } else if (e == entt::null) {
            m.say("Nothing there");
        }
        return;
    }
    if (!in.down(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT) && bWas > 0.0f && sel != entt::null) return void(m.selected = {}); // B tapped: let go of it
    if (m.bHeld != 0.0f) return; // B down: the other buttons wait
    if (in.pressed(EditorGamepad::RT) && !m.lastCommand.empty()) {
        runEditorCommand(m.lastCommand, m.lastLabel, &m.placement);
    } else if (m.aHeld >= 0.0f || in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) {
        // A: tap picks the part under their cursor, hold the whole thing it's part of (its topmost parent); on what
        // they've picked already, a tap moves it.
        const bool down = in.down(GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
        m.aHeld = m.aHeld < 0.0f ? 0.0f : m.aHeld + ImGui::GetIO().DeltaTime;
        const bool whole = m.aHeld >= kCoopHoldWhole;
        if (whole || !down) {
            m.aHeld = -1.0f;
            const entt::entity e = coopPointedAt(m, sz, whole);
            if (e == entt::null) {
                if (sel != entt::null) m.selected = {}, m.say("Let go");
            } else if (!whole && sel != entt::null && within(e, sel)) { // on their pick: move it
                if (free(sel)) {
                    m.grabBefore = editor::CoopHistory::capture(*scene_, sel);
                    ctx_->selection.set(sel);
                    m.placement.adopt(*scene_, sel, nameOf(sel));
                    m.selected = {};
                }
            } else {
                m.selected = scene_->idOf(e);
                m.say((whole ? "Whole " : "") + nameOf(e) + ":  A move   X duplicate   Y edit   hold B delete");
            }
        }
    } else if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_LEFT)) { // X: a copy beside it (their pick, or what they aim at), picked
        if (const entt::entity e = sel != entt::null ? sel : coopPointedAt(m, sz, false); e != entt::null) {
            const entt::entity copy = duplicateBeside(e, m.camera.camera());
            coopHistory_.record(m.pad, {"Duplicate " + nameOf(e), {editor::CoopHistory::change(*scene_, copy, {})}});
            if (!playing()) actions_->commit();
            m.selected = scene_->idOf(copy);
            m.say("Copy of " + nameOf(e) + "   (X again: another)");
        }
    } else if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_UP)) { // Y: the card of their pick, or of the part they're aiming at
        if (const entt::entity e = sel != entt::null ? sel : coopPointedAt(m, sz, false); e != entt::null && free(e)) m.card.open(*scene_, e, scripts_.get(), &app_->materials(), editor::callSuggestions());
    } else if (in.pressed(GAMEPAD_BUTTON_LEFT_FACE_LEFT) || in.pressed(GAMEPAD_BUTTON_LEFT_FACE_RIGHT)) { // undo / redo, theirs only
        const bool undo = in.pressed(GAMEPAD_BUTTON_LEFT_FACE_LEFT);
        const std::string what = undo ? coopHistory_.undo(m.pad, *scene_, blocked) : coopHistory_.redo(m.pad, *scene_, blocked);
        const size_t left = undo ? coopHistory_.undoCount(m.pad) : coopHistory_.redoCount(m.pad);
        if (!what.empty()) {
            ctx_->selection.prune(scene_->registry());
            if (!playing()) actions_->commit();
            m.say(std::string(undo ? "Undo: " : "Redo: ") + what);
        } else {
            m.say(left ? "Someone's holding that" : undo ? "Nothing to undo" : "Nothing to redo");
        }
    } else if (in.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP)) { // the next render mode, in their view
        m.view = (m.view + 1) % static_cast<int>(std::size(kCoopViews));
        m.say(kCoopViews[static_cast<size_t>(m.view)].name);
    } else if (in.pressed(GAMEPAD_BUTTON_LEFT_FACE_DOWN)) { // grid, helpers, boxes off: see it like the game
        m.clean = !m.clean;
        m.say(m.clean ? "Clean view" : "Editor view");
    }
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
    const bool gameRunning = false; // (members play one by one now: each view is the game or the editor)
    if (viewportImage_.id) renderImage(viewportImage_, size);
    else ImGui::Dummy(size);
    const ImVec2 min = ImGui::GetItemRectMin();
    viewportHovered_ = ImGui::IsItemHovered();
    if (gameRunning && !console_.open()) app_->allowInputThroughUi(); // keyboard players too
    ImDrawList& dl = *ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const Workspace::Prefs& prefs = workspace_->prefs();
    const auto views = gameView_->views();
    const float line = ImGui::GetFontSize() + 6.0f;

    for (size_t i = 0; i < coopMembers_.size() && !gameRunning; ++i) {
        CoopMember& m = *coopMembers_[i];
        if (i >= views.size()) break;
        const Rectangle r = views[i].rect;
        const ImVec2 o{min.x + r.x, min.y + r.y}, sz{r.width, r.height}, c{o.x + sz.x / 2.0f, o.y + sz.y / 2.0f};
        const ImU32 col = im(m.color);
        if (m.player >= 0 && playing()) { // in the game: just their frame and a note how to come back
            dl.AddRect(o, {o.x + sz.x, o.y + sz.y}, col, 0.0f, 0, 3.0f);
            const std::string tag = "P" + std::to_string(m.pad + 1) + " playing   Share / Back + Start: edit";
            dl.AddRectFilled({o.x + 6, o.y + 6}, {o.x + 16 + ImGui::CalcTextSize(tag.c_str()).x, o.y + 10 + ImGui::GetFontSize()}, im(m.color, 150), 4.0f);
            dl.AddText({o.x + 11, o.y + 8}, IM_COL32(15, 15, 20, 255), tag.c_str());
            continue;
        }
        dl.PushClipRect(o, {o.x + sz.x, o.y + sz.y}, true);
        // Their frame, name, note and cursor.
        dl.AddRect(o, {o.x + sz.x, o.y + sz.y}, col, 0.0f, 0, 3.0f);
        const std::string tag = "P" + std::to_string(m.pad + 1) + (m.view ? std::string("  ") + kCoopViews[static_cast<size_t>(m.view)].name : "");
        dl.AddRectFilled({o.x + 6, o.y + 6}, {o.x + 16 + ImGui::CalcTextSize(tag.c_str()).x, o.y + 10 + ImGui::GetFontSize()}, im(m.color, 200), 4.0f);
        dl.AddText({o.x + 11, o.y + 8}, IM_COL32(15, 15, 20, 255), tag.c_str());
        if (const double left = m.toastUntil - GetTime(); left > 0.0) {
            const auto a = static_cast<unsigned char>(std::min(left / 0.4, 1.0) * 255.0);
            const ImVec2 ts = ImGui::CalcTextSize(m.toast.c_str()), tp{c.x - ts.x / 2.0f, o.y + sz.y * 0.68f};
            dl.AddRectFilled({tp.x - 8, tp.y - 4}, {tp.x + ts.x + 8, tp.y + ts.y + 4}, IM_COL32(10, 12, 16, a * 200 / 255), 5.0f);
            dl.AddText(tp, IM_COL32(255, 255, 255, a), m.toast.c_str());
        }
        for (const CoopPing& p : coopPings_) { // everyone's pings, also off screen (at the edge)
            const Camera3D& cam = m.camera.camera();
            const bool ahead = Vector3DotProduct(Vector3Subtract(p.at, cam.position), Vector3Subtract(cam.target, cam.position)) > 0.0f;
            Vector2 s = GetWorldToScreenEx(Vector3Add(p.at, {0, 0.5f, 0}), cam, static_cast<int>(sz.x), static_cast<int>(sz.y));
            if (!ahead) s = {sz.x - s.x, sz.y + 1000.0f}; // behind: along the bottom
            const ImVec2 at{o.x + std::clamp(s.x, 18.0f, sz.x - 18.0f), o.y + std::clamp(s.y, 18.0f, sz.y - 30.0f)};
            dl.AddQuadFilled({at.x, at.y - 9}, {at.x + 7, at.y}, {at.x, at.y + 9}, {at.x - 7, at.y}, im(p.color));
            const std::string who = "P" + std::to_string(p.pad + 1);
            dl.AddText({at.x - ImGui::CalcTextSize(who.c_str()).x / 2.0f, at.y + 10}, im(p.color), who.c_str());
        }
        if (!m.radial.isOpen() && (!m.card.isOpen() || m.card.picking()))
            for (const ImU32 cc : {IM_COL32(0, 0, 0, 170), col}) {
                const float w = cc == col ? 2.0f : 4.0f;
                dl.AddLine({c.x - 11, c.y}, {c.x - 4, c.y}, cc, w), dl.AddLine({c.x + 4, c.y}, {c.x + 11, c.y}, cc, w);
                dl.AddLine({c.x, c.y - 11}, {c.x, c.y - 4}, cc, w), dl.AddLine({c.x, c.y + 4}, {c.x, c.y + 11}, cc, w);
            }
        dl.PopClipRect();

        EditorGamepad& in = m.input;
        if (m.card.isOpen() && coopCard(m, sz) && m.card.picking()) { // pointing at an entity for a field
            const std::string ask = "Pick " + m.card.pickingLabel() + ":  A pick   Y none   B cancel";
            const ImVec2 ts = ImGui::CalcTextSize(ask.c_str()), tp{c.x - ts.x / 2.0f, o.y + 44.0f};
            dl.AddRectFilled({tp.x - 10, tp.y - 5}, {tp.x + ts.x + 10, tp.y + ts.y + 5}, IM_COL32(16, 18, 24, 230), 6.0f);
            dl.AddRect({tp.x - 10, tp.y - 5}, {tp.x + ts.x + 10, tp.y + ts.y + 5}, col, 6.0f, 0, 2.0f);
            dl.AddText(tp, IM_COL32(255, 255, 255, 255), ask.c_str());
            continue;
        }
        if (m.card.isOpen()) { // Y: the tweak card, on the right of their view
            const auto rows = m.card.rows(*scene_);
            const float w = std::min(340.0f, sz.x * 0.45f), x = o.x + sz.x - w - 12.0f, top = o.y + 40.0f;
            const int fit = std::max(3, static_cast<int>((sz.y - 140.0f) / line));
            const int first = std::clamp(m.card.cursor() - fit / 2, 0, std::max(0, static_cast<int>(rows.size()) - fit));
            const int shown = std::min(fit, static_cast<int>(rows.size()) - first);
            const float bottom = top + line * static_cast<float>(shown + 2) + 8.0f;
            dl.AddRectFilled({x, top}, {x + w, bottom}, IM_COL32(16, 18, 24, 235), 8.0f);
            dl.AddRect({x, top}, {x + w, bottom}, col, 8.0f, 0, 2.0f);
            const std::string title = m.card.adding() ? "Add to " + m.card.title() : m.card.title();
            const char* close = m.card.adding() ? "B back" : "B done";
            dl.AddText({x + 10, top + 5}, col, title.c_str());
            dl.AddText({x + w - 10 - ImGui::CalcTextSize(close).x, top + 5}, IM_COL32(150, 150, 160, 255), close);
            for (int k = 0; k < shown; ++k) {
                const auto& row = rows[static_cast<size_t>(first + k)];
                const float y = top + line * static_cast<float>(k + 1) + 4.0f;
                using K = editor::CoopCard::Row::Kind;
                if (first + k == m.card.cursor()) dl.AddRectFilled({x + 4, y - 2}, {x + w - 4, y + line - 4}, im(m.color, 80), 4.0f);
                const ImU32 text = row.kind == K::Delete || row.kind == K::RemoveItem ? IM_COL32(255, 110, 100, 255)
                                 : row.kind == K::AddMenu || row.kind == K::AddItem ? IM_COL32(120, 220, 140, 255)
                                 : row.kind == K::Component || row.kind == K::Add || row.kind == K::Item ? IM_COL32(255, 255, 255, 255)
                                 : row.kind == K::Text ? IM_COL32(140, 140, 150, 255) : IM_COL32(210, 210, 215, 255);
                const std::string label = (row.kind == K::Component ? row.value + " " : "") + row.label;
                dl.AddText({x + 12 + static_cast<float>(row.depth) * 10.0f, y}, text, label.c_str());
                if (row.kind != K::Component && row.kind != K::Delete && row.kind != K::AddMenu && row.kind != K::Add && row.kind != K::Item &&
                    row.kind != K::AddItem && row.kind != K::RemoveItem) {
                    const std::string v = row.kind == K::Choice ? "< " + row.value + " >" : row.value;
                    dl.AddText({x + w - 12 - ImGui::CalcTextSize(v.c_str()).x, y}, text, v.c_str());
                }
            }
            const char* hint = m.card.menuOpen() ? "Up/Down pick   A choose   B back" : m.card.adding() ? "Up/Down pick   A add" : "Up/Down pick   stick change   A flip / list";
            dl.AddText({x + 10, bottom - line + 2}, IM_COL32(130, 130, 140, 255), hint);
            if (m.card.menuOpen() && m.card.cursor() >= first && m.card.cursor() < first + shown) { // the dropdown, beside its row
                const auto& choices = rows[static_cast<size_t>(m.card.cursor())].choices;
                const auto pretty = [](const std::string& s) { // "materials/Gold.mat.json": "Gold"
                    if (s.empty()) return std::string("(none)");
                    if (s.find_first_of("/:") == std::string::npos) return s;
                    std::string out = s.substr(s.find_last_of("/:") + 1);
                    return out.substr(0, out.find('.'));
                };
                float wide = 120.0f;
                for (const auto& choice : choices) wide = std::max(wide, ImGui::CalcTextSize(pretty(choice).c_str()).x + 30.0f);
                const int fitMenu = std::max(3, static_cast<int>((sz.y - 60.0f) / line)), count = static_cast<int>(choices.size());
                const int top0 = std::clamp(m.card.menuCursor() - fitMenu / 2, 0, std::max(0, count - fitMenu)), visible = std::min(fitMenu, count);
                const float rowY = top + line * static_cast<float>(m.card.cursor() - first + 1) + 4.0f;
                const float mx = std::max(o.x + 8.0f, x - wide - 6.0f);
                const float my = std::clamp(rowY - line * static_cast<float>(m.card.menuCursor() - top0), o.y + 8.0f, o.y + sz.y - 8.0f - line * static_cast<float>(visible) - 8.0f);
                dl.AddRectFilled({mx, my}, {mx + wide, my + line * static_cast<float>(visible) + 8.0f}, IM_COL32(22, 24, 32, 245), 6.0f);
                dl.AddRect({mx, my}, {mx + wide, my + line * static_cast<float>(visible) + 8.0f}, col, 6.0f, 0, 2.0f);
                for (int k = 0; k < visible; ++k) {
                    const int idx = top0 + k;
                    const float y = my + 4.0f + line * static_cast<float>(k);
                    if (idx == m.card.menuCursor()) dl.AddRectFilled({mx + 3, y - 1}, {mx + wide - 3, y + line - 3}, im(m.color, 110), 4.0f);
                    const bool now = idx == rows[static_cast<size_t>(m.card.cursor())].chosen;
                    dl.AddText({mx + 10, y + 1}, now ? im(m.color) : IM_COL32(225, 225, 230, 255), (now ? "> " + pretty(choices[static_cast<size_t>(idx)]) : pretty(choices[static_cast<size_t>(idx)])).c_str());
                }
            }
            continue;
        }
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
                runPad_ = m.pad; // editor.play() and the like: who asked
                runEditorCommand(item.command, item.label, &m.placement);
            }
            m.radial.draw(*ImGui::GetForegroundDrawList());
            continue;
        }
        if (m.placement.active()) { // their crosshair aims
            quickmenu::PlacementInput pi;
            pi.ray = GetScreenToWorldRayEx({sz.x / 2.0f, sz.y / 2.0f}, m.camera.camera(), static_cast<int>(sz.x), static_cast<int>(sz.y));
            pi.hovered = true;
            const bool keepOn = in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_LEFT), edit = in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_UP);
            pi.click = in.pressed(EditorGamepad::RT) || keepOn || edit; // Y: put it down and edit it
            m.placeA.update(in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN), in.down(GAMEPAD_BUTTON_RIGHT_FACE_DOWN), io.DeltaTime, pi); // tap: down; held: into the air
            pi.shift = keepOn;
            pi.cancel = in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT);
            pi.toggleAlign = in.pressed(GAMEPAD_BUTTON_RIGHT_THUMB);
            if (const int turn = in.pressed(GAMEPAD_BUTTON_LEFT_FACE_RIGHT) - in.pressed(GAMEPAD_BUTTON_LEFT_FACE_LEFT)) pi.wheel = static_cast<float>(turn); // a snap step
            pi.turn = in.shoulderTurn(io.DeltaTime); // LB / RB: smooth while held
            if (const int grow = in.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP) - in.pressed(GAMEPAD_BUTTON_LEFT_FACE_DOWN)) pi.wheel = static_cast<float>(grow), pi.shift = true;
            pi.snap = prefs.padSnap, pi.snapMove = prefs.snapMove, pi.snapRotate = prefs.snapRotate, pi.snapScale = prefs.snapScale;
            const bool adopted = m.placement.adopted();
            const auto placed = m.placement.update(*scene_, pi);
            if (placed != quickmenu::PlacementTool::Result::Active) m.placeA = {}; // the next thing starts on the surface
            if (placed == quickmenu::PlacementTool::Result::Placed) {
                const entt::entity put = m.placement.placed();
                coopHistory_.record(m.pad, {m.placement.request().label, {editor::CoopHistory::change(*scene_, put, adopted ? std::exchange(m.grabBefore, {}) : std::string{})}});
                ctx_->selection.set(put);
                if (!playing()) actions_->commit();
                if (edit) m.card.open(*scene_, put, scripts_.get(), &app_->materials(), editor::callSuggestions());
                else if (m.placement.again()) m.placement.begin(*scene_, m.placement.request());
            }
            m.placement.drawHint(dl, o, sz, true);
            continue;
        }
        m.viewOrigin = o;
        coopIdle(m, sz);
    }

    // The bar along the bottom: what's going on and the controls.
    const char* state = !playing() ? "Editing" : runMode_ == RunMode::Simulate ? "Simulating (edits stick)" : "Running (edits stick; L3 joins, the last one out ends it)";
    const std::string bar = std::string("CO-OP  ") + state +
                            (gameRunning ? "" : "    LT menu   A pick / move   X duplicate   Y edit   hold B delete   RT again   Left/Right undo/redo   Up view   Down clean   R3 modes   L3 fast   Back frame (hold: ping)   Start play") +
                            "    F8 leave   ` console";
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
