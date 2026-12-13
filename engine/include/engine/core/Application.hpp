#pragma once
#include <concepts>
#include <memory>
#include <string>
#include <vector>

#include "engine/core/Layer.hpp"

namespace eng {

class AudioEngine;
class PhysicsWorld;
class ImGuiLayer;

struct AppConfig {
    std::string title = "Engine";
    int width = 1600;
    int height = 900;
    bool vsync = true;
    float fixedDt = 1.0f / 60.0f;
};

class Application {
public:
    explicit Application(AppConfig cfg = {});
    ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    template <std::derived_from<Layer> T, class... Args>
    T& push(Args&&... args) {
        auto& layer = *layers_.emplace_back(std::make_unique<T>(std::forward<Args>(args)...));
        layer.onAttach(*this);
        return static_cast<T&>(layer);
    }

    void run();

    [[nodiscard]] AudioEngine& audio() noexcept { return *audio_; }
    [[nodiscard]] PhysicsWorld& physics() noexcept { return *physics_; }
    [[nodiscard]] const AppConfig& config() const noexcept { return cfg_; }

private:
    AppConfig cfg_;
    std::unique_ptr<AudioEngine> audio_;
    std::unique_ptr<PhysicsWorld> physics_;
    std::unique_ptr<ImGuiLayer> imgui_;
    std::vector<std::unique_ptr<Layer>> layers_;
};

} // namespace eng
