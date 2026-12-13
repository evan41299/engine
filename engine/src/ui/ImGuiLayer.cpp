#include "engine/ui/ImGuiLayer.hpp"

#include <imgui.h>
#include <rlImGui.h>

namespace eng {

ImGuiLayer::ImGuiLayer() {
    rlImGuiSetup(true);
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
}

ImGuiLayer::~ImGuiLayer() { rlImGuiShutdown(); }

void ImGuiLayer::begin() { rlImGuiBegin(); }
void ImGuiLayer::end() { rlImGuiEnd(); }

} // namespace eng
