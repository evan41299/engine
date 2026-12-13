#include "EditorLayer.hpp"

#include <imgui.h>
#include <rlImGui.h>

#include <engine/core/Application.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/SceneSerializer.hpp>

#include "panels/Panels.hpp"

using namespace eng;

void EditorLayer::onAttach(Application& app) {
    app_ = &app;
    scene_ = std::make_unique<Scene>(app.assets());
    renderer_ = std::make_unique<SceneRenderer>();
    scenePath_ = app.assets().root() / "scenes" / "main.scene.json";
    if (!scene_io::load(*scene_, scenePath_)) buildDefaultScene();
}

void EditorLayer::onDetach() {
    if (viewport_.id) UnloadRenderTexture(viewport_);
    scene_.reset(); // before the renderer/assets go away
    renderer_.reset();
}

void EditorLayer::buildDefaultScene() {
    auto& reg = scene_->registry();
    auto& assets = app_->assets();
    const auto cube = assets.model("builtin:cube");
    const auto sphere = assets.model("builtin:sphere");

    const entt::entity ground = scene_->create("Ground");
    reg.get<TransformComponent>(ground).scale = {20, 1, 20};
    reg.emplace<MeshRenderer>(ground, cube, Color{90, 95, 105, 255});
    reg.emplace<RigidBody>(ground, BodyType::Static);
    reg.emplace<Collider>(ground);

    for (int i = 0; i < 8; ++i) {
        const bool isSphere = i % 3 == 2;
        const entt::entity e = scene_->create(isSphere ? "Sphere" : "Box");
        auto& t = reg.get<TransformComponent>(e);
        t.position = {static_cast<float>(i % 3) * 0.6f - 0.6f, 2.0f + static_cast<float>(i) * 1.2f, 0.0f};
        t.rotation = QuaternionFromEuler(0.3f * static_cast<float>(i), 0.5f, 0.0f);
        reg.emplace<MeshRenderer>(e, isSphere ? sphere : cube, ColorFromHSV(static_cast<float>(i) * 45.0f, 0.6f, 0.95f));
        reg.emplace<RigidBody>(e);
        reg.emplace<Collider>(e, isSphere ? ColliderShape::Sphere : ColliderShape::Box);
    }
}

void EditorLayer::play() {
    snapshot_ = scene_io::toJson(*scene_);
    scene_->setSimulating(true);
}

void EditorLayer::stop() {
    scene_->setSimulating(false);
    scene_io::fromJson(*scene_, snapshot_); // entity ids change: drop selection
    selected_ = entt::null;
}

void EditorLayer::save() {
    if (scene_->simulating()) return; // never save mid-simulation state
    if (scene_io::save(*scene_, scenePath_)) TraceLog(LOG_INFO, "EDITOR: saved %s", scenePath_.c_str());
}

void EditorLayer::onFixedUpdate(float dt) { scene_->fixedUpdate(dt); }

void EditorLayer::onUpdate(float dt) {
    camera_.update(viewportHovered_, dt);
    if (IsKeyDown(KEY_LEFT_CONTROL) && IsKeyPressed(KEY_S)) save();
    if (viewportHovered_ && !camera_.capturingMouse() && IsKeyPressed(KEY_F)) {
        if (const auto* t = scene_->registry().try_get<TransformComponent>(selected_))
            camera_.focus(t->position, Vector3Length(t->scale) * 0.5f);
    }
}

void EditorLayer::onRender(float alpha) {
    if (viewportW_ <= 0 || viewportH_ <= 0) return;
    if (viewport_.texture.width != viewportW_ || viewport_.texture.height != viewportH_) {
        if (viewport_.id) UnloadRenderTexture(viewport_);
        viewport_ = LoadRenderTexture(viewportW_, viewportH_);
    }

    BeginTextureMode(viewport_);
    ClearBackground(Color{24, 24, 28, 255});
    BeginMode3D(camera_.camera());
    // Outside simulation there's no previous pose to blend from: draw the edited state.
    drawCalls_ = renderer_->draw(*scene_, scene_->simulating() ? alpha : 1.0f).drawCalls;
    DrawGrid(40, 1.0f);
    if (const auto* t = scene_->registry().try_get<TransformComponent>(selected_))
        DrawCubeWiresV(t->position, Vector3Scale(t->scale, 1.02f), YELLOW);
    EndMode3D();
    EndTextureMode();
}

void EditorLayer::drawToolbar() {
    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Save", "Ctrl+S", false, !scene_->simulating())) save();
            if (ImGui::MenuItem("Reload", nullptr, false, !scene_->simulating())) {
                selected_ = entt::null;
                if (!scene_io::load(*scene_, scenePath_)) TraceLog(LOG_WARNING, "EDITOR: no saved scene yet");
            }
            if (ImGui::MenuItem("Quit")) app_->quit();
            ImGui::EndMenu();
        }
        ImGui::SameLine(ImGui::GetWindowWidth() * 0.5f - 30.0f);
        if (scene_->simulating() ? ImGui::Button("  Stop  ") : ImGui::Button("  Play  "))
            scene_->simulating() ? stop() : play();
        ImGui::EndMainMenuBar();
    }
}

void EditorLayer::drawViewport() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    if (ImGui::Begin("Viewport")) {
        const ImVec2 size = ImGui::GetContentRegionAvail();
        viewportW_ = static_cast<int>(size.x);
        viewportH_ = static_cast<int>(size.y);
        if (viewport_.id) rlImGuiImageRenderTexture(&viewport_);
        viewportHovered_ = ImGui::IsWindowHovered();
        // While dragging the camera, keyboard goes to the viewport even if the cursor leaves it,
        // and ImGui must not treat WASD/QE as text navigation.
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

void EditorLayer::drawStats() {
    if (ImGui::Begin("Stats")) {
        ImGui::Text("FPS: %d  (%.2f ms)", GetFPS(), static_cast<double>(GetFrameTime()) * 1000.0);
        ImGui::Text("Entities: %zu", scene_->registry().view<const Tag>().size());
        ImGui::Text("Bodies: %u", scene_->physics().bodyCount());
        ImGui::Text("Draw calls: %u", drawCalls_);
        ImGui::Text("Fly speed: %.1f", static_cast<double>(camera_.flySpeed()));
        ImGui::TextDisabled("RMB look + WASD/QE fly, Shift fast\nAlt+LMB orbit, MMB pan, wheel zoom, F focus");
    }
    ImGui::End();
}

void EditorLayer::onImGui() {
    ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);
    drawToolbar();
    drawViewport();
    panels::hierarchy(*scene_, selected_);
    panels::inspector(*scene_, selected_);
    drawStats();
}
