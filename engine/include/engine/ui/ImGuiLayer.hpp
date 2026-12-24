#pragma once

#include <memory>

namespace eng {

// RAII around rlImGui (raylib backend for Dear ImGui), docking enabled. rlImGui handles input, the
// mouse cursor and ImGui's textures; the drawing is ours: each draw list's vertices and indices go to
// the GPU once, then one indexed draw per command (rlImGui sends every vertex through rlgl's immediate
// mode and flushes after every command: most of the UI's CPU time). ENGINE_IMGUI_RLGL=1: rlImGui's.
class ImGuiLayer {
public:
    ImGuiLayer();
    ~ImGuiLayer();
    ImGuiLayer(const ImGuiLayer&) = delete;
    ImGuiLayer& operator=(const ImGuiLayer&) = delete;

    void begin();
    void end();
    /// The last frame's UI again (no rebuild): between begin()/end() pairs, while idle.
    void redraw();
    /// Something in it is being used (a drag, typing, a popup): it can't idle.
    [[nodiscard]] bool busy() const;

private:
    struct Renderer;
    std::unique_ptr<Renderer> renderer_; // null: rlImGui draws
};

} // namespace eng
