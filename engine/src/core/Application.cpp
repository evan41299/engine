#include "engine/core/Application.hpp"
#include "engine/core/Platform.hpp"

#include <cstdlib>
#include <imgui.h>
#include <rlgl.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/core/Profiler.hpp"
#include "engine/project/Project.hpp"
#include "engine/render/GlobalIllumination.hpp"
#include "engine/render/GpuTimers.hpp"

namespace eng {

std::filesystem::path defaultProjectDir() {
    std::error_code ec;
    const std::filesystem::path beside = GetApplicationDirectory();
    return std::filesystem::exists(beside / Project::kFileName, ec) ? beside : std::filesystem::path(ENGINE_DEFAULT_PROJECT);
}

std::filesystem::path defaultAssetRoot() { return defaultProjectDir() / "assets"; }

std::vector<std::string> takeCaptureArgs(int argc, char** argv, AppConfig& cfg) {
    std::vector<std::string> rest;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        if (a == "--frames" && i + 1 < argc) cfg.exitAfterFrames = std::max(1, std::atoi(argv[++i]));
        else if (a == "--screenshot" && i + 1 < argc) cfg.screenshot = argv[++i];
        else if (a == "--safe") cfg.safeMode = true;
        else if (a == "--gpu-sync") cfg.gpuSync = true;
        else rest.emplace_back(a);
    }
    if (!cfg.screenshot.empty() && cfg.exitAfterFrames == 0) cfg.exitAfterFrames = 120;
    if (const char* safe = std::getenv("ENGINE_SAFE"); safe && *safe && *safe != '0') cfg.safeMode = true; // NOLINT(concurrency-mt-unsafe)
    if (const char* sync = std::getenv("ENGINE_GPU_SYNC"); sync && *sync && *sync != '0') cfg.gpuSync = true; // NOLINT(concurrency-mt-unsafe)
    return rest;
}

Window::Window(const AppConfig& cfg) {
    unsigned flags = FLAG_WINDOW_RESIZABLE;
    if (cfg.vsync) flags |= FLAG_VSYNC_HINT;
    if (cfg.msaa4x) flags |= FLAG_MSAA_4X_HINT;
    SetConfigFlags(flags);
    InitWindow(cfg.width, cfg.height, cfg.title.c_str());
    SetTargetFPS(cfg.targetFps);
    SetExitKey(KEY_NULL); // Esc is for gameplay/UI, not quitting
    // Controller layouts newer than GLFW's own list: without one a pad is "connected" but sends nothing.
    if (char* db = LoadFileText((engineContentDir() / "input" / "gamecontrollerdb.txt").string().c_str())) {
        const int n = SetGamepadMappings(db);
        TraceLog(n > 0 ? LOG_INFO : LOG_WARNING, "INPUT: controller layouts %s", n > 0 ? "loaded (content/input/gamecontrollerdb.txt)" : "not applied (this platform has no GLFW)");
        UnloadFileText(db);
    }
}

Window::~Window() { CloseWindow(); }

Application::Application(AppConfig cfg)
    : cfg_(std::move(cfg)), window_(cfg_), assets_(cfg_.assetRoot), materials_(assets_) {
    if (cfg_.safeMode) TraceLog(LOG_WARNING, "SAFE MODE: GI, contact shadows, reflections, depth prepass, post processing and GPU timers off, 1024 shadow map (--safe)");
    else Profiler::get().setGpuBackend(glGpuTimers()); // GPU zones where the GL has timestamp queries
    if (cfg_.gpuSync) {
        Profiler::get().setGpuSync(glFinishAll);
        TraceLog(LOG_WARNING, "GPU SYNC: waiting for the GPU after every pass (slow): a GPU hang shows in the pass that caused it (--gpu-sync)");
    }
    setWorkerThreads(cfg_.workerThreads);
    PhysicsWorld::setDefaultJobs(&jobs_);
    GlobalIllumination::setDefaultJobs(&jobs_); // GI probe updates run on the same workers
    Jobs::setShared(&jobs_);                    // and anything else that wants them (plugins)
}

void Application::setWorkerThreads(int workers) {
    const uint32_t n = workers < 0 ? Jobs::autoWorkers() : static_cast<uint32_t>(workers);
    if (jobs_.running() == (n > 0) && jobs_.workers() == n) return;
    jobs_.start(n);
    TraceLog(LOG_INFO, "JOBS: %u worker thread%s", n, n == 1 ? "" : "s");
}

Application::~Application() {
    for (auto it = layers_.rbegin(); it != layers_.rend(); ++it) (*it)->onDetach();
    layers_.clear(); // their scenes' physics worlds step on jobs_
    PhysicsWorld::setDefaultJobs(nullptr);
    GlobalIllumination::setDefaultJobs(nullptr);
    Jobs::setShared(nullptr);
}

void Application::flushPending() {
    while (!pending_.empty()) { // onAttach may push more layers
        auto batch = std::move(pending_);
        pending_.clear();
        for (auto& layer : batch) layer->onAttach(*this);
        std::ranges::move(batch, std::back_inserter(layers_));
    }
}

void Application::pollEvents() {
    if (IsWindowResized()) events_.enqueue(WindowResized{GetScreenWidth(), GetScreenHeight()});
    if (IsFileDropped()) {
        const FilePathList files = LoadDroppedFiles();
        for (unsigned i = 0; i < files.count; ++i) events_.enqueue(FileDropped{files.paths[i]});
        UnloadDroppedFiles(files);
    }
    events_.update();

    // ImGui's capture flags come from last frame; standard one-frame latency.
    const ImGuiIO& io = ImGui::GetIO();
    input_.setBlocked(!passthrough_ && (io.WantCaptureKeyboard || io.WantCaptureMouse));
    input_.update();
    passthrough_ = false; // layers re-request it each frame
}

void Application::run() {
    constexpr float kMaxFrame = 0.25f; // avoid spiral of death after stalls
    float accumulator = 0.0f;

    Profiler& profiler = Profiler::get();
    while (!quit_ && !WindowShouldClose()) {
        profiler.beginFrame();
        flushPending();
        {
            ENG_PROFILE("Events & Input");
            pollEvents();
        }
        {
            ENG_PROFILE("Hot Reload");
            materials_.poll(); // throttled
        }

        const float dt = GetFrameTime();
        accumulator += std::min(dt, kMaxFrame) * timeScale_;
        int steps = 0;
        {
            ENG_PROFILE("Fixed Update");
            while (accumulator >= cfg_.fixedDt) {
                for (auto& l : layers_) l->onFixedUpdate(cfg_.fixedDt);
                accumulator -= cfg_.fixedDt;
                ++steps;
            }
        }
        ENG_PROFILE_COUNT("Fixed steps", steps);
        const float alpha = accumulator / cfg_.fixedDt;
        {
            ENG_PROFILE("Update");
            for (auto& l : layers_) l->onUpdate(dt);
        }

        {
            ENG_PROFILE_GPU("Render");
            BeginDrawing();
            ClearBackground(Color{30, 30, 34, 255});
            for (auto& l : layers_) l->onRender(alpha);
            {
                ENG_PROFILE_GPU("UI");
                for (auto& l : layers_) l->onBeforeImGui();
                {
                    ENG_PROFILE("UI Build"); // the panels' code: ImGui's widgets, text layout
                    imgui_.begin();
                    for (auto& l : layers_) l->onImGui();
                }
                ENG_PROFILE_GPU("UI Draw"); // its vertices to the GPU (on the CPU: often a wait for the GPU to catch up)
                imgui_.end();
            }
        }
        if (cfg_.exitAfterFrames > 0 && ++frames_ >= cfg_.exitAfterFrames) {
            if (!cfg_.screenshot.empty()) {
                rlDrawRenderBatchActive();
                Image shot = LoadImageFromScreen();
                if (!ExportImage(shot, cfg_.screenshot.string().c_str())) TraceLog(LOG_ERROR, "APP: couldn't write %s", eng::utf8(cfg_.screenshot).c_str());
                UnloadImage(shot);
            }
            quit_ = true;
        }
        {
            ENG_PROFILE("Present & Wait"); // buffer swap, vsync and the FPS cap: idle, not work
            EndDrawing();
        }
        profiler.endFrame();
    }
}

} // namespace eng
