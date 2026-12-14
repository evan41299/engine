// The shipped game: load a scene, simulate it, run its Swag scripts, render through its camera.
#include <filesystem>
#include <memory>

#include <imgui.h>

#include <engine/core/Application.hpp>
#include <engine/core/Log.hpp>
#include <engine/render/SceneRenderer.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/script/ScriptSystem.hpp>

namespace {

using namespace eng;

class PlayerLayer final : public Layer {
public:
    explicit PlayerLayer(std::filesystem::path scenePath) : scenePath_(std::move(scenePath)) {}

    void onAttach(Application& app) override {
        scene_ = std::make_unique<Scene>(app.assets());
        scripts_ = std::make_unique<ScriptSystem>(app.assets().root(), app.input(), app.audio());
        renderer_ = std::make_unique<SceneRenderer>();
        loaded_ = scene_io::load(*scene_, scenePath_);
        if (!loaded_) return;
        scene_->setSimulating(true);
        scripts_->start(*scene_);
    }

    void onDetach() override {
        scripts_->stop();
        scene_.reset();
        scripts_.reset();
        renderer_.reset();
    }

    void onFixedUpdate(float dt) override {
        scene_->fixedUpdate(dt);
        scripts_->fixedUpdate(dt);
    }

    void onUpdate(float dt) override {
        scripts_->pollHotReload(dt); // handy when run from the build folder against the source assets
        if (IsKeyPressed(KEY_F11)) ToggleFullscreen();
    }

    void onRender(float alpha) override {
        if (!loaded_) {
            DrawText(TextFormat("No scene at %s", scenePath_.c_str()), 20, 20, 20, RAYWHITE);
            DrawText("Save one in the editor (Ctrl+S), or pass a scene file as the first argument.", 20, 50, 20, GRAY);
            return;
        }
        static constexpr Camera3D kFallback{{0, 8, 14}, {0, 0, 0}, {0, 1, 0}, 60.0f, CAMERA_PERSPECTIVE};
        BeginMode3D(primaryCamera(*scene_, alpha).value_or(kFallback));
        renderer_->draw(*scene_, alpha);
        EndMode3D();
    }

    void onImGui() override {
        // Script errors stay visible in the game itself, not just in a terminal.
        if (scripts_->errorCount() == 0) return;
        ImGui::SetNextWindowPos({10, 10}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({620, 160}, ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Script errors")) {
            for (const ScriptMessage& m : scripts_->messages())
                if (m.kind == ScriptMessage::Kind::Error)
                    ImGui::TextColored({1, 0.45f, 0.4f, 1}, "%s:%d  %s", m.file.c_str(), m.line, m.text.c_str());
        }
        ImGui::End();
    }

private:
    std::filesystem::path scenePath_;
    std::unique_ptr<Scene> scene_;
    std::unique_ptr<ScriptSystem> scripts_;
    std::unique_ptr<SceneRenderer> renderer_;
    bool loaded_ = false;
};

} // namespace

int main(int argc, char** argv) {
    eng::log::init(eng::log::defaultFile(ENGINE_GAME_NAME));
    eng::Application app({.title = ENGINE_GAME_NAME});
    const auto scene = argc > 1 ? std::filesystem::path(argv[1]) : app.assets().root() / "scenes" / "main.scene.json";
    app.push<PlayerLayer>(scene);
    app.run();
}
