#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include <raylib.h>

#include "engine/render/Environment.hpp"
#include "engine/scene/WorldSettings.hpp"

namespace eng {

class MaterialLibrary;

/// Volumetric clouds for one view (content/shaders/clouds.fs): ray marched at half resolution with a jittered
/// start, blended with last frame's result reprojected, then composited over the scene by its transmittance.
///
///     clouds.render(settings, env, camera, aspect, sceneTarget, hdr, time); // after the scene, before post
class CloudRenderer {
public:
    explicit CloudRenderer(MaterialLibrary& materials) noexcept : materials_(materials) {}
    ~CloudRenderer();
    CloudRenderer(const CloudRenderer&) = delete;
    CloudRenderer& operator=(const CloudRenderer&) = delete;

    /// Draws the clouds into `target` (its colour; its depth texture limits the rays). Binds its own targets:
    /// call outside any render target. `hdr`: the target holds linear HDR for a post chain.
    void render(const CloudSettings& settings, const Environment& env, const Camera3D& camera, float aspect, RenderTexture2D& target,
                bool hdr, float time);
    /// The weather map (r coverage, g type, b density) and the world rectangle it covers (CloudShape entities); 0: none.
    void setWeatherMap(unsigned texture, Vector4 worldRect) noexcept { weather_ = texture, weatherRect_ = worldRect; }
    void release();

private:
    bool ready();
    MaterialLibrary& materials_;
    Shader march_{}, composite_{};
    bool tried_ = false;
    std::array<int, 24> locs_{};
    std::array<int, 4> compositeLocs_{};
    std::array<RenderTexture2D, 2> history_{}; // ping-pong: this frame's result, last frame's
    int current_ = 0;
    bool historyValid_ = false;
    Matrix prevViewProj_{};
    uint32_t frame_ = 0;
    unsigned weather_ = 0;
    Vector4 weatherRect_{};
};

/// The tiling noise the clouds are made of, generated once (RGBA8): `shape` 64^3 (perlin-worley, worley at three
/// frequencies), `detail` 32^3 (worley at three frequencies). Pure CPU, for tests too.
struct CloudNoise {
    int shapeSize = 64, detailSize = 32;
    std::vector<uint8_t> shape, detail;
};
[[nodiscard]] const CloudNoise& cloudNoise();

} // namespace eng
