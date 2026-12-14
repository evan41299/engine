#pragma once
#include <cstdint>
#include <optional>
#include <vector>

#include <raylib.h>

#include "engine/render/Sky.hpp"

namespace eng {

class Scene;
class MaterialLibrary;
struct MeshRenderer;

struct RenderStats {
    uint32_t drawCalls = 0;
};

/// The scene's primary CameraComponent as a raylib camera, interpolated like rendering.
/// Falls back to any camera if none is marked primary; nullopt if the scene has none.
[[nodiscard]] std::optional<Camera3D> primaryCamera(const Scene& scene, float alpha);

/// Draws every TransformComponent + MeshRenderer with its material, interpolating physics
/// bodies between fixed steps. Call inside BeginMode3D so callers can add grids/gizmos.
class SceneRenderer {
public:
    explicit SceneRenderer(MaterialLibrary& materials) noexcept : materials_(materials), sky_(materials) {}

    /// `view` is the camera the frame is drawn from (for lighting and fog).
    RenderStats draw(const Scene& scene, float alpha, const Camera3D& view);
    [[nodiscard]] MaterialLibrary& materials() noexcept { return materials_; }

private:
    struct Draw {
        const MeshRenderer* renderer;
        const Model* model;
        Matrix transform;
    };
    MaterialLibrary& materials_;
    SkyRenderer sky_;
    std::vector<Draw> draws_; // reused every frame
};

} // namespace eng
