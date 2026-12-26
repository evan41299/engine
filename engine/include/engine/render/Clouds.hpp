#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

#include <raylib.h>

#include "engine/game/Fields.hpp"
#include "engine/render/Environment.hpp"
#include "engine/render/GIFrame.hpp"
#include "engine/scene/WorldSettings.hpp"

namespace eng {

class MaterialLibrary;
class Scene;

/// A cloud you place: with a Spline on the same entity, a bank of cloud along it (a front, a ring round a
/// mountain, a storm wall; the spline points' width scales it); without one, a single cloud where the entity is.
/// Anywhere and at any height (a fog bank in a valley, a cloud to fly through). Needs World Settings > Clouds on.
struct CloudBank {
    static constexpr const char* kName = "CloudBank";
    float width = 160.0f;    // m: across the bank
    float height = 70.0f;    // m: from its base to its top
    float density = 1.0f;    // how opaque inside
    float fill = 0.7f;       // 0 broken puffs .. 1 a solid mass
    float detail = 0.55f;    // 0 smooth .. 1 ragged, wispy edges
    float flatBase = 0.6f;   // 0 round .. 1 flat bottoms
    float puffSize = 0.0f;   // m: the size of its billows (0: from the width)
    float anvil = 0.0f;      // 0 .. 1: the top spreads out flat (a cumulonimbus: Create > Storm Cloud)
    float rain = 0.0f;       // 0 .. 1: how hard it rains under it (World Settings > Weather on)
    void fields(Fields& f) {
        f("width", width, {.min = 5.0f, .max = 2000.0f, .tip = "Metres across the bank (scaled by the spline points' width)"});
        f("height", height, {.min = 2.0f, .max = 1000.0f, .tip = "Metres from its base to its top"});
        f("density", density, {.min = 0.0f, .max = 4.0f, .tip = "How opaque it is inside"});
        f("fill", fill, {.min = 0.0f, .max = 1.0f, .tip = "0: broken puffs, 1: a solid mass"});
        f("detail", detail, {.min = 0.0f, .max = 1.0f, .tip = "0: smooth, 1: ragged, wispy edges"});
        f("flatBase", flatBase, {.min = 0.0f, .max = 1.0f, .tip = "0: round, 1: flat bottoms (cumulus)"});
        f("puffSize", puffSize, {.min = 0.0f, .max = 5000.0f, .tip = "Metres: the size of its billows (0: from the width)"});
        f("anvil", anvil, {.min = 0.0f, .max = 1.0f, .tip = "0: rounded top, 1: the top spreads out flat like a thunderstorm's anvil"});
        f("rain", rain, {.min = 0.0f, .max = 1.0f, .tip = "How hard it rains under it, with rain shafts below (needs World Settings > Weather on)"});
    }
};


/// Volumetric clouds for one view (content/shaders/clouds.fs): ray marched at half resolution with a jittered
/// start, blended with last frame's result reprojected, then composited over the scene by its transmittance.
///
///     renderer.setCloudShadow(clouds.shadow(scene, env, camera, time)); // before the scene
///     clouds.render(scene, env, camera, aspect, sceneTarget, hdr, time); // after it, before post
class CloudRenderer {
public:
    explicit CloudRenderer(MaterialLibrary& materials) noexcept : materials_(materials) {}
    ~CloudRenderer();
    CloudRenderer(const CloudRenderer&) = delete;
    CloudRenderer& operator=(const CloudRenderer&) = delete;

    /// Draws the clouds into `target` (its colour; its depth texture limits the rays). Binds its own targets:
    /// call outside any render target. `hdr`: the target holds linear HDR for a post chain.
    void render(const Scene& scene, const Environment& env, const Camera3D& camera, float aspect, RenderTexture2D& target, bool hdr, float time);
    /// The shadow map for this frame (World Settings > Clouds > Shadows), or an inactive frame. Outside any render target.
    [[nodiscard]] CloudShadowFrame shadow(const Scene& scene, const Environment& env, const Camera3D& camera, float time);
    void release();
    /// The clouds from the last render() (half resolution; a = transmittance, < 0 behind geometry): 0 when they drew nothing.
    [[nodiscard]] unsigned result() const noexcept { return result_; }
    /// The cloud banks gathered this frame (segments, banks), for stats and tests.
    [[nodiscard]] std::pair<int, int> bankCounts() const noexcept { return {segCount_, bankCount_}; }

private:
    bool ready();
    void gather(const Scene& scene);                       // CloudBank entities -> the segment arrays
    void setCommon(const Shader& s, const CloudSettings& c, float time) const; // the cloud uniforms both passes read
    MaterialLibrary& materials_;
    Shader march_{}, composite_{}, shadowPass_{};
    bool tried_ = false;
    RenderTexture2D shadowMap_{};
    // CloudBank segments (include/clouds.glsl's arrays), gathered once per frame
    static constexpr int kMaxBanks = 16, kMaxSegments = 64;
    std::array<Vector4, kMaxBanks> boxMin_{}, boxMax_{}, bankLook_{};
    std::array<Vector4, kMaxBanks> bankForm_{}; // flat base, anvil, rain, -
    std::array<Vector4, kMaxSegments> segA_{}, segB_{};
    std::array<Vector2, kMaxSegments> segHeight_{};
    Vector3 banksMin_{}, banksMax_{};
    int bankCount_ = 0, segCount_ = 0;
    bool raining_ = false;   // a bank rains
    float worldRain_ = 0.0f; // World Settings > Weather rain, 0 when off (set by shadow())
    uint64_t gatheredFrame_ = ~0ull;
    unsigned result_ = 0; // last render()'s clouds (half res; a = transmittance)
    std::array<RenderTexture2D, 2> history_{}; // ping-pong: this frame's result, last frame's
    int current_ = 0;
    bool historyValid_ = false;
    Matrix prevViewProj_{};
    uint32_t frame_ = 0;
};

/// The tiling noise the clouds are made of, generated once (RGBA8): `shape` 64^3 (perlin-worley, worley at three
/// frequencies), `detail` 32^3 (worley at three frequencies). Pure CPU, for tests too.
struct CloudNoise {
    int shapeSize = 64, detailSize = 32;
    std::vector<uint8_t> shape, detail;
};
[[nodiscard]] const CloudNoise& cloudNoise();

/// 0 .. 1: how much of the sun the volumetric cloud layers shut out overall, from their coverage, density and
/// thickness (0 with clouds off). Where the cloud shadow map doesn't reach (a low sun's rays land far off it) and in the
/// sky's own glow, this stands in for them: an overcast sky has no sunset coming through.
[[nodiscard]] float cloudOvercast(const CloudSettings& clouds) noexcept;
/// The share of the sun that gets through an overcast (0..1), the sun `sunY` (its direction's height) up: the lower it
/// is, the more cloud its light crosses.
[[nodiscard]] float sunThroughOvercast(float overcast, float sunY) noexcept;
/// The sky's painted Cloud Cover (when the volumetric clouds are off) as an overcast: none until it's half covered.
[[nodiscard]] inline float paintedOvercast(float cloudCover) noexcept {
    const float t = std::clamp((cloudCover - 0.5f) / 0.45f, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t) * 0.97f;
}

} // namespace eng
