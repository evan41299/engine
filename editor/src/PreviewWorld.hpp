#pragma once
// A little world of its own for an asset editor's preview (the Fracture Editor, the Particle System editor): a scene
// with a floor, drawn by the real renderer with the project's settings, and an orbit camera driven by the mouse over
// the picture (drag: orbit, wheel: zoom). The owner ticks the scene as its asset needs (physics, particles).
#include <memory>

#include <entt/entity/entity.hpp>
#include <imgui.h>
#include <raylib.h>

struct EditorContext;

namespace eng {
class Scene;
class RenderPipeline;
} // namespace eng

namespace editor {

class PreviewWorld {
public:
    explicit PreviewWorld(EditorContext& ctx);
    ~PreviewWorld();
    PreviewWorld(const PreviewWorld&) = delete;
    PreviewWorld& operator=(const PreviewWorld&) = delete;

    [[nodiscard]] eng::Scene& scene() noexcept { return *scene_; }
    [[nodiscard]] entt::entity floor() const noexcept { return floor_; }

    /// What draw() showed: where, through which camera, and the mouse over it.
    struct View {
        ImVec2 at{};
        Camera3D camera{};
        int width = 0, height = 0;
        bool hovered = false;
        bool clicked = false; ///< released without dragging
        Ray ray{};            ///< through the mouse
        /// A world point's place on the window (for drawing over the picture).
        [[nodiscard]] ImVec2 onScreen(Vector3 p) const;
    };
    /// Renders it `size` big as an ImGui item and orbits / zooms the camera from the mouse over it.
    View draw(ImVec2 size);
    /// Points the camera at `focus` from far enough to see `radius` around it.
    void frame(Vector3 focus, float radius);

    float yaw = 0.7f, pitch = 0.35f, distance = 3.0f, fovy = 50.0f;
    Vector3 focus{};

private:
    std::unique_ptr<eng::Scene> scene_;
    std::unique_ptr<eng::RenderPipeline> pipeline_;
    entt::entity floor_ = entt::null;
};

} // namespace editor
