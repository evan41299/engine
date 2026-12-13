#include <engine/core/Application.hpp>

#include "EditorLayer.hpp"

int main() {
    eng::Application app({.title = "Engine Editor"});
    app.push<EditorLayer>();
    app.run();
}
