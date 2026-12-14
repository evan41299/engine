#include "engine/ui/ImGuiLayer.hpp"

#include <cmath>

#include <imgui.h>
#include <raylib.h>
#include <rlImGui.h>

namespace eng {

namespace {

// Load the font explicitly. AddFontDefault() picks the pixel or the vector font from the text
// scale at startup, and ImGui asserts if that scale differs a frame later (it does once the
// editor applies a saved "Text size"). The vector font also stays sharp at any text size.
void loadFonts() {
    ImFontConfig cfg;
    cfg.SizePixels = std::ceil(13.0f * GetWindowScaleDPI().y);
    ImGui::GetIO().Fonts->AddFontDefaultVector(&cfg);
}

} // namespace

ImGuiLayer::ImGuiLayer() {
    rlImGuiSetLoadFontsCallback(loadFonts);
    rlImGuiSetup(true);
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
}

ImGuiLayer::~ImGuiLayer() { rlImGuiShutdown(); }

void ImGuiLayer::begin() { rlImGuiBegin(); }
void ImGuiLayer::end() { rlImGuiEnd(); }

} // namespace eng
