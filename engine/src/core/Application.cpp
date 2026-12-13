#include "engine/core/Application.hpp"

#include <imgui.h>

namespace eng {

std::filesystem::path defaultAssetRoot() {
    std::error_code ec;
    const std::filesystem::path beside = std::filesystem::path(GetApplicationDirectory()) / "assets";
    return std::filesystem::is_directory(beside, ec) ? beside : std::filesystem::path(ENGINE_ASSET_DIR);
}

Window::Window(const AppConfig& cfg) {
    unsigned flags = FLAG_WINDOW_RESIZABLE;
    if (cfg.vsync) flags |= FLAG_VSYNC_HINT;
    if (cfg.msaa4x) flags |= FLAG_MSAA_4X_HINT;
    SetConfigFlags(flags);
    InitWindow(cfg.width, cfg.height, cfg.title.c_str());
    SetTargetFPS(cfg.targetFps);
    SetExitKey(KEY_NULL); // Esc is for gameplay/UI, not quitting
}

Window::~Window() { CloseWindow(); }

Application::Application(AppConfig cfg)
    : cfg_(std::move(cfg)), window_(cfg_), assets_(cfg_.assetRoot) {}

Application::~Application() {
    for (auto it = layers_.rbegin(); it != layers_.rend(); ++it) (*it)->onDetach();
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
    passthrough_ = false; // layers re-request it each frame
}

void Application::run() {
    constexpr float kMaxFrame = 0.25f; // avoid spiral of death after stalls
    float accumulator = 0.0f;

    while (!quit_ && !WindowShouldClose()) {
        flushPending();
        pollEvents();

        const float dt = GetFrameTime();
        accumulator += std::min(dt, kMaxFrame);
        while (accumulator >= cfg_.fixedDt) {
            for (auto& l : layers_) l->onFixedUpdate(cfg_.fixedDt);
            accumulator -= cfg_.fixedDt;
        }
        const float alpha = accumulator / cfg_.fixedDt;

        for (auto& l : layers_) l->onUpdate(dt);

        BeginDrawing();
        ClearBackground(Color{30, 30, 34, 255});
        for (auto& l : layers_) l->onRender(alpha);
        for (auto& l : layers_) l->onBeforeImGui();
        imgui_.begin();
        for (auto& l : layers_) l->onImGui();
        imgui_.end();
        EndDrawing();
    }
}

} // namespace eng
