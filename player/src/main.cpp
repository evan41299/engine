// The shipped game: load a scene, simulate it, run its Swag scripts, render through its camera.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>

#include <imgui.h>

#include <engine/core/Application.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Platform.hpp>
#include <engine/game/Registry.hpp>
#include <engine/project/Project.hpp>
#include <engine/render/RenderPipeline.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/script/ScriptSystem.hpp>

namespace {

using namespace eng;

/// <data dir>/<game>/save.json: %APPDATA%, ~/Library/Application Support or ~/.local/share.
std::filesystem::path saveFile() { return platform::dataDir() / ENGINE_GAME_ID / "save.json"; }

class PlayerLayer final : public Layer {
public:
    PlayerLayer(std::filesystem::path scenePath, ProjectSettings settings) : scenePath_(std::move(scenePath)), settings_(settings) {}

    void onAttach(Application& app) override {
        app_ = &app;
        scene_ = std::make_unique<Scene>(app.assets());
        scripts_ = std::make_unique<ScriptSystem>(app.assets().root(), app.input(), app.audio());
        scripts_->setSavePath(saveFile()); // the player's saves live with the user, not the game files
        pipeline_ = std::make_unique<RenderPipeline>(app.materials());
        pipeline_->configure(settings_);
        app.setFixedDt(1.0f / static_cast<float>(settings_.physicsRate));
        scene_->setSubSteps(settings_.physicsSubSteps);
        if (settings_.fullscreen) ToggleFullscreen();
        loaded_ = scene_io::load(*scene_, scenePath_);
        if (!loaded_) return;
        scene_->setSimulating(true);
        run(game::Phase::Start, 0.0f);
        scripts_->start(*scene_);
    }

    void onDetach() override {
        if (loaded_) run(game::Phase::Stop, 0.0f);
        scripts_->stop();
        scene_.reset();
        scripts_.reset();
        pipeline_.reset();
    }

    void onFixedUpdate(float dt) override {
        if (!loaded_) return;
        scene_->fixedUpdate(dt);
        run(game::Phase::PhysicsStep, dt);
        scripts_->collectPhysicsEvents();
        const float scriptDt = 1.0f / static_cast<float>(settings_.scriptRate); // game ticks at their own rate
        scriptClock_ += dt;
        for (int i = 0; i < 8 && scriptClock_ >= scriptDt; ++i) {
            app_->input().beginStep(); // one InputFrame for this tick's C++ systems and scripts
            run(game::Phase::Tick, scriptDt);
            scripts_->fixedUpdate(scriptDt);
            scriptClock_ -= scriptDt;
        }
        scriptClock_ = std::min(scriptClock_, scriptDt);
    }

    void onUpdate(float dt) override {
        scripts_->pollHotReload(dt); // handy when run from the build folder against the source assets
        if (loaded_) run(game::Phase::Frame, dt);
        if (IsKeyPressed(KEY_F11)) ToggleFullscreen();
        app_->setTimeScale(scene_->timeScale()); // time.scale from scripts (the day/night cycle runs in the scene's fixed step)
    }

    void onRender(float alpha) override {
        if (!loaded_) {
            DrawText(TextFormat("No scene at %s", eng::utf8(scenePath_).c_str()), 20, 20, 20, RAYWHITE);
            DrawText("Open the project in the editor, save a scene and use File > Set as Startup Scene.", 20, 50, 20, GRAY);
            return;
        }
        static constexpr Camera3D kFallback{{0, 8, 14}, {0, 0, 0}, {0, 1, 0}, 60.0f, CAMERA_PERSPECTIVE};
        const Camera3D cam = primaryCamera(*scene_, alpha).value_or(kFallback);
        // The 3D view renders at the project's resolution, is post-processed and stretched to the
        // window; the HUD is drawn on top at window resolution so it stays sharp.
        const Texture2D& image = pipeline_->render(*scene_, alpha, cam, GetScreenWidth(), GetScreenHeight());
        DrawTexturePro(image, {0, 0, static_cast<float>(image.width), -static_cast<float>(image.height)},
                       {0, 0, static_cast<float>(GetScreenWidth()), static_cast<float>(GetScreenHeight())}, {0, 0}, 0.0f, WHITE);
        scripts_->setScreenSize(GetScreenWidth(), GetScreenHeight());
        drawHud(scripts_->hud());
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
    std::unique_ptr<RenderPipeline> pipeline_;
    void run(game::Phase phase, float dt) {
        game::Context ctx{*scene_, app_->input(), dt};
        game::run(phase, ctx);
    }

    ProjectSettings settings_;

    Application* app_ = nullptr;
    float scriptClock_ = 0.0f;
    bool loaded_ = false;
};

} // namespace

int main(int argc, char** argv) {
    eng::log::init(eng::log::defaultFile(ENGINE_GAME_ID));

    // A project folder on the command line, else project.json beside the executable (shipped),
    // else the project this player was configured for (development).
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path beside = GetApplicationDirectory();
    eng::AppConfig capture;
    const auto args = eng::takeCaptureArgs(argc, argv, capture); // --frames N --screenshot file.png
    const fs::path where = !args.empty()                                    ? fs::path(args.front())
                           : fs::exists(beside / eng::Project::kFileName, ec) ? beside
                                                                           : fs::path(ENGINE_PLAYER_PROJECT);
    std::string error;
    const auto project = eng::Project::load(where, &error);
    if (!project) {
        TraceLog(LOG_ERROR, "PLAYER: %s", error.c_str());
        return 1;
    }

    const eng::ProjectSettings& s = project->settings;
    eng::Application app({.title = project->name, .width = s.windowWidth, .height = s.windowHeight, .vsync = s.vsync,
                          .targetFps = s.maxFps, .msaa4x = s.antiAliasing == eng::AntiAliasing::Msaa4x, .fixedDt = 1.0f / static_cast<float>(s.physicsRate), .workerThreads = s.workerThreads,
                          .assetRoot = project->assets(), .exitAfterFrames = capture.exitAfterFrames, .screenshot = capture.screenshot});
    app.input().setMap(project->input);
    app.input().setPlayers(s.localPlayers);
    app.push<PlayerLayer>(project->startupScenePath(), s);
    app.run();
}
