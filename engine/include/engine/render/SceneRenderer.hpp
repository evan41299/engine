#pragma once
#include <cstdint>
#include <optional>
#include <vector>

#include <raylib.h>

#include "engine/render/Environment.hpp"
#include "engine/render/GlobalIllumination.hpp"
#include "engine/render/Lighting.hpp"
#include "engine/render/PointLights.hpp"
#include "engine/render/Shadows.hpp"
#include "engine/render/Sky.hpp"

namespace eng {

class Scene;
class MaterialLibrary;
struct MeshRenderer;

struct RenderStats {
    uint32_t drawCalls = 0;
    uint32_t shadowDrawCalls = 0;
};

/// The scene's primary CameraComponent as a raylib camera, interpolated like rendering.
/// Falls back to any camera if none is marked primary; nullopt if the scene has none.
[[nodiscard]] std::optional<Camera3D> primaryCamera(const Scene& scene, float alpha);

/// Draws every TransformComponent + MeshRenderer with its material, interpolating physics
/// bodies between fixed steps. A frame is two calls:
///
///   renderer.prepare(scene, alpha, cam, aspect); // outside any render target: lighting passes
///   BeginTextureMode(...); BeginMode3D(cam);
///   renderer.draw(scene, cam);                    // sky + meshes; add grids/gizmos after
class SceneRenderer {
public:
    explicit SceneRenderer(MaterialLibrary& materials) : materials_(materials), sky_(materials), gi_(materials), emitters_(materials) {}
    ~SceneRenderer();
    SceneRenderer(const SceneRenderer&) = delete;
    SceneRenderer& operator=(const SceneRenderer&) = delete;

    /// The project's illumination method and its settings.
    void setLighting(const LightingSettings& lighting);
    [[nodiscard]] const LightingSettings& lighting() const noexcept { return lighting_; }

    /// Collects what to draw and runs the illumination method's passes (shadow maps...). Binds
    /// its own framebuffers, so call it before BeginTextureMode. `aspect` = target width / height.
    void prepare(const Scene& scene, float alpha, const Camera3D& view, float aspect);
    /// Draws what prepare collected from `view` (the same camera). Call inside BeginMode3D.
    RenderStats draw(const Scene& scene, const Camera3D& view);

    /// Draw depth first so the lit shader runs once per pixel (see depth.vs).
    void setDepthPrepass(bool on) noexcept { prepass_ = on; }
    /// Write linear HDR (for a post chain to tonemap) instead of display colors.
    void setHdrOutput(bool hdr) noexcept { hdr_ = hdr; }
    /// This frame's lighting (after the sky), valid after prepare.
    [[nodiscard]] const Environment& environment() const noexcept { return env_; }
    [[nodiscard]] MaterialLibrary& materials() noexcept { return materials_; }
    [[nodiscard]] const ShadowRenderer& shadows() const noexcept { return shadows_; }
    [[nodiscard]] const GlobalIllumination& gi() const noexcept { return gi_; }

private:
    struct Draw {
        const MeshRenderer* renderer;
        const Model* model;
        Matrix transform;
    };
    void depthPrepass();
    MaterialLibrary& materials_;
    SkyRenderer sky_;
    ShadowRenderer shadows_;
    GlobalIllumination gi_;
    EmitterLights emitters_;
    std::vector<PointLight> pointLights_; // this view's, at most kMaxPointLights
    LightingSettings lighting_;
    Environment env_;
    std::optional<SkyState> skyState_;
    bool shadowed_ = false, hdr_ = false, prepass_ = true;
    Shader depthShader_{};
    Material depthMaterial_{};
    bool depthTried_ = false;
    std::vector<Draw> draws_;                      // reused every frame
    std::vector<ShadowRenderer::Caster> casters_;  // ditto
};

} // namespace eng
