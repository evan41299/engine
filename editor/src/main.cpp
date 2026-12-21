#include <optional>

#include <engine/core/Application.hpp>
#include <engine/core/Log.hpp>
#include <engine/plugin/Plugins.hpp>

#include "EditorLayer.hpp"

// editor [project] [--safe] [--frames N --screenshot file.png]
// --safe (or ENGINE_SAFE=1): GI, contact shadows and GPU timers off, for a GPU or driver that struggles.
// project = a project folder or its project.json; default: the last one opened.
int main(int argc, char** argv) {
    eng::log::init(eng::log::defaultFile("engine-editor"));
    eng::AppConfig cfg;
    cfg.title = "Engine Editor";
    const auto args = eng::takeCaptureArgs(argc, argv, cfg);
    eng::Application app(cfg);
    app.push<EditorLayer>(!args.empty() ? std::optional<std::filesystem::path>(args.front()) : std::nullopt);
    app.run();
    eng::plugins::manager().shutdown();
}
