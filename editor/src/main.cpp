#include <optional>

#include <engine/core/Application.hpp>
#include <engine/core/Log.hpp>

#include "EditorLayer.hpp"

// editor [project]   project = a project folder or its project.json; default: the last one opened.
int main(int argc, char** argv) {
    eng::log::init(eng::log::defaultFile("engine-editor"));
    eng::Application app({.title = "Engine Editor"});
    app.push<EditorLayer>(argc > 1 ? std::optional<std::filesystem::path>(argv[1]) : std::nullopt);
    app.run();
}
