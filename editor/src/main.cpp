#include <engine/core/Application.hpp>
#include <engine/core/Log.hpp>

#include "EditorLayer.hpp"

int main() {
    eng::log::init(eng::log::defaultFile("engine-editor"));
    eng::Application app({.title = "Engine Editor"});
    app.push<EditorLayer>();
    app.run();
}
