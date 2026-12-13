#include "EditorLayer.hpp"

#include <imgui.h>
#include <raylib.h>

void EditorLayer::onImGui() {
    ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);

    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("View")) {
            ImGui::MenuItem("Stats", nullptr, &showStats_);
            ImGui::MenuItem("ImGui Demo", nullptr, &showDemo_);
            ImGui::EndMenu();
        }
        ImGui::EndMainMenuBar();
    }

    if (showStats_ && ImGui::Begin("Stats", &showStats_)) {
        ImGui::Text("FPS: %d", GetFPS());
        ImGui::Text("Frame: %.3f ms", static_cast<double>(GetFrameTime()) * 1000.0);
    }
    if (showStats_) ImGui::End();

    if (showDemo_) ImGui::ShowDemoWindow(&showDemo_);
}
