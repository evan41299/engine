// The shipped game: load a scene, simulate it, run its Swag scripts, render through its camera.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <utility>

#include <imgui.h>

#include <engine/core/Application.hpp>
#include <engine/core/Console.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Platform.hpp>
#include <engine/game/GameSession.hpp>
#include <engine/game/Registry.hpp>
#include <engine/plugin/Plugins.hpp>
#include <engine/project/Project.hpp>
#include <engine/render/GameView.hpp>
#include <engine/render/RenderPipeline.hpp>
#include <engine/render/ShaderWarmup.hpp>
#include <engine/gfx/Gfx.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/script/ScriptSystem.hpp>
#include <engine/ui/ConsoleWindow.hpp>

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
        session_ = std::make_unique<GameSession>(*scene_, *scripts_, app.input());
        view_ = std::make_unique<GameView>(app.materials());
        view_->configure(app.safeMode() ? safeSettings(settings_) : settings_);
        app.setFixedDt(1.0f / static_cast<float>(settings_.physicsRate));
        scene_->setSubSteps(settings_.physicsSubSteps);
        if (settings_.fullscreen) ToggleFullscreen();
        loaded_ = scene_io::load(*scene_, scenePath_);
        if (!loaded_) return;
        view_->configure(playSettings(app.safeMode() ? safeSettings(settings_) : settings_, *scene_)); // the level's own player setup
        warmStart_ = GetTime();
        warm_.gather(*scene_); // the loading screen compiles what it will draw with; then it starts (onUpdate)
        registerConsole();
    }

    /// The level runs once its shaders are ready.
    void begin() {
        started_ = true;
        scene_->setSimulating(true);
        session_->start(settings_);
        TraceLog(LOG_INFO, "PLAYER: %zu shader variants ready in %.2f s (%zu compiled; %u programs from the cache, %u new)", warm_.total(),
                 GetTime() - warmStart_, warm_.compiled(), gfx::programCacheStats().hits, gfx::programCacheStats().misses);
    }

    void registerConsole() {
        Console& c = console();
        c.add({"restart", "", "Start the level again", [this](Console::Args) { restartAsked_ = true; }});
        c.add({"quit", "", "Close the game", [this](Console::Args) { app_->quit(); }});
        c.add({"timescale", "<scale>", "Game speed: 0.5 half, 2 double", [this](Console::Args a) {
                   if (!a.empty()) scene_->setTimeScale(static_cast<float>(std::atof(a[0].c_str())));
                   console().print("timescale = " + std::to_string(scene_->timeScale()));
               }});
        c.var("stat.fps", showFps_, "Frames per second in the corner");
        c.setFallback([this](std::string_view line) { // a line of Swag: world.spawn("Crate"), print(world.playerCount)
            const CommandOutcome out = scripts_->runCommand(*scene_, std::string(line), {});
            for (const ScriptMessage& m : out.messages) m.kind == ScriptMessage::Kind::Error ? console().error(m.text) : console().print(m.text);
            return true;
        });
    }

    void onDetach() override {
        session_->stop();
        session_.reset();
        scene_.reset();
        scripts_.reset();
        view_.reset();
    }

    void onFixedUpdate(float dt) override {
        if (loaded_ && !starting()) session_->fixedUpdate(dt);
    }
    /// Behind the loading screen: shaders compiling, then the level's first frame drawn unseen.
    [[nodiscard]] bool starting() const noexcept { return !started_; }

    void onUpdate(float dt) override {
        if (loaded_ && starting()) { // the loading screen: a frame drawn every ~30 ms of compiling
            if (warm_.done() && warmFramed_) begin();
            else (void)warm_.step(app_->materials(), 0.03);
            return;
        }
        if (std::exchange(restartAsked_, false) && loaded_) { // the console's restart: the level as it was saved
            session_->stop();
            scene_->setSimulating(false);
            loaded_ = scene_io::load(*scene_, scenePath_);
            if (loaded_) scene_->setSimulating(true), session_->start(settings_);
        }
        scripts_->pollHotReload(dt); // handy when run from the build folder against the source assets
        session_->frame(dt);
        if (IsKeyPressed(KEY_F11)) ToggleFullscreen();
#if ENG_DEV_TOOLS
        // Dev builds: Shift+F2 shows the debug overlay (debug drawing, "Debug only" meshes, collision),
        // like the editor's. Release builds (ENGINE_DEV_TOOLS=OFF) have no overlay at all.
        if ((IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT)) && IsKeyPressed(KEY_F2)) {
            debugOverlay_ = !debugOverlay_;
            ViewOptions v;
            v.collision = v.debugDrawing = v.debugMeshes = debugOverlay_;
            view_->setView(v);
        }
#endif
        app_->setTimeScale(scene_->timeScale()); // time.scale from scripts (the day/night cycle runs in the scene's fixed step)
    }

    void onRender(float alpha) override {
        if (!loaded_) {
            DrawText(TextFormat("No scene at %s", eng::utf8(scenePath_).c_str()), 20, 20, 20, RAYWHITE);
            DrawText("Open the project in the editor, save a scene and use File > Set as Startup Scene.", 20, 50, 20, GRAY);
            return;
        }
        if (starting()) {
            if (warm_.done()) { // one frame of the level drawn unseen: the renderer's own shaders (shadows, post, weather) compile now too
                (void)view_->render(*scene_, alpha, GetScreenWidth(), GetScreenHeight(), GameView::PlayingMask{app_->input().playingMask()}, {});
                warmFramed_ = true;
            }
            return drawLoadingScreen(warm_.progress(), "Loading", TextFormat("Preparing shaders  %zu / %zu", static_cast<size_t>(warm_.progress() * static_cast<float>(warm_.total())), warm_.total()));
        }
        // Every player's view (one, or a split screen), each rendered at the project's resolution and
        // post-processed, with the HUDs drawn on top at window resolution so they stay sharp.
        const int w = GetScreenWidth(), h = GetScreenHeight();
        const Texture2D& image = view_->render(*scene_, alpha, w, h, GameView::PlayingMask{app_->input().playingMask()},
                                               [this](std::optional<PlayerId> only, int, int) { drawHud(scripts_->hud(), only); });
        DrawTexturePro(image, {0, 0, static_cast<float>(image.width), -static_cast<float>(image.height)},
                       {0, 0, static_cast<float>(w), static_cast<float>(h)}, {0, 0}, 0.0f, WHITE);
        session_->viewsDrawn(*view_, w, h, &app_->audio());
    }

    void onImGui() override {
#if ENG_DEV_TOOLS
        console_.draw(); // ` (keys go to it while it's open, not the game); release builds have none
#endif
        if (showFps_) {
            ImGui::SetNextWindowPos({8, 8});
            ImGui::SetNextWindowBgAlpha(0.5f);
            ImGui::Begin("##fps", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings);
            ImGui::Text("%d fps", GetFPS());
            ImGui::End();
        }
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
    bool debugOverlay_ = false; // Shift+F2 (dev builds)
    ConsoleWindow console_;
    bool showFps_ = false, restartAsked_ = false;
    std::filesystem::path scenePath_;
    ProjectSettings settings_;
    std::unique_ptr<Scene> scene_;
    std::unique_ptr<ScriptSystem> scripts_;
    std::unique_ptr<GameSession> session_;
    std::unique_ptr<GameView> view_;
    Application* app_ = nullptr;
    bool loaded_ = false;
    ShaderWarmup warm_;
    double warmStart_ = 0.0;
    bool warmFramed_ = false, started_ = false;
};

} // namespace

int main(int argc, char** argv) {
    eng::log::init(eng::log::defaultFile(ENGINE_GAME_ID));

    // A project folder on the command line, else project.json beside the executable (shipped),
    // else (development builds only) the project this player was configured for.
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path beside = GetApplicationDirectory();
    eng::AppConfig capture;
    const auto args = eng::takeCaptureArgs(argc, argv, capture); // --frames N --screenshot file.png
#ifdef ENGINE_PLAYER_PROJECT
    const fs::path fallback = ENGINE_PLAYER_PROJECT;
#else
    const fs::path fallback = beside; // a release build runs only as a packaged game
#endif
    const fs::path where = !args.empty()                                    ? fs::path(args.front())
                           : fs::exists(beside / eng::Project::kFileName, ec) ? beside
                                                                           : fallback;
    std::string error;
    const auto project = eng::Project::load(where, &error);
    if (!project) {
        TraceLog(LOG_ERROR, "PLAYER: %s", error.c_str());
        return 1;
    }

    const eng::ProjectSettings& s = project->settings;
    eng::Application app({.title = project->name, .width = s.windowWidth, .height = s.windowHeight, .vsync = s.vsync,
                          .targetFps = s.maxFps, .msaa4x = s.antiAliasing == eng::AntiAliasing::Msaa4x, .fixedDt = 1.0f / static_cast<float>(s.physicsRate), .workerThreads = s.workerThreads,
                          .assetRoot = project->assets(), .exitAfterFrames = capture.exitAfterFrames, .screenshot = capture.screenshot,
                          .safeMode = capture.safeMode, .shaderCache = eng::platform::dataDir() / ENGINE_GAME_ID / "shaders"});
    app.input().setMap(project->input);
    app.input().setPlayers(s.localPlayers);
    eng::plugins::manager().load(project->root, project->plugins); // before the level loads: its plugins' settings go to them
    app.push<PlayerLayer>(project->startupScenePath(), s);
    app.run();
    eng::plugins::manager().shutdown();
}
