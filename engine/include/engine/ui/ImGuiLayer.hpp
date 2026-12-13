#pragma once

namespace eng {

// RAII around rlImGui (raylib backend for Dear ImGui), docking enabled.
class ImGuiLayer {
public:
    ImGuiLayer();
    ~ImGuiLayer();
    ImGuiLayer(const ImGuiLayer&) = delete;
    ImGuiLayer& operator=(const ImGuiLayer&) = delete;

    void begin();
    void end();
};

} // namespace eng
