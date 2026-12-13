#pragma once
#include <cstdint>
#include <optional>

#include <raylib.h>

namespace eng {

class Scene;

struct RenderStats {
    uint32_t drawCalls = 0;
};

/// Draws every TransformComponent + MeshRenderer with a lit shader, interpolating physics bodies
/// between fixed steps. Call inside BeginMode3D so callers can add grids/gizmos.
/// Needs a GL context: create after the window.
/// The scene's primary CameraComponent as a raylib camera, interpolated like rendering.
/// Falls back to any camera if none is marked primary; nullopt if the scene has none.
[[nodiscard]] std::optional<Camera3D> primaryCamera(const Scene& scene, float alpha);

class SceneRenderer {
public:
    SceneRenderer();
    ~SceneRenderer();
    SceneRenderer(const SceneRenderer&) = delete;
    SceneRenderer& operator=(const SceneRenderer&) = delete;

    RenderStats draw(const Scene& scene, float alpha);
    void setLightDirection(Vector3 dir) noexcept;

private:
    Shader shader_{};
    int lightDirLoc_ = -1;
};

} // namespace eng
