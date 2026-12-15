// Minimal game using the engine directly: falling bodies, action-mapped input, no editor.
#include <memory>

#include <imgui.h>

#include <engine/core/Application.hpp>
#include <engine/core/Log.hpp>
#include <engine/render/SceneRenderer.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>

namespace {

using namespace eng;
class GameLayer final : public Layer {
public:
    void onAttach(Application& app) override {
        app_ = &app;
        scene_ = std::make_unique<Scene>(app.assets());
        renderer_ = std::make_unique<SceneRenderer>(app.materials());
        InputMap map; // a real game keeps these in project.json (Project::input)
        for (const char* control : {"space", "mouse1", "pad_a"}) map.bind("spawn", *parseControl(control));
        map.bind("reset", *parseControl("r"));
        app.input().setMap(std::move(map));
        reset();
    }

    void onDetach() override {
        scene_.reset();
        renderer_.reset();
    }

    // Gameplay reads input in the fixed step, from the step's InputFrame: whoever owns the tick calls beginStep().
    void onFixedUpdate(float dt) override {
        Input& input = app_->input();
        input.beginStep();
        if (input.pressed("spawn")) spawn({0, 12, 0});
        if (input.pressed("reset")) reset();
        scene_->fixedUpdate(dt);
    }

    void onUpdate(float) override { UpdateCamera(&camera_, CAMERA_ORBITAL); }

    void onRender(float alpha) override {
        renderer_->prepare(*scene_, alpha, camera_, static_cast<float>(GetScreenWidth()) / static_cast<float>(GetScreenHeight()));
        BeginMode3D(camera_);
        renderer_->draw(*scene_, camera_);
        EndMode3D();
    }

    void onImGui() override {
        ImGui::SetNextWindowPos({10, 10}, ImGuiCond_Always);
        ImGui::Begin("##hud", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration);
        ImGui::Text("FPS %d | bodies %u", GetFPS(), scene_->physics().bodyCount());
        ImGui::TextDisabled("Space/LMB spawn, R reset");
        ImGui::End();
    }

private:
    void reset() {
        scene_->setSimulating(false);
        scene_->clear();
        const entt::entity ground = scene_->create("Ground");
        auto& reg = scene_->registry();
        reg.get<TransformComponent>(ground).scale = {30, 1, 30};
        reg.emplace<MeshRenderer>(ground, app_->assets().model("builtin:cube"), Color{80, 85, 95, 255});
        reg.emplace<RigidBody>(ground, BodyType::Static);
        reg.emplace<Collider>(ground);
        for (int i = 0; i < 10; ++i) spawn({0, 1.0f + static_cast<float>(i) * 1.05f, 0});
        scene_->setSimulating(true);
    }

    void spawn(Vector3 at) {
        const entt::entity e = scene_->create("Box");
        auto& reg = scene_->registry();
        auto& t = reg.get<TransformComponent>(e);
        t.position = at;
        t.rotation = QuaternionFromEuler(0, static_cast<float>(GetRandomValue(0, 314)) / 100.0f, 0);
        reg.emplace<MeshRenderer>(e, app_->assets().model("builtin:cube"),
                                  ColorFromHSV(static_cast<float>(GetRandomValue(0, 360)), 0.6f, 0.95f));
        reg.emplace<RigidBody>(e);
        reg.emplace<Collider>(e);
    }

    Application* app_ = nullptr;
    std::unique_ptr<Scene> scene_;
    std::unique_ptr<SceneRenderer> renderer_;
    Camera3D camera_{{14, 9, 14}, {0, 2, 0}, {0, 1, 0}, 45.0f, CAMERA_PERSPECTIVE};
};

} // namespace

int main() {
    eng::log::init(eng::log::defaultFile("engine-sandbox"));
    eng::AppConfig cfg;
    cfg.title = "Sandbox";
    eng::Application app(cfg);
    app.push<GameLayer>();
    app.run();
}
