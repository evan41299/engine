#include "engine/core/Application.hpp"

#include "engine/audio/AudioEngine.hpp"
#include "engine/physics/PhysicsWorld.hpp"
#include "engine/ui/ImGuiLayer.hpp"

namespace eng {

Application::Application(AppConfig cfg) : cfg_(std::move(cfg)) {
    unsigned flags = FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT;
    if (cfg_.vsync) flags |= FLAG_VSYNC_HINT;
    SetConfigFlags(flags);
    InitWindow(cfg_.width, cfg_.height, cfg_.title.c_str());
    audio_ = std::make_unique<AudioEngine>();
    physics_ = std::make_unique<PhysicsWorld>();
    imgui_ = std::make_unique<ImGuiLayer>();
}

Application::~Application() {
    // Reverse init order; window must outlive GPU/ImGui resources.
    for (auto it = layers_.rbegin(); it != layers_.rend(); ++it) (*it)->onDetach();
    layers_.clear();
    imgui_.reset();
    physics_.reset();
    audio_.reset();
    CloseWindow();
}

void Application::run() {
    float accumulator = 0.0f;
    while (!WindowShouldClose()) {
        const float dt = GetFrameTime();
        accumulator += std::min(dt, 0.25f); // avoid spiral of death after stalls

        while (accumulator >= cfg_.fixedDt) {
            physics_->step(cfg_.fixedDt);
            for (auto& l : layers_) l->onFixedUpdate(cfg_.fixedDt);
            accumulator -= cfg_.fixedDt;
        }
        for (auto& l : layers_) l->onUpdate(dt);

        BeginDrawing();
        ClearBackground(Color{30, 30, 34, 255});
        for (auto& l : layers_) l->onRender();
        imgui_->begin();
        for (auto& l : layers_) l->onImGui();
        imgui_->end();
        EndDrawing();
    }
}

} // namespace eng
