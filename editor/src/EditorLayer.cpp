#include "EditorLayer.hpp"

#include <algorithm>
#include <cfloat>
#include <fstream>
#include <iterator>
#include <cstdlib>
#include <utility>

#include <imgui.h>
#include <imgui_internal.h> // BeginViewportSideBar
// ImGuizmo.h needs imgui.h first (kept in its own block so include sorting can't swap them).
#include <ImGuizmo.h>

#include <imgui_stdlib.h>
#include <rlImGui.h>
#include <rlgl.h>

#include <engine/core/Application.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/SceneSerializer.hpp>

#include "Assets.hpp"
#include "PrefabEditor.hpp"
#include "ViewportTools.hpp"

using namespace eng;

namespace {

using viewport::ctrlDown;
using viewport::shiftDown;

/// A button that looks pressed while `active` (tool selection).
bool toggleButton(const char* label, bool active) {
    if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool clicked = ImGui::Button(label);
    if (active) ImGui::PopStyleColor();
    return clicked;
}

} // namespace

// ---- lifecycle ---------------------------------------------------------------------------------

void EditorLayer::onAttach(Application& app) {
    app_ = &app;
    workspace_ = std::make_unique<Workspace>(); // before the first ImGui frame: loads the saved layout
    settings_.init(workspace_->configDir());   // style.ini (or the Engine theme)
    scene_ = std::make_unique<Scene>(app.assets());
    scripts_ = std::make_unique<ScriptSystem>(app.assets().root(), app.input(), app.audio());
    ctx_ = std::make_unique<EditorContext>(EditorContext{*scene_, *scripts_, entt::null, {}, nullptr, {}, {}, {}, {}, &app.materials(), {}});
    actions_ = std::make_unique<EditActions>(*ctx_);
    ctx_->actions = actions_.get();
    ctx_->openScene = [this](const std::filesystem::path& f) { openScene(f); };
    ctx_->placeAsset = [this](const std::string& asset, Vector3 at) { placeAsset(asset, at); };
    ctx_->openCode = [this](const std::filesystem::path& file, int line) { openCode(file, line); };
    prefab_ = std::make_unique<PrefabEditor>(app.assets(), app.materials(), app.input(), app.audio(), [&app] { app.allowInputThroughUi(); });
    ctx_->openPrefab = [this](const std::filesystem::path& file) {
        prefab_->open(file);
        *workspace_->open(Workspace::Prefab) = true;
    };
    ctx_->editMaterial = [this](const std::string& key) {
        material_.open(key);
        *workspace_->open(Workspace::Material) = true;
    };
    renderer_ = std::make_unique<SceneRenderer>(app.materials());
    gizmoOp_ = ImGuizmo::TRANSLATE;
    app.events().sink<FileDropped>().connect<&EditorLayer::onFileDropped>(*this);

    // Which project: the one asked for, else the most recent that still exists, else the Demo.
    bool opened = requested_ && openProject(*requested_);
    for (const std::string& recent : workspace_->recentProjects()) {
        if (opened) break;
        opened = openProject(recent);
    }
    if (!opened && !openProject(defaultProjectDir())) TraceLog(LOG_ERROR, "EDITOR: no project could be opened");
}

void EditorLayer::onDetach() {
    app_->events().sink<FileDropped>().disconnect<&EditorLayer::onFileDropped>(*this);
    scripts_->stop(); // before the scene it points at goes away
    if (viewport_.id) UnloadRenderTexture(viewport_);
    actions_.reset();
    ctx_.reset();
    scene_.reset();
    scripts_.reset();
    renderer_.reset();
    workspace_.reset(); // saves imgui.ini; must happen before ImGui shuts down
}

// ---- projects and scene files ------------------------------------------------------------------

bool EditorLayer::openProject(const std::filesystem::path& path) {
    std::string error;
    auto project = Project::load(path, &error);
    if (!project) {
        TraceLog(LOG_WARNING, "EDITOR: can't open project %s: %s", path.c_str(), error.c_str());
        return false;
    }
    if (playing()) stop();
    code_.closeAll(); // the user already chose what to do with unsaved tabs (guard)
    prefab_->close();
    scene_->clear(); // every asset handle is about to become invalid
    ctx_->selected = entt::null;
    app_->assets().setRoot(project->assets());
    scripts_->setAssetRoot(project->assets());
    browser_.setRoot(project->assets(), project->scratch() / "trash");
    ctx_->prefabDir = project->assets() / "prefabs";
    project_ = std::move(*project);
    applyProjectSettings();
    workspace_->addRecentProject(project_.root.string());
    TraceLog(LOG_INFO, "EDITOR: opened project %s (%s)", project_.name.c_str(), project_.root.c_str());

    std::error_code ec;
    if (std::filesystem::exists(project_.startupScenePath(), ec)) loadScene(project_.startupScenePath());
    else newScene();
    return true;
}

void EditorLayer::openScene(const std::filesystem::path& file) {
    guard([this, file] { loadScene(file); });
}

void EditorLayer::loadScene(const std::filesystem::path& file) {
    if (playing()) stop();
    ctx_->selected = entt::null;
    if (!scene_io::load(*scene_, file)) {
        TraceLog(LOG_ERROR, "EDITOR: couldn't load scene %s", file.c_str());
        return;
    }
    scenePath_ = file;
    actions_->reset(true);
    scripts_->validate(*scene_);
}

void EditorLayer::newScene() {
    if (playing()) stop();
    ctx_->selected = entt::null;
    scene_io::fromJson(*scene_, templates::kScene);
    scenePath_.clear(); // untitled until Save As
    actions_->reset(false);
    scripts_->validate(*scene_);
}

void EditorLayer::buildDemoScene() {
    scene_->clear();
    auto& reg = scene_->registry();
    auto& assets = app_->assets();
    const auto cube = assets.model("builtin:cube");
    const auto sphere = assets.model("builtin:sphere");

    auto make = [&](const char* name, Vector3 pos, Vector3 scale, ModelHandle model, Color tint, const char* material) {
        const entt::entity e = scene_->create(name);
        auto& t = reg.get<TransformComponent>(e);
        t.position = pos;
        t.scale = scale;
        reg.emplace<MeshRenderer>(e, model, tint, std::string("materials/") + material + ".mat.json");
        return e;
    };

    const entt::entity ground = make("Ground", {0, -0.5f, 0}, {24, 1, 24}, cube, {90, 95, 105, 255}, "Stone");
    reg.emplace<RigidBody>(ground, BodyType::Static);
    reg.emplace<Collider>(ground);

    const entt::entity player = make("Player", {0, 1, 0}, {1, 1, 1}, cube, {70, 140, 240, 255}, "Player");
    reg.emplace<RigidBody>(player).lockRotation = true; // stays upright, and so does its camera
    reg.emplace<Collider>(player);
    reg.emplace<Script>(player, "player.swag");

    const entt::entity coin = make("Coin", {0, 0.8f, -4}, {0.6f, 0.6f, 0.6f}, sphere, {250, 200, 40, 255}, "Gold");
    reg.emplace<RigidBody>(coin, BodyType::Static);
    reg.emplace<Collider>(coin, ColliderShape::Sphere).trigger = true;
    reg.emplace<Script>(coin, "coin.swag");

    const entt::entity spinner = make("Spinner", {-5, 1.5f, -2}, {1, 3, 0.4f}, cube, {200, 90, 160, 255}, "Lava");
    reg.emplace<RigidBody>(spinner, BodyType::Kinematic);
    reg.emplace<Collider>(spinner);
    reg.emplace<Script>(spinner, "spinner.swag");

    const entt::entity spawner = scene_->create("Spawner");
    reg.get<TransformComponent>(spawner).position = {5, 8, -3};
    reg.emplace<Script>(spawner, "spawner.swag");

    for (int i = 0; i < 4; ++i) {
        const entt::entity box = make("Crate", {4, 0.5f + static_cast<float>(i), 2}, {1, 1, 1}, cube,
                                      ColorFromHSV(30.0f + static_cast<float>(i) * 12.0f, 0.55f, 0.85f), "Wood");
        reg.emplace<RigidBody>(box);
        reg.emplace<Collider>(box);
    }

    const entt::entity cam = scene_->create("Camera");
    auto& ct = reg.get<TransformComponent>(cam);
    ct.position = {0, 9, 13};
    ct.rotation = QuaternionFromEuler(-32.0f * DEG2RAD, 0, 0);
    reg.emplace<CameraComponent>(cam);
    hierarchy::attach(reg, cam, player); // follows the player; movement is relative to it
}

// ---- scene / play mode -------------------------------------------------------------------------

void EditorLayer::setMouseCaptured(bool on) {
    mouseCaptured_ = on;
    ImGuiIO& io = ImGui::GetIO();
    if (on) {
        DisableCursor();
        // Clicks go to the game, not the panels. NoMouseCursorChange matters too: otherwise the
        // ImGui backend shows the cursor again every frame, undoing the capture.
        io.ConfigFlags |= ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange;
        focusViewport_ = true;
    } else {
        if (IsCursorHidden()) EnableCursor();
        io.ConfigFlags &= ~(ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange);
    }
}

void EditorLayer::play() {
    actions_->commit(); // the pre-play state is an undo step of its own
    if (workspace_->prefs().captureMouse) setMouseCaptured(true);
    skyClockAtPlay_ = scene_->skyClock();
    scriptClock_ = 0.0f;
    snapshot_ = scene_io::toJson(*scene_);
    scripts_->clearMessages();
    paused_ = false;
    scene_->setSimulating(true);
    scripts_->start(*scene_);
}

void EditorLayer::stop() {
    scripts_->stop();
    setMouseCaptured(false); // also frees a mouse a script locked
    scene_->setSkyClock(skyClockAtPlay_); // the sky goes back with the rest of the level
    scene_->setSimulating(false);
    paused_ = false;
    scene_io::fromJson(*scene_, snapshot_); // entity ids change: drop selection
    ctx_->selected = entt::null;
    scripts_->validate(*scene_);
}

void EditorLayer::save() {
    if (scenePath_.empty()) { // untitled: ask for a name first
        openPopup_ = Popup::SaveAs;
        return;
    }
    if (playing()) { // save the level as it was before Play (never mid-simulation), and keep playing
        std::ofstream out(scenePath_, std::ios::binary | std::ios::trunc);
        if (!(out << snapshot_)) return TraceLog(LOG_ERROR, "EDITOR: couldn't save %s", scenePath_.c_str());
        actions_->markSaved(); // the snapshot is the last committed (pre-Play) state
        TraceLog(LOG_INFO, "EDITOR: saved %s (the level as it was before Play)", scenePath_.c_str());
        return;
    }
    actions_->commit();
    if (!scene_io::save(*scene_, scenePath_)) {
        TraceLog(LOG_ERROR, "EDITOR: couldn't save %s", scenePath_.c_str());
        return;
    }
    actions_->markSaved();
    TraceLog(LOG_INFO, "EDITOR: saved %s", scenePath_.c_str());
    if (afterSave_) std::exchange(afterSave_, nullptr)(); // "Save" in the unsaved-changes prompt
}

void EditorLayer::saveAs(const std::string& name) {
    const std::string file = name.ends_with(".scene.json") ? name : name + ".scene.json";
    scenePath_ = project_.assets() / "scenes" / file;
    save();
}

void EditorLayer::reload() {
    if (scenePath_.empty()) return;
    if (playing()) stop();
    ctx_->selected = entt::null;
    if (!scene_io::load(*scene_, scenePath_)) TraceLog(LOG_WARNING, "EDITOR: couldn't reload %s", scenePath_.c_str());
    actions_->reset(true);
    scripts_->validate(*scene_);
}

void EditorLayer::guard(std::function<void()> then, bool scripts) {
    actions_->commit();
    if (!actions_->dirty() && !(scripts && (code_.hasUnsaved() || prefab_->hasUnsaved()))) return then();
    afterSave_ = std::move(then);
    guardScripts_ = scripts;
    openPopup_ = Popup::Discard;
}

void EditorLayer::requestClose() {
    guard([this] { app_->quit(); }, true);
}

void EditorLayer::openCode(const std::filesystem::path& file, int line) {
    if (!workspace_->prefs().builtInCodeEditor) return openExternally(file, line);
    code_.open(file, line);
    *workspace_->open(Workspace::Code) = true;
}

void EditorLayer::openExternally(const std::filesystem::path& file, int line) {
    const std::string& command = workspace_->prefs().externalEditor;
    if (command.empty()) {
        OpenURL(("file://" + file.string()).c_str());
        return;
    }
    // Fill the template; the path is single-quoted for the shell (a ' inside becomes '\'').
    std::string quoted = "'";
    for (const char c : file.string()) quoted += c == '\'' ? std::string("'\\''") : std::string(1, c);
    quoted += "'";
    std::string cmd = command;
    auto fill = [&](std::string_view key, const std::string& value) {
        for (size_t at = cmd.find(key); at != std::string::npos; at = cmd.find(key, at + value.size())) cmd.replace(at, key.size(), value);
    };
    fill("{file}", quoted);
    fill("{line}", std::to_string(std::max(line, 1)));
    if (command.find("{file}") == std::string::npos) cmd += " " + quoted;
    TraceLog(LOG_INFO, "EDITOR: %s", cmd.c_str());
    if (std::system((cmd + " >/dev/null 2>&1 &").c_str()) != 0) TraceLog(LOG_WARNING, "EDITOR: couldn't run the external editor");
}

std::string EditorLayer::sceneLabel() const {
    return scenePath_.empty() ? "Untitled scene" : std::filesystem::relative(scenePath_, project_.assets()).generic_string();
}

void EditorLayer::placeAsset(const std::string& asset, Vector3 at) {
    const std::filesystem::path file = project_.assets() / asset;
    entt::entity e = entt::null;
    switch (kindOf(file, false)) {
    case AssetKind::Prefab: {
        std::ifstream in(file, std::ios::binary);
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        try {
            e = scene_io::instantiate(*scene_, text);
        } catch (const std::exception& ex) {
            TraceLog(LOG_ERROR, "EDITOR: %s: %s", asset.c_str(), ex.what());
            return;
        }
        break;
    }
    case AssetKind::Model3D:
        e = scene_->create(file.stem().string());
        scene_->registry().emplace<MeshRenderer>(e, app_->assets().model(asset));
        break;
    default: return;
    }
    scene_->registry().get<TransformComponent>(e).position = at;
    ctx_->selected = e;
    actions_->commit();
}

void EditorLayer::onFileDropped(const FileDropped& e) { browser_.importFiles({e.path}); }

// ---- per frame ---------------------------------------------------------------------------------

void EditorLayer::onFixedUpdate(float dt) {
    if (paused_ && !stepOnce_) return;
    stepOnce_ = false;
    scene_->fixedUpdate(dt); // physics step + transform sync
    if (!playing()) return;
    // Scripts tick at their own rate (project setting); physics events wait for the next tick.
    scripts_->collectPhysicsEvents();
    const float scriptDt = 1.0f / static_cast<float>(project_.settings.scriptRate);
    scriptClock_ += dt;
    for (int i = 0; i < 8 && scriptClock_ >= scriptDt; ++i) {
        scripts_->fixedUpdate(scriptDt); // physics events -> scripts, then scripts tick
        scriptClock_ -= scriptDt;
    }
    scriptClock_ = std::min(scriptClock_, scriptDt); // never build up a backlog
}

void EditorLayer::onUpdate(float dt) {
    scripts_->pollHotReload(dt);
    app_->setTimeScale(playing() ? scene_->timeScale() : 1.0f); // time.scale from scripts
    if (!gameCamActive_) camera_.update(viewportHovered_, dt);
    // Time of day moves while previewing, or in Play when the level says time passes.
    if (scene_->skyPreview() || (playing() && !paused_ && scene_->world().sky.timeRunning)) scene_->advanceSky(dt);
    shortcuts();

    if (const std::string title = windowTitle(); title != osTitle_) {
        osTitle_ = title;
        SetWindowTitle(title.c_str()); // taskbar / alt-tab
    }
}

void EditorLayer::shortcuts() {
    // Play: Esc stops (and gives the mouse back); Shift+F1 frees the mouse but keeps playing.
    if (playing() && IsKeyPressed(KEY_ESCAPE)) return stop();
    if (playing() && shiftDown() && IsKeyPressed(KEY_F1)) setMouseCaptured(!mouseCaptured_); // free / take back
    if (!playing() && IsCursorHidden() && IsKeyPressed(KEY_ESCAPE)) EnableCursor(); // a script locked it
    if (IsKeyPressed(KEY_F5)) playing() ? stop() : play();
    if (IsKeyPressed(KEY_F6) && playing()) paused_ = !paused_;
    if (IsKeyPressed(KEY_F7) && playing()) paused_ = stepOnce_ = true;

    // Typing: keys belong to the field / code. The prefab editor handles its own keys.
    if (ImGui::GetIO().WantTextInput || code_.focused() || prefab_->focused()) return;
    const bool ctrl = ctrlDown();
    if (ctrl && IsKeyPressed(KEY_S)) save();
    if (ctrl && IsKeyPressed(KEY_Q)) requestClose();
    if (ctrl && IsKeyPressed(KEY_Z)) shiftDown() ? actions_->redo() : actions_->undo();
    if (ctrl && IsKeyPressed(KEY_Y)) actions_->redo();
    if (ctrl && IsKeyPressed(KEY_C)) actions_->copy();
    if (ctrl && IsKeyPressed(KEY_X)) actions_->cut();
    if (ctrl && IsKeyPressed(KEY_V)) actions_->paste();
    if (ctrl && IsKeyPressed(KEY_D)) actions_->duplicate();
    if (IsKeyPressed(KEY_DELETE)) actions_->remove();
    if (IsKeyPressed(KEY_ESCAPE)) ctx_->selected = entt::null;

    if (!viewportHovered_ || camera_.capturingMouse() || ctrl) return;
    if (IsKeyPressed(KEY_G)) workspace_->prefs().showGizmos = !workspace_->prefs().showGizmos; // works in Play too

    // Tool keys only while the viewport has the mouse (not while flying, or while the game has the mouse).
    if (playing() && mouseCaptured_) return;
    if (IsKeyPressed(KEY_W)) gizmoOp_ = ImGuizmo::TRANSLATE;
    if (IsKeyPressed(KEY_E)) gizmoOp_ = ImGuizmo::ROTATE;
    if (IsKeyPressed(KEY_R)) gizmoOp_ = ImGuizmo::SCALE;
    if (IsKeyPressed(KEY_F))
        if (const auto* t = scene_->registry().try_get<TransformComponent>(ctx_->selected))
            camera_.focus(t->position, Vector3Length(t->scale) * 0.5f);
}

void EditorLayer::onRender(float alpha) {
    if (viewportW_ <= 0 || viewportH_ <= 0) return;
    // The 3D view renders at the project's render scale and is stretched to the panel.
    const float scale = project_.settings.renderScale;
    const int rw = std::max(1, static_cast<int>(static_cast<float>(viewportW_) * scale)), rh = std::max(1, static_cast<int>(static_cast<float>(viewportH_) * scale));
    if (viewport_.texture.width != rw || viewport_.texture.height != rh) {
        if (viewport_.id) UnloadRenderTexture(viewport_);
        viewport_ = LoadRenderTexture(rw, rh);
        SetTextureFilter(viewport_.texture, TEXTURE_FILTER_BILINEAR);
    }

    // No blending outside simulation or while paused: there's no motion between steps to show.
    const float blend = playing() && !paused_ ? alpha : 1.0f;
    renderCam_ = camera_.camera();
    gameCamActive_ = false;
    if (playing() && workspace_->prefs().gameCamera)
        if (const auto cam = primaryCamera(*scene_, blend)) {
            renderCam_ = *cam;
            gameCamActive_ = true;
        }

    renderer_->prepare(*scene_, blend, renderCam_, static_cast<float>(rw) / static_cast<float>(rh));
    BeginTextureMode(viewport_);
    ClearBackground(scene_->world().background);
    BeginMode3D(renderCam_);
    renderStats_ = renderer_->draw(*scene_, renderCam_);
    if (editingView() && workspace_->prefs().showGizmos) {
        if (!gameCamActive_) DrawGrid(40, 1.0f);
        viewport::drawHelpers(*scene_, ctx_->selected);
    }
    EndMode3D();
    if (playing()) {
        scripts_->setScreenSize(rw, rh);
        drawHud(scripts_->hud()); // what scripts drew with `hud`
    }
    EndTextureMode();
}

// ---- viewport: picking + gizmo -----------------------------------------------------------------

void EditorLayer::viewportDrop(Vector2 origin) {
    if (!ImGui::BeginDragDropTarget()) return;
    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetPayload)) {
        const std::string asset = static_cast<const char*>(payload->Data);
        const ImVec2 m = ImGui::GetMousePos();
        const Vector2 local{m.x - origin.x, m.y - origin.y};
        switch (kindOf(asset, false)) {
        case AssetKind::Scene: openScene(project_.assets() / asset); break;
        case AssetKind::Prefab:
        case AssetKind::Model3D: {
            // Where the mouse ray meets the ground plane (y = 0), or 10 m ahead if it never does.
            const Ray ray = GetScreenToWorldRayEx(local, renderCam_, viewportW_, viewportH_);
            const float t = ray.direction.y < -1e-4f ? -ray.position.y / ray.direction.y : 10.0f;
            placeAsset(asset, Vector3Add(ray.position, Vector3Scale(ray.direction, t)));
            break;
        }
        case AssetKind::MasterMaterial:
        case AssetKind::MaterialInstance: // onto an entity: paint it with that material
            if (const entt::entity e = hitTest(local); e != entt::null)
                if (auto* mr = scene_->registry().try_get<MeshRenderer>(e)) {
                    mr->material = asset;
                    ctx_->selected = e;
                    actions_->commit();
                }
            break;
        case AssetKind::Script: // onto an entity: give it that script
            if (const entt::entity e = hitTest(local); e != entt::null && asset.starts_with("scripts/")) {
                scene_->registry().emplace_or_replace<Script>(e, asset.substr(std::string_view("scripts/").size()));
                ctx_->selected = e;
                actions_->commit();
                scripts_->validate(*scene_);
            }
            break;
        default: break;
        }
    }
    ImGui::EndDragDropTarget();
}

entt::entity EditorLayer::hitTest(Vector2 local) const { return viewport::pick(*scene_, renderCam_, local, viewportW_, viewportH_); }

void EditorLayer::drawGizmo(Vector2 origin, Vector2 size) {
    const Workspace::Prefs& p = workspace_->prefs();
    if (!editingView() || !p.showGizmos) return;
    viewport::gizmo(*scene_, ctx_->selected, renderCam_, origin, size, {gizmoOp_, p.gizmoWorld, p.snap, p.snapMove, p.snapRotate, p.snapScale}, this);
}

void EditorLayer::drawViewport() {
    bool* open = workspace_->open(Workspace::Viewport);
    viewportHovered_ = false;
    if (!*open) {
        viewportW_ = viewportH_ = 0;
        return;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    if (focusViewport_) {
        ImGui::SetNextWindowFocus();
        focusViewport_ = false;
    }
    if (ImGui::Begin(Workspace::kWindow[Workspace::Viewport], open)) {
        const ImVec2 size = ImGui::GetContentRegionAvail();
        viewportW_ = static_cast<int>(size.x);
        viewportH_ = static_cast<int>(size.y);
        if (viewport_.id) {
            rlImGuiImageRect(&viewport_.texture, viewportW_, viewportH_,
                             {0, 0, static_cast<float>(viewport_.texture.width), -static_cast<float>(viewport_.texture.height)});
            const ImVec2 min = ImGui::GetItemRectMin();
            const bool imageHovered = ImGui::IsItemHovered();
            viewportDrop({min.x, min.y});
            drawGizmo({min.x, min.y}, {size.x, size.y});

            // Time of day, top-right of the viewport (when the level has a sky).
            bool overOverlay = false;
            if (scene_->world().sky.enabled) {
                const ImVec2 at{min.x + size.x - 250.0f, min.y + 6.0f};
                ImGui::SetCursorScreenPos(at);
                ImGui::GetWindowDrawList()->AddRectFilled({at.x - 4, at.y - 3}, {at.x + 246, at.y + ImGui::GetFrameHeight() + 3}, IM_COL32(20, 20, 24, 170), 4.0f);
                panels::skyTime(*ctx_, true);
                const ImVec2 m = ImGui::GetIO().MousePos;
                overOverlay = m.x >= at.x - 4 && m.x <= at.x + 246 && m.y >= at.y - 3 && m.y <= at.y + ImGui::GetFrameHeight() + 3;
            }

            // Mouse freed during Play: you're editing live; a button (or Shift+F1) hands it back.
            if (playing() && !mouseCaptured_) {
                ImGui::SetCursorScreenPos({min.x + 8.0f, min.y + 6.0f});
                if (ImGui::Button("Back to game (Shift+F1)")) setMouseCaptured(true);
                overOverlay |= ImGui::IsItemHovered();
                ImGui::SameLine();
                ImGui::TextColored({1, 0.85f, 0.4f, 1}, "Editing live: click to select, W/E/R gizmos");
            }

            const ImGuiIO& io = ImGui::GetIO();
            if (imageHovered && !overOverlay && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt && !ImGuizmo::IsOver() &&
                !ImGuizmo::IsUsing() && editingView())
                ctx_->selected = hitTest({io.MousePos.x - min.x, io.MousePos.y - min.y});
        }
        viewportHovered_ = ImGui::IsWindowHovered();
        if (mouseCaptured_) viewportHovered_ = true; // the hidden cursor is "in" the game
        // While dragging the camera (or playing), keyboard goes to the viewport, and ImGui must not
        // treat WASD/QE as text navigation.
        // Freed during Play (Shift+F1) the game doesn't get input: you're editing, and W/E/R/F are tools.
        if ((viewportHovered_ || camera_.capturingMouse()) && !(playing() && !mouseCaptured_)) {
            app_->allowInputThroughUi();
            ImGui::SetNextFrameWantCaptureKeyboard(false);
        } else if (viewportHovered_) {
            ImGui::SetNextFrameWantCaptureKeyboard(false); // tool keys still reach the editor
        }
    } else {
        viewportW_ = viewportH_ = 0;
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

// ---- UI ----------------------------------------------------------------------------------------

std::string EditorLayer::windowTitle() const {
    std::string t = project_.name + " - " + sceneLabel();
    if (actions_->dirty()) t += " *";
    if (playing()) t += paused_ ? "  [Paused]" : "  [Playing]";
    return t;
}

void EditorLayer::menuBar() {
    if (!ImGui::BeginMainMenuBar()) return;
    Workspace::Prefs& prefs = workspace_->prefs();
    EditActions& edit = *actions_;

    if (ImGui::BeginMenu("File")) {
        fileMenu();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        const bool sel = edit.hasSelection();
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, edit.canUndo())) edit.undo();
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, edit.canRedo())) edit.redo();
        ImGui::Separator();
        if (ImGui::MenuItem("Cut", "Ctrl+X", false, sel)) edit.cut();
        if (ImGui::MenuItem("Copy", "Ctrl+C", false, sel)) edit.copy();
        if (ImGui::MenuItem("Paste", "Ctrl+V")) edit.paste();
        if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, sel)) edit.duplicate();
        if (ImGui::MenuItem("Delete", "Del", false, sel)) edit.remove();
        ImGui::Separator();
        if (ImGui::MenuItem("Select None", "Esc", false, sel)) ctx_->selected = entt::null;
        if (ImGui::MenuItem("Focus Selection", "F", false, sel))
            if (const auto* t = scene_->registry().try_get<TransformComponent>(ctx_->selected))
                camera_.focus(t->position, Vector3Length(t->scale) * 0.5f);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Show Gizmos", "G", &prefs.showGizmos);
        ImGui::MenuItem("Capture Mouse in Play", nullptr, &prefs.captureMouse);
        ImGui::SetItemTooltip("Play focuses the viewport and hides the mouse for the game. Esc stops; Shift+F1 frees the mouse.");
        ImGui::MenuItem("Game Camera in Play", nullptr, &prefs.gameCamera);
        ImGui::MenuItem("Gizmo in World Space", nullptr, &prefs.gizmoWorld);
        ImGui::MenuItem("Snap", nullptr, &prefs.snap);
        ImGui::Separator();
        ImGui::MenuItem("Custom Title Bar", nullptr, &prefs.customTitleBar);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Window")) {
        workspace_->windowMenu();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Layout")) {
        workspace_->layoutMenu();
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Settings", nullptr, *workspace_->open(Workspace::Settings)))
        *workspace_->open(Workspace::Settings) = !*workspace_->open(Workspace::Settings);

    if (const uint32_t errors = scripts_->errorCount()) {
        ImGui::SameLine();
        ImGui::TextColored({1.0f, 0.45f, 0.4f, 1}, "  %u script error%s", errors, errors == 1 ? "" : "s");
    }
    if (chrome_.titleBar(windowTitle().c_str())) requestClose();
    ImGui::EndMainMenuBar();
}

void EditorLayer::toolBar() {
    const float height = ImGui::GetFrameHeight() + ImGui::GetStyle().WindowPadding.y * 2.0f;
    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings;
    if (!ImGui::BeginViewportSideBar("##ToolBar", ImGui::GetMainViewport(), ImGuiDir_Up, height, kFlags)) {
        ImGui::End();
        return;
    }
    Workspace::Prefs& p = workspace_->prefs();

    // Transform tools
    if (toggleButton("Move (W)", gizmoOp_ == ImGuizmo::TRANSLATE)) gizmoOp_ = ImGuizmo::TRANSLATE;
    ImGui::SameLine();
    if (toggleButton("Rotate (E)", gizmoOp_ == ImGuizmo::ROTATE)) gizmoOp_ = ImGuizmo::ROTATE;
    ImGui::SameLine();
    if (toggleButton("Scale (R)", gizmoOp_ == ImGuizmo::SCALE)) gizmoOp_ = ImGuizmo::SCALE;
    ImGui::SameLine();
    if (ImGui::Button(p.gizmoWorld ? "World" : "Local")) p.gizmoWorld = !p.gizmoWorld;
    ImGui::SetItemTooltip("Gizmo axes: the object's own (Local) or the world's");
    ImGui::SameLine();
    ImGui::Checkbox("Gizmos (G)", &p.showGizmos);
    ImGui::SameLine();
    ImGui::Checkbox("Snap", &p.snap);
    ImGui::SetItemTooltip("Hold Ctrl to flip snapping while dragging");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70.0f);
    if (gizmoOp_ == ImGuizmo::ROTATE) ImGui::DragFloat("##snap", &p.snapRotate, 1.0f, 1.0f, 90.0f, "%.0f deg");
    else if (gizmoOp_ == ImGuizmo::SCALE) ImGui::DragFloat("##snap", &p.snapScale, 0.01f, 0.01f, 10.0f, "%.2f");
    else ImGui::DragFloat("##snap", &p.snapMove, 0.05f, 0.05f, 100.0f, "%.2f m");

    // Play controls, centred
    const float playW = 220.0f;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 24.0f, ImGui::GetWindowWidth() * 0.5f - playW * 0.5f));
    if (playing() ? toggleButton("Stop (F5)", true) : ImGui::Button("Play (F5)")) playing() ? stop() : play();
    ImGui::SameLine();
    ImGui::BeginDisabled(!playing());
    if (toggleButton(paused_ ? "Resume (F6)" : "Pause (F6)", paused_)) paused_ = !paused_;
    ImGui::SameLine();
    if (ImGui::Button("Step (F7)")) paused_ = stepOnce_ = true;
    ImGui::EndDisabled();

    // Right side
    const float rightW = 150.0f;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 24.0f, ImGui::GetWindowWidth() - rightW));
    ImGui::Checkbox("Game camera", &p.gameCamera);
    ImGui::SetItemTooltip("During Play, look through the scene's primary Camera");
    ImGui::End();
}

namespace {

template <size_t N>
void setText(std::array<char, N>& buf, std::string_view text) {
    buf.fill('\0');
    std::copy_n(text.begin(), std::min(text.size(), N - 1), buf.begin());
}

/// Every scene file in the project, relative to assets/.
std::vector<std::string> sceneFiles(const std::filesystem::path& assets) {
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& e : std::filesystem::recursive_directory_iterator(assets, ec))
        if (e.is_regular_file() && kindOf(e.path(), false) == AssetKind::Scene)
            out.push_back(std::filesystem::relative(e.path(), assets).generic_string());
    std::ranges::sort(out);
    return out;
}

enum class Choice { None, Ok, Cancel };

/// OK / Cancel row; Enter (when `submitted`) counts as OK, Escape as Cancel.
Choice okCancel(const char* ok, bool enabled, bool submitted = false) {
    ImGui::Spacing();
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::Button(ok) || (submitted && enabled);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (pressed) return Choice::Ok;
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) return Choice::Cancel;
    return Choice::None;
}

} // namespace

void EditorLayer::fileMenu() {
    if (ImGui::MenuItem("New Scene")) guard([this] { newScene(); });
    if (ImGui::BeginMenu("Open Scene")) {
        const auto scenes = sceneFiles(project_.assets());
        if (scenes.empty()) ImGui::TextDisabled("No scenes in this project yet");
        for (const std::string& rel : scenes)
            if (ImGui::MenuItem(rel.c_str(), nullptr, project_.assets() / rel == scenePath_)) openScene(project_.assets() / rel);
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Save Scene", "Ctrl+S")) save();
    if (ImGui::MenuItem("Save Scene As...")) {
        setText(text1_, scenePath_.empty() ? "main" : scenePath_.filename().string());
        openPopup_ = Popup::SaveAs;
    }
    if (ImGui::MenuItem("Reload Scene", nullptr, false, !scenePath_.empty())) guard([this] { reload(); });
    if (ImGui::MenuItem("Set as Startup Scene", nullptr, false, !scenePath_.empty())) {
        project_.startupScene = sceneLabel();
        project_.save();
    }
    ImGui::SetItemTooltip("The scene the game opens with (now: %s)", project_.startupScene.c_str());
    if (ImGui::MenuItem("New Demo Scene"))
        guard([this] {
            newScene();
            buildDemoScene();
            actions_->reset(false);
            scripts_->validate(*scene_);
        });
    ImGui::Separator();
    if (ImGui::MenuItem("New Project...")) {
        setText(text1_, "MyGame");
        setText(text2_, project_.root.parent_path().string());
        openPopup_ = Popup::NewProject;
    }
    if (ImGui::MenuItem("Open Project...")) {
        setText(text1_, project_.root.parent_path().string() + "/");
        openPopup_ = Popup::OpenProject;
    }
    if (ImGui::BeginMenu("Recent Projects", workspace_->recentProjects().size() > 1)) {
        const std::vector<std::string> recent = workspace_->recentProjects(); // copy: opening reorders the list
        for (const std::string& entry : recent) {
            const std::filesystem::path path = entry;
            if (path == project_.root) continue;
            if (ImGui::MenuItem(path.filename().c_str(), path.c_str()))
                guard([this, path] {
                    if (!openProject(path)) workspace_->removeRecentProject(path.string());
                }, true);
        }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Project Settings...")) *workspace_->open(Workspace::ProjectSettings) = true;
    if (ImGui::MenuItem("Show Project Folder")) OpenURL(("file://" + project_.root.string()).c_str());
    ImGui::Separator();
    if (ImGui::MenuItem("Quit", "Ctrl+Q")) requestClose();
}

void EditorLayer::popups() {
    static constexpr const char* kTitle[] = {"", "Unsaved Changes", "Save Scene As", "New Project", "Open Project", "Project Settings"};
    if (openPopup_ != Popup::None) {
        ImGui::OpenPopup(kTitle[static_cast<int>(openPopup_)]);
        openPopup_ = Popup::None;
        popupError_.clear();
    }
    auto modal = [](Popup p) { return ImGui::BeginPopupModal(kTitle[static_cast<int>(p)], nullptr, ImGuiWindowFlags_AlwaysAutoResize); };
    auto focusFirst = [] { if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere(); };
    auto error = [this] { if (!popupError_.empty()) ImGui::TextColored({1.0f, 0.45f, 0.4f, 1}, "%s", popupError_.c_str()); };

    if (modal(Popup::Discard)) {
        const bool scene = actions_->dirty(), scripts = guardScripts_ && (code_.hasUnsaved() || prefab_->hasUnsaved());
        ImGui::Text("Save changes to %s%s%s?", scene ? sceneLabel().c_str() : "", scene && scripts ? " and " : "",
                    scripts ? "open scripts/prefab" : "");
        ImGui::Spacing();
        if (ImGui::Button("Save")) {
            ImGui::CloseCurrentPopup();
            if (scripts) code_.saveAll(), prefab_->save();
            if (scene && scenePath_.empty()) { // name it first; save() then runs the waiting action
                setText(text1_, "main");
                openPopup_ = Popup::SaveAs;
            } else if (scene) {
                save();
            } else if (auto then = std::exchange(afterSave_, nullptr)) {
                then();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Don't Save")) {
            ImGui::CloseCurrentPopup();
            if (auto then = std::exchange(afterSave_, nullptr)) then();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            afterSave_ = nullptr;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (modal(Popup::SaveAs)) {
        ImGui::TextDisabled("Saved in assets/scenes/");
        focusFirst();
        const bool enter = ImGui::InputText("Name", text1_.data(), text1_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        const std::string name = text1_.data();
        const bool valid = !name.empty() && name.find('/') == std::string::npos;
        switch (okCancel("Save", valid, enter)) {
        case Choice::Ok: ImGui::CloseCurrentPopup(); saveAs(name); break;
        case Choice::Cancel: afterSave_ = nullptr; ImGui::CloseCurrentPopup(); break;
        case Choice::None: break;
        }
        ImGui::EndPopup();
    }

    if (modal(Popup::NewProject)) {
        focusFirst();
        ImGui::InputText("Name", text1_.data(), text1_.size());
        ImGui::InputText("Location", text2_.data(), text2_.size());
        const std::filesystem::path root = std::filesystem::path(text2_.data()) / text1_.data();
        ImGui::TextDisabled("Creates %s", root.c_str());
        error();
        if (const Choice c = okCancel("Create", text1_[0] && text2_[0]); c == Choice::Ok) {
            if (auto created = Project::create(root, text1_.data(), &popupError_)) {
                ImGui::CloseCurrentPopup();
                guard([this, root] { openProject(root); }, true);
            }
        } else if (c == Choice::Cancel) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (modal(Popup::OpenProject)) {
        ImGui::TextDisabled("The folder that holds project.json");
        focusFirst();
        const bool enter = ImGui::InputText("Folder", text1_.data(), text1_.size(), ImGuiInputTextFlags_EnterReturnsTrue);
        error();
        if (const Choice c = okCancel("Open", text1_[0] != '\0', enter); c == Choice::Ok) {
            const std::filesystem::path path = text1_.data();
            if (Project::load(path, &popupError_)) {
                ImGui::CloseCurrentPopup();
                guard([this, path] { openProject(path); }, true);
            }
        } else if (c == Choice::Cancel) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

}

void EditorLayer::applyProjectSettings() {
    const ProjectSettings& s = project_.settings;
    app_->setFixedDt(1.0f / static_cast<float>(s.physicsRate));
    scene_->setSubSteps(s.physicsSubSteps);
    renderer_->setLighting(s.lighting);
    prefab_->setLighting(s.lighting);
}

// The Lighting section of Project Settings. True when an edit finished (save now).
bool EditorLayer::drawLightingSettings(LightingSettings& l) {
    bool done = false;
    const auto track = [&] { done |= ImGui::IsItemDeactivatedAfterEdit(); };
    ImGui::SeparatorText("Lighting");
    int method = static_cast<int>(l.method);
    if (ImGui::Combo("Illumination", &method, kIlluminationLabels.data(), static_cast<int>(kIlluminationLabels.size())))
        l.method = static_cast<Illumination>(method), done = true;
    ImGui::SetItemTooltip("How the sun/moon light is blocked and bounced. More methods (GI) slot in here.");
    if (l.method != Illumination::CascadedShadows) return done;

    ShadowSettings& s = l.shadows;
    ImGui::PushID("shadows");
    ImGui::SliderInt("Cascades", &s.cascades, 1, ShadowSettings::kMaxCascades);
    track();
    ImGui::SetItemTooltip("Slices of the view, near to far, each with its own shadow map: more = sharper far shadows, more draws");
    static constexpr int kSizes[] = {512, 1024, 2048, 4096};
    if (ImGui::BeginCombo("Resolution", TextFormat("%d", s.resolution))) {
        for (const int size : kSizes)
            if (ImGui::Selectable(TextFormat("%d", size), size == s.resolution)) s.resolution = size, done = true;
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Texels per cascade side. Memory: %.0f MB", static_cast<double>(s.resolution) * s.resolution *
                          (s.cascades > 1 ? 2 : 1) * (s.cascades > 2 ? 2 : 1) * 4.0 / (1024.0 * 1024.0));
    ImGui::SliderFloat("Distance", &s.distance, 5.0f, 500.0f, "%.0f m", ImGuiSliderFlags_Logarithmic);
    track();
    ImGui::SetItemTooltip("How far from the camera shadows reach (they fade out at the end)");
    ImGui::SliderFloat("Split Distribution", &s.splitLambda, 0.0f, 1.0f, "%.2f");
    track();
    ImGui::SetItemTooltip("0 = even slices, 1 = logarithmic (most detail close to the camera)");
    static constexpr const char* kSoftness[] = {"Hard", "Soft", "Softer", "Softest"};
    ImGui::SliderInt("Softness", &s.softness, 0, 3, kSoftness[std::clamp(s.softness, 0, 3)]);
    track();
    ImGui::SetItemTooltip("Filter width: 2x2, 4x4, 6x6 or 8x8 shadow-map taps per pixel");
    ImGui::SliderFloat("Strength", &s.strength, 0.0f, 1.0f, "%.2f");
    track();
    ImGui::SliderFloat("Cascade Blend", &s.blend, 0.0f, 0.5f, "%.2f");
    track();
    ImGui::SetItemTooltip("Fraction of each cascade cross-faded into the next, hiding the seam");
    ImGui::SliderFloat("Depth Bias", &s.bias, 0.0f, 5.0f, "%.2f texels");
    track();
    ImGui::SetItemTooltip("Raise if surfaces shadow themselves in stripes (acne); lower if shadows detach from their casters");
    ImGui::SliderFloat("Normal Bias", &s.normalBias, 0.0f, 5.0f, "%.2f texels");
    track();
    ImGui::SetItemTooltip("Pushes the lookup off the surface: fixes acne on slopes with less detaching than depth bias");
    ImGui::PopID();
    return done;
}

// Project-wide settings, saved in project.json the moment an edit finishes.
void EditorLayer::drawProjectSettings() {
    bool* open = workspace_->open(Workspace::ProjectSettings);
    if (!*open) return;
    if (!ImGui::Begin(Workspace::kWindow[Workspace::ProjectSettings], open)) return ImGui::End();
    ProjectSettings& s = project_.settings;
    bool done = false;
    const auto track = [&] { done |= ImGui::IsItemDeactivatedAfterEdit(); };

    ImGui::SeparatorText("Project");
    if (ImGui::InputText("Name", &project_.name)) {}
    track();
    if (ImGui::BeginCombo("Startup Scene", project_.startupScene.c_str())) {
        for (const std::string& rel : sceneFiles(project_.assets()))
            if (ImGui::Selectable(rel.c_str(), rel == project_.startupScene)) project_.startupScene = rel, done = true;
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("The scene the shipped game opens with");

    ImGui::SeparatorText("Simulation");
    ImGui::SliderInt("Physics Rate", &s.physicsRate, 15, 240, "%d steps/s");
    track();
    ImGui::SetItemTooltip("Physics steps per second. Higher = steadier fast objects and stacks, more CPU.");
    ImGui::SliderInt("Physics Sub-steps", &s.physicsSubSteps, 1, 8);
    track();
    ImGui::SetItemTooltip("Solver iterations inside each step: more = stiffer stacks and joints");
    ImGui::SliderInt("Script Rate", &s.scriptRate, 10, 240, "%d ticks/s");
    track();
    ImGui::SetItemTooltip("How often `when tick` runs (deltaTime = 1 / rate). Collisions between ticks still arrive.");

    ImGui::SeparatorText("Rendering");
    ImGui::SliderFloat("Render Scale", &s.renderScale, 0.25f, 2.0f, "%.2fx");
    track();
    ImGui::SetItemTooltip("3D resolution as a fraction of the window (or viewport): 0.5 renders a quarter of the pixels");
    ImGui::SliderInt("Max FPS", &s.maxFps, 0, 360, s.maxFps == 0 ? "unlimited" : "%d");
    track();
    done |= ImGui::Checkbox("VSync", &s.vsync);
    ImGui::TextDisabled("Max FPS and VSync apply to the shipped game (the editor keeps its own).");

    done |= drawLightingSettings(s.lighting);

    ImGui::SeparatorText("Game Window");
    int size[2] = {s.windowWidth, s.windowHeight};
    if (ImGui::InputInt2("Size", size)) s.windowWidth = std::max(320, size[0]), s.windowHeight = std::max(200, size[1]);
    track();
    done |= ImGui::Checkbox("Fullscreen", &s.fullscreen);
    ImGui::SameLine();
    done |= ImGui::Checkbox("Anti-aliasing (MSAA 4x)", &s.msaa);

    applyProjectSettings(); // live: the editor's Play uses them right away
    if (done) {
        std::string error;
        if (!project_.save(&error)) TraceLog(LOG_ERROR, "EDITOR: %s", error.c_str());
    }
    ImGui::TextDisabled("Saved to %s", project_.file().c_str());
    ImGui::End();
}

void EditorLayer::drawStats() {
    bool* open = workspace_->open(Workspace::Stats);
    if (!*open) return;
    if (ImGui::Begin(Workspace::kWindow[Workspace::Stats], open)) {
        ImGui::Text("FPS: %d  (%.2f ms)", GetFPS(), static_cast<double>(GetFrameTime()) * 1000.0);
        ImGui::Text("Entities: %zu", scene_->registry().view<const Tag>().size());
        ImGui::Text("Bodies: %u", scene_->physics().bodyCount());
        ImGui::Text("Draw calls: %u (+%u shadow)", renderStats_.drawCalls, renderStats_.shadowDrawCalls);
        ImGui::Text("Script instructions/step: %u", scripts_->instructionsLastStep());
        ImGui::Text("Fly speed: %.1f", static_cast<double>(camera_.flySpeed()));
        ImGui::TextDisabled("RMB look + WASD/QE fly, Shift fast\nAlt+LMB orbit, MMB pan, wheel zoom, F focus\n"
                            "LMB select, W/E/R move/rotate/scale, Ctrl snap, G gizmos");
    }
    ImGui::End();
}

void EditorLayer::onBeforeImGui() { workspace_->beforeFrame(); }

void EditorLayer::onImGui() {
    chrome_.setCustom(workspace_->prefs().customTitleBar);
    ImGuizmo::BeginFrame();

    menuBar();
    toolBar();
    workspace_->dockSpace(); // after the bars: it fills what they leave

    drawViewport();
    panels::hierarchy(*ctx_, workspace_->open(Workspace::Hierarchy));
    panels::inspector(*ctx_, workspace_->open(Workspace::Inspector));
    panels::console(*ctx_, workspace_->open(Workspace::Console));
    panels::worldSettings(*ctx_, workspace_->open(Workspace::WorldSettings));
    browser_.setZoom(workspace_->prefs().browserZoom);
    browser_.draw(*ctx_, workspace_->open(Workspace::ContentBrowser));
    workspace_->prefs().browserZoom = browser_.zoom(); // remembered in imgui.ini
    const Workspace::Prefs& prefs = workspace_->prefs();
    code_.draw(*ctx_, workspace_->open(Workspace::Code),
               {prefs.codeFontSize, static_cast<int>(prefs.codeTabSize), prefs.codeWhitespace, prefs.codeMiniMap, prefs.codeLight});
    settings_.draw(*workspace_, workspace_->open(Workspace::Settings));
    material_.draw(*ctx_, workspace_->open(Workspace::Material));
    prefab_->draw(*ctx_, workspace_->open(Workspace::Prefab));
    drawStats();
    drawProjectSettings();

    workspace_->popups();
    popups();
    chrome_.edges();

    // An edit is "done" when the mouse or Enter/Tab is released: record it as one undo step.
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) || ImGui::IsKeyReleased(ImGuiKey_Enter) ||
        ImGui::IsKeyReleased(ImGuiKey_KeypadEnter) || ImGui::IsKeyReleased(ImGuiKey_Tab))
        actions_->commit();
}
