#pragma once
#include <concepts>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "engine/core/Jobs.hpp"
#include "engine/assets/AssetManager.hpp"
#include "engine/audio/AudioEngine.hpp"
#include "engine/core/Events.hpp"
#include "engine/core/Input.hpp"
#include "engine/core/Layer.hpp"
#include "engine/core/Watchdog.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/ui/ImGuiLayer.hpp"

namespace eng {

/// The folder holding project.json next to the executable (a shipped game), else the engine
/// repo's Demo project (development).
[[nodiscard]] std::filesystem::path defaultProjectDir();
/// defaultProjectDir()/assets.
[[nodiscard]] std::filesystem::path defaultAssetRoot();

struct AppConfig {
    std::string title = "Engine";
    int width = 1600;
    int height = 900;
    bool vsync = false;
    int targetFps = 0; // 0 = uncapped
    bool msaa4x = false;
    float fixedDt = 1.0f / 60.0f;
    int workerThreads = -1; // job threads: -1 = Jobs::autoWorkers(), 0 = everything on the main thread
    std::filesystem::path assetRoot = defaultAssetRoot();
    int exitAfterFrames = 0;          // > 0: quit after this many frames (smoke tests, captures)
    std::filesystem::path screenshot; // with exitAfterFrames: save the last frame (UI included) here
    bool safeMode = false;            // --safe / ENGINE_SAFE=1: GI, contact shadows and GPU timers off, small shadow map
    bool gpuSync = false;             // --gpu-sync / ENGINE_GPU_SYNC=1: wait for the GPU after every pass (finding GPU hangs)
    std::filesystem::path shaderCache; // compiled programs kept here (gfx::setProgramCache); empty: <assets>/../.engine/cache/shaders
};

/// Takes `--frames N`, `--screenshot file.png` and `--safe` out of the command line into `cfg` (a
/// screenshot alone means 120 frames in; ENGINE_SAFE=1 in the environment means --safe too).
/// Returns the other arguments.
std::vector<std::string> takeCaptureArgs(int argc, char** argv, AppConfig& cfg);

/// RAII window: opened first, closed last.
class Window {
public:
    explicit Window(const AppConfig& cfg);
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
};

class Application {
public:
    explicit Application(AppConfig cfg = {});
    /// Started with --safe: callers configure rendering through safeSettings().
    [[nodiscard]] bool safeMode() const noexcept { return cfg_.safeMode; }
    ~Application();
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    /// Deferred: the layer is attached at the start of the next frame, so pushing
    /// from inside a layer callback is safe.
    template <std::derived_from<Layer> T, class... Args>
    T& push(Args&&... args) {
        auto& layer = *pending_.emplace_back(std::make_unique<T>(std::forward<Args>(args)...));
        return static_cast<T&>(layer);
    }

    void run();
    void quit() noexcept { quit_ = true; }
    /// Change the fixed (physics) step at runtime, e.g. from project settings.
    void setFixedDt(float seconds) noexcept { cfg_.fixedDt = seconds; }
    /// Slow motion (< 1) or fast forward (> 1): fixed steps happen less or more often in real time,
    /// each one the same size, so physics and scripts stay exactly as they'd be at normal speed.
    void setTimeScale(float scale) noexcept { timeScale_ = scale; }
    [[nodiscard]] float fixedDt() const noexcept { return cfg_.fixedDt; }

    /// Let input reach gameplay this frame even while ImGui wants it (e.g. editor viewport hovered).
    void allowInputThroughUi() noexcept { passthrough_ = true; }

    [[nodiscard]] AssetManager& assets() noexcept { return assets_; }
    [[nodiscard]] MaterialLibrary& materials() noexcept { return materials_; }
    [[nodiscard]] AudioEngine& audio() noexcept { return audio_; }
    [[nodiscard]] Input& input() noexcept { return input_; }
    [[nodiscard]] EventBus& events() noexcept { return events_; }
    /// Worker threads (physics steps on them; parallel_for for engine loops).
    [[nodiscard]] Jobs& jobs() noexcept { return jobs_; }
    /// -1 = auto. Restarts the workers if the count changes (between frames, never inside a job).
    void setWorkerThreads(int workers);
    [[nodiscard]] const AppConfig& config() const noexcept { return cfg_; }
    /// With no input (mouse, keys, pads) and nothing active in the UI, rebuild it this many times a
    /// second instead of every frame, drawing the last one in between (live images in it stay live).
    /// 0: every frame.
    void setUiIdleRate(float hz) noexcept { uiIdleRate_ = hz; }

private:
    void flushPending();
    void pollEvents();

    // Declaration order = init order; destruction runs in reverse, so layers die first
    // and the window last. A throwing subsystem still closes the window.
    AppConfig cfg_;
    Watchdog watchdog_; // first up, last down: a frozen start or shutdown is logged too
    Jobs jobs_; // before everything that may step physics on it; stopped after the layers are gone
    Window window_;
    ImGuiLayer imgui_;
    AssetManager assets_;
    MaterialLibrary materials_;
    AudioEngine audio_;
    Input input_;
    EventBus events_;
    std::vector<std::unique_ptr<Layer>> layers_;
    std::vector<std::unique_ptr<Layer>> pending_;
    bool quit_ = false;
    int frames_ = 0;
    float timeScale_ = 1.0f;
    bool passthrough_ = false;
    float uiIdleRate_ = 0.0f;
    double uiBuiltAt_ = -1.0;
    [[nodiscard]] bool uiIdle() const; // nothing to react to: the last UI will do
};

} // namespace eng
