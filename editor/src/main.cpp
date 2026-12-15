#include <optional>

#include <engine/core/Application.hpp>
#include <engine/core/Log.hpp>

#include "EditorLayer.hpp"

// editor [project] [--frames N --screenshot file.png]
// project = a project folder or its project.json; default: the last one opened.
int main(int argc, char** argv) {
    eng::log::init(eng::log::defaultFile("engine-editor"));
    eng::AppConfig cfg;
    cfg.title = "Engine Editor";
    const auto args = eng::takeCaptureArgs(argc, argv, cfg);
    eng::Application app(cfg);
    app.push<EditorLayer>(!args.empty() ? std::optional<std::filesystem::path>(args.front()) : std::nullopt);
    app.run();
}
