// The shipped game: load a scene, simulate it, run its Swag scripts, render through its camera.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>

#include <imgui.h>

#include <engine/core/Application.hpp>
#include <engine/core/Log.hpp>
#include <engine/project/Project.hpp>
#include <engine/render/SceneRenderer.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/script/ScriptSystem.hpp>

namespace {

using namespace eng;

/// ~/.local/share/<game>/save.json (XDG_DATA_HOME respected).
std::filesystem::path saveFile() {
    std::filesystem::path base;
    if (const char* x = std::getenv("XDG_DATA_HOME"); x && *x) base = x;
    else if (const char* h = std::getenv("HOME"); h && *h) base = std::filesystem::path(h) / ".local" / "share";
    else base = std::filesystem::temp_directory_path();
    return base / ENGINE_GAME_ID / "save.json";
}

class PlayerLayer final : public Layer {
public:
    PlayerLayer(std::filesystem::path scenePath, ProjectSettings settings) : scenePath_(std::move(scenePath)), settings_(settings) {}

    void onAttach(Application& app) override {
        app_ = &app;
        scene_ = std::make_unique<Scene>(app.assets());
        scripts_ = std::make_unique<ScriptSystem>(app.assets().root(), app.input(), app.audio());
        scripts_->setSavePath(saveFile()); // the player's saves live with the user, not the game files
        renderer_ = std::make_unique<SceneRenderer>(app.materials());
        renderer_->setLighting(settings_.lighting);
        app.setFixedDt(1.0f / static_cast<float>(settings_.physicsRate));
        scene_->setSubSteps(settings_.physicsSubSteps);
        if (settings_.fullscreen) ToggleFullscreen();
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
        if (target_.id) UnloadRenderTexture(target_);
    }

    void onFixedUpdate(float dt) override {
        scene_->fixedUpdate(dt);
        scripts_->collectPhysicsEvents();
        const float scriptDt = 1.0f / static_cast<float>(settings_.scriptRate); // scripts at their own rate
        scriptClock_ += dt;
        for (int i = 0; i < 8 && scriptClock_ >= scriptDt; ++i) {
            scripts_->fixedUpdate(scriptDt);
            scriptClock_ -= scriptDt;
        }
        scriptClock_ = std::min(scriptClock_, scriptDt);
    }

    void onUpdate(float dt) override {
        scripts_->pollHotReload(dt); // handy when run from the build folder against the source assets
        if (IsKeyPressed(KEY_F11)) ToggleFullscreen();
        app_->setTimeScale(scene_->timeScale()); // time.scale from scripts
        if (scene_->world().sky.timeRunning) scene_->advanceSky(dt); // day/night cycle
    }

    void onRender(float alpha) override {
        if (!loaded_) {
            DrawText(TextFormat("No scene at %s", scenePath_.c_str()), 20, 20, 20, RAYWHITE);
            DrawText("Open the project in the editor, save a scene and use File > Set as Startup Scene.", 20, 50, 20, GRAY);
            return;
        }
        static constexpr Camera3D kFallback{{0, 8, 14}, {0, 0, 0}, {0, 1, 0}, 60.0f, CAMERA_PERSPECTIVE};
        const Camera3D cam = primaryCamera(*scene_, alpha).value_or(kFallback);
        // Below 1x render scale, the 3D view renders smaller and is stretched up; the HUD stays sharp.
        const float scale = settings_.renderScale;
        const bool scaled = std::abs(scale - 1.0f) > 0.01f;
        const int rw = std::max(1, static_cast<int>(GetScreenWidth() * scale)), rh = std::max(1, static_cast<int>(GetScreenHeight() * scale));
        if (scaled && (target_.texture.width != rw || target_.texture.height != rh)) {
            if (target_.id) UnloadRenderTexture(target_);
            target_ = LoadRenderTexture(rw, rh);
            SetTextureFilter(target_.texture, TEXTURE_FILTER_BILINEAR);
        }
        renderer_->prepare(*scene_, alpha, cam, static_cast<float>(rw) / static_cast<float>(rh));
        if (scaled) BeginTextureMode(target_);
        ClearBackground(scene_->world().background);
        BeginMode3D(cam);
        renderer_->draw(*scene_, cam);
        EndMode3D();
        if (scaled) {
            EndTextureMode();
            DrawTexturePro(target_.texture, {0, 0, static_cast<float>(rw), -static_cast<float>(rh)},
                           {0, 0, static_cast<float>(GetScreenWidth()), static_cast<float>(GetScreenHeight())}, {0, 0}, 0.0f, WHITE);
        }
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
    std::unique_ptr<SceneRenderer> renderer_;
    ProjectSettings settings_;
    Application* app_ = nullptr;
    RenderTexture2D target_{};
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
    const fs::path where = argc > 1                                         ? fs::path(argv[1])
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
                          .targetFps = s.maxFps, .msaa4x = s.msaa, .fixedDt = 1.0f / static_cast<float>(s.physicsRate),
                          .assetRoot = project->assets()});
    app.push<PlayerLayer>(project->startupScenePath(), s);
    app.run();
}
