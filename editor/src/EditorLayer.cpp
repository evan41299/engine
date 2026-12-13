#include "EditorLayer.hpp"

#include <cfloat>

#include <imgui.h>
// ImGuizmo.h needs imgui.h first (kept in its own block so include sorting can't swap them).
#include <ImGuizmo.h>

#include <rlImGui.h>
#include <rlgl.h>

#include <engine/core/Application.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/SceneSerializer.hpp>

using namespace eng;

namespace {

/// Inverse of MatrixToFloatV: raylib stores m0,m4,m8,m12 first; float16 is column-major.
Matrix fromFloatV(const float* v) {
    return {v[0], v[4], v[8], v[12], v[1], v[5], v[9], v[13], v[2], v[6], v[10], v[14], v[3], v[7], v[11], v[15]};
}

constexpr Vector3 kHelperSize{0.4f, 0.4f, 0.4f}; // pickable box for entities without a mesh

} // namespace

// ---- lifecycle ---------------------------------------------------------------------------------

void EditorLayer::onAttach(Application& app) {
    app_ = &app;
    const auto& root = app.assets().root();
    scene_ = std::make_unique<Scene>(app.assets());
    scripts_ = std::make_unique<ScriptSystem>(root, app.input(), app.audio());
    ctx_ = std::make_unique<EditorContext>(EditorContext{*scene_, *scripts_, entt::null, root / "prefabs"});
    renderer_ = std::make_unique<SceneRenderer>();
    scenePath_ = root / "scenes" / "main.scene.json";
    gizmoOp_ = ImGuizmo::TRANSLATE;
    if (!scene_io::load(*scene_, scenePath_)) buildDemoScene();
    scripts_->validate(*scene_);
}

void EditorLayer::onDetach() {
    scripts_->stop(); // before the scene it points at goes away
    if (viewport_.id) UnloadRenderTexture(viewport_);
    ctx_.reset();
    scene_.reset();
    scripts_.reset();
    renderer_.reset();
}

void EditorLayer::buildDemoScene() {
    scene_->clear();
    auto& reg = scene_->registry();
    auto& assets = app_->assets();
    const auto cube = assets.model("builtin:cube");
    const auto sphere = assets.model("builtin:sphere");

    auto make = [&](const char* name, Vector3 pos, Vector3 scale, ModelHandle model, Color tint) {
        const entt::entity e = scene_->create(name);
        auto& t = reg.get<TransformComponent>(e);
        t.position = pos;
        t.scale = scale;
        reg.emplace<MeshRenderer>(e, model, tint);
        return e;
    };

    const entt::entity ground = make("Ground", {0, -0.5f, 0}, {24, 1, 24}, cube, {90, 95, 105, 255});
    reg.emplace<RigidBody>(ground, BodyType::Static);
    reg.emplace<Collider>(ground);

    const entt::entity player = make("Player", {0, 1, 0}, {1, 1, 1}, cube, {70, 140, 240, 255});
    reg.emplace<RigidBody>(player);
    reg.emplace<Collider>(player);
    reg.emplace<Script>(player, "player.swag");

    const entt::entity coin = make("Coin", {0, 0.8f, -4}, {0.6f, 0.6f, 0.6f}, sphere, {250, 200, 40, 255});
    reg.emplace<RigidBody>(coin, BodyType::Static);
    reg.emplace<Collider>(coin, ColliderShape::Sphere).trigger = true;
    reg.emplace<Script>(coin, "coin.swag");

    const entt::entity spinner = make("Spinner", {-5, 1.5f, -2}, {1, 3, 0.4f}, cube, {200, 90, 160, 255});
    reg.emplace<RigidBody>(spinner, BodyType::Kinematic);
    reg.emplace<Collider>(spinner);
    reg.emplace<Script>(spinner, "spinner.swag");

    const entt::entity spawner = scene_->create("Spawner");
    reg.get<TransformComponent>(spawner).position = {5, 8, -3};
    reg.emplace<Script>(spawner, "spawner.swag");

    for (int i = 0; i < 4; ++i) {
        const entt::entity box = make("Crate", {4, 0.5f + static_cast<float>(i), 2}, {1, 1, 1}, cube,
                                      ColorFromHSV(30.0f + static_cast<float>(i) * 12.0f, 0.55f, 0.85f));
        reg.emplace<RigidBody>(box);
        reg.emplace<Collider>(box);
    }

    const entt::entity cam = scene_->create("Camera");
    auto& ct = reg.get<TransformComponent>(cam);
    ct.position = {0, 9, 13};
    ct.rotation = QuaternionFromEuler(-32.0f * DEG2RAD, 0, 0);
    reg.emplace<CameraComponent>(cam);
}

// ---- play mode ---------------------------------------------------------------------------------

void EditorLayer::play() {
    snapshot_ = scene_io::toJson(*scene_);
    scripts_->clearMessages();
    scene_->setSimulating(true);
    scripts_->start(*scene_);
}

void EditorLayer::stop() {
    scripts_->stop();
    scene_->setSimulating(false);
    scene_io::fromJson(*scene_, snapshot_); // entity ids change: drop selection
    ctx_->selected = entt::null;
    scripts_->validate(*scene_);
}

void EditorLayer::save() {
    if (scene_->simulating()) return; // never save mid-simulation state
    if (scene_io::save(*scene_, scenePath_)) TraceLog(LOG_INFO, "EDITOR: saved %s", scenePath_.c_str());
}

// ---- per frame ---------------------------------------------------------------------------------

void EditorLayer::onFixedUpdate(float dt) {
    scene_->fixedUpdate(dt);   // physics step + transform sync
    scripts_->fixedUpdate(dt); // physics events -> scripts, then scripts tick
}

void EditorLayer::onUpdate(float dt) {
    scripts_->pollHotReload(dt);
    if (!gameCamActive_) camera_.update(viewportHovered_, dt);

    const ImGuiIO& io = ImGui::GetIO();
    if (IsKeyPressed(KEY_F5)) scene_->simulating() ? stop() : play();
    if (io.WantTextInput) return;
    if (IsKeyDown(KEY_LEFT_CONTROL) && IsKeyPressed(KEY_S)) save();

    if (!viewportHovered_ || camera_.capturingMouse() || scene_->simulating()) return;
    if (IsKeyPressed(KEY_W)) gizmoOp_ = ImGuizmo::TRANSLATE;
    if (IsKeyPressed(KEY_E)) gizmoOp_ = ImGuizmo::ROTATE;
    if (IsKeyPressed(KEY_R)) gizmoOp_ = ImGuizmo::SCALE;
    if (IsKeyPressed(KEY_F))
        if (const auto* t = scene_->registry().try_get<TransformComponent>(ctx_->selected))
            camera_.focus(t->position, Vector3Length(t->scale) * 0.5f);
}

void EditorLayer::onRender(float alpha) {
    if (viewportW_ <= 0 || viewportH_ <= 0) return;
    if (viewport_.texture.width != viewportW_ || viewport_.texture.height != viewportH_) {
        if (viewport_.id) UnloadRenderTexture(viewport_);
        viewport_ = LoadRenderTexture(viewportW_, viewportH_);
    }

    // Outside simulation there's no previous pose to blend from: draw the edited state.
    const float blend = scene_->simulating() ? alpha : 1.0f;
    renderCam_ = camera_.camera();
    gameCamActive_ = false;
    if (scene_->simulating() && useGameCamera_)
        if (const auto cam = primaryCamera(*scene_, blend)) {
            renderCam_ = *cam;
            gameCamActive_ = true;
        }

    BeginTextureMode(viewport_);
    ClearBackground(Color{24, 24, 28, 255});
    BeginMode3D(renderCam_);
    drawCalls_ = renderer_->draw(*scene_, blend).drawCalls;
    if (!gameCamActive_) {
        DrawGrid(40, 1.0f);
        drawEditorHelpers();
    }
    EndMode3D();
    EndTextureMode();
}

void EditorLayer::drawEditorHelpers() {
    const auto& reg = scene_->registry();
    // Entities you can't otherwise see (spawners, cameras) get a small box; cameras a facing line.
    for (auto [e, t] : reg.view<const TransformComponent>(entt::exclude<MeshRenderer>).each()) {
        DrawCubeWiresV(t.position, kHelperSize, reg.all_of<CameraComponent>(e) ? SKYBLUE : GRAY);
        if (reg.all_of<CameraComponent>(e)) DrawLine3D(t.position, Vector3Add(t.position, forwardOf(t)), SKYBLUE);
    }
    // Selection: an oriented box that follows rotation and scale.
    if (const auto* t = reg.try_get<TransformComponent>(ctx_->selected); t && reg.all_of<MeshRenderer>(ctx_->selected)) {
        rlPushMatrix();
        rlMultMatrixf(MatrixToFloatV(t->matrix()).v);
        DrawCubeWires({0, 0, 0}, 1.02f, 1.02f, 1.02f, YELLOW);
        rlPopMatrix();
    }
}

// ---- viewport: picking + gizmo -----------------------------------------------------------------

void EditorLayer::pick(Vector2 local) {
    const Ray ray = GetScreenToWorldRayEx(local, renderCam_, viewportW_, viewportH_);
    const auto& reg = scene_->registry();
    float best = FLT_MAX;
    entt::entity hit = entt::null;
    auto consider = [&](RayCollision rc, entt::entity e) {
        if (rc.hit && rc.distance < best) {
            best = rc.distance;
            hit = e;
        }
    };

    for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>().each()) {
        const Model* m = scene_->assets().get(mr.model);
        if (!m) continue;
        const Matrix world = MatrixMultiply(m->transform, t.matrix());
        for (int i = 0; i < m->meshCount; ++i) consider(GetRayCollisionMesh(ray, m->meshes[i], world), e);
    }
    for (auto [e, t] : reg.view<const TransformComponent>(entt::exclude<MeshRenderer>).each()) {
        const Vector3 h = Vector3Scale(kHelperSize, 0.5f);
        consider(GetRayCollisionBox(ray, {Vector3Subtract(t.position, h), Vector3Add(t.position, h)}), e);
    }
    ctx_->selected = hit;
}

void EditorLayer::drawGizmo(Vector2 origin, Vector2 size) {
    auto& reg = scene_->registry();
    const entt::entity sel = ctx_->selected;
    auto* t = reg.try_get<TransformComponent>(sel);
    if (!t || gameCamActive_) return;

    ImGuizmo::SetOrthographic(false);
    ImGuizmo::SetDrawlist();
    ImGuizmo::SetRect(origin.x, origin.y, size.x, size.y);

    const float16 view = MatrixToFloatV(GetCameraMatrix(renderCam_));
    const float16 proj = MatrixToFloatV(MatrixPerspective(renderCam_.fovy * DEG2RAD, size.x / size.y, 0.01, 1000.0));
    float16 model = MatrixToFloatV(t->matrix());

    const auto op = static_cast<ImGuizmo::OPERATION>(gizmoOp_);
    const float step = op == ImGuizmo::ROTATE ? 15.0f : op == ImGuizmo::SCALE ? 0.1f : 0.5f;
    const float snap[3] = {step, step, step};
    const bool snapping = IsKeyDown(KEY_LEFT_CONTROL);

    if (ImGuizmo::Manipulate(view.v, proj.v, op, gizmoWorld_ ? ImGuizmo::WORLD : ImGuizmo::LOCAL, model.v, nullptr,
                             snapping ? snap : nullptr)) {
        MatrixDecompose(fromFloatV(model.v), &t->position, &t->rotation, &t->scale);
        if (reg.all_of<PhysicsBody>(sel)) scene_->invalidateBody(sel); // shape may have changed: rebuild
    }
}

void EditorLayer::drawViewport() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    if (ImGui::Begin("Viewport")) {
        const ImVec2 size = ImGui::GetContentRegionAvail();
        viewportW_ = static_cast<int>(size.x);
        viewportH_ = static_cast<int>(size.y);
        if (viewport_.id) {
            rlImGuiImageRenderTexture(&viewport_);
            const ImVec2 min = ImGui::GetItemRectMin();
            const bool imageHovered = ImGui::IsItemHovered();
            drawGizmo({min.x, min.y}, {size.x, size.y});

            const ImGuiIO& io = ImGui::GetIO();
            if (imageHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt && !ImGuizmo::IsOver() &&
                !ImGuizmo::IsUsing() && !gameCamActive_)
                pick({io.MousePos.x - min.x, io.MousePos.y - min.y});
        }
        viewportHovered_ = ImGui::IsWindowHovered();
        // While dragging the camera (or playing), keyboard goes to the viewport, and ImGui must not
        // treat WASD/QE as text navigation.
        if (viewportHovered_ || camera_.capturingMouse()) {
            app_->allowInputThroughUi();
            ImGui::SetNextFrameWantCaptureKeyboard(false);
        }
    } else {
        viewportHovered_ = false;
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

// ---- UI ----------------------------------------------------------------------------------------

void EditorLayer::drawToolbar() {
    if (!ImGui::BeginMainMenuBar()) return;
    const bool playing = scene_->simulating();
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Save", "Ctrl+S", false, !playing)) save();
        if (ImGui::MenuItem("Reload", nullptr, false, !playing)) {
            ctx_->selected = entt::null;
            if (!scene_io::load(*scene_, scenePath_)) TraceLog(LOG_WARNING, "EDITOR: no saved scene yet");
            scripts_->validate(*scene_);
        }
        if (ImGui::MenuItem("New Demo Scene", nullptr, false, !playing)) {
            ctx_->selected = entt::null;
            buildDemoScene();
            scripts_->validate(*scene_);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit")) app_->quit();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Game camera in Play", nullptr, &useGameCamera_);
        ImGui::MenuItem("Gizmo in world space", nullptr, &gizmoWorld_);
        ImGui::EndMenu();
    }

    ImGui::SameLine(ImGui::GetWindowWidth() * 0.5f - 40.0f);
    if (playing ? ImGui::Button("  Stop (F5)  ") : ImGui::Button("  Play (F5)  ")) playing ? stop() : play();
    if (const uint32_t errors = scripts_->errorCount()) {
        ImGui::SameLine();
        ImGui::TextColored({1.0f, 0.45f, 0.4f, 1}, "%u script error%s", errors, errors == 1 ? "" : "s");
    }
    ImGui::EndMainMenuBar();
}

void EditorLayer::drawStats() {
    if (ImGui::Begin("Stats")) {
        ImGui::Text("FPS: %d  (%.2f ms)", GetFPS(), static_cast<double>(GetFrameTime()) * 1000.0);
        ImGui::Text("Entities: %zu", scene_->registry().view<const Tag>().size());
        ImGui::Text("Bodies: %u", scene_->physics().bodyCount());
        ImGui::Text("Draw calls: %u", drawCalls_);
        ImGui::Text("Script instructions/step: %u", scripts_->instructionsLastStep());
        ImGui::Text("Fly speed: %.1f", static_cast<double>(camera_.flySpeed()));
        ImGui::TextDisabled("RMB look + WASD/QE fly, Shift fast\nAlt+LMB orbit, MMB pan, wheel zoom, F focus\n"
                            "LMB select, W/E/R move/rotate/scale, Ctrl snap");
    }
    ImGui::End();
}

void EditorLayer::onImGui() {
    ImGuizmo::BeginFrame();
    ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);
    drawToolbar();
    drawViewport();
    panels::hierarchy(*ctx_);
    panels::inspector(*ctx_);
    panels::console(*ctx_);
    drawStats();
}
