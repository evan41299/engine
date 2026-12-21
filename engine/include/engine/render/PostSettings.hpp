#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "engine/render/MaterialParams.hpp"

namespace eng {

/// The resolution the 3D view renders at, and how it's stretched to the window / viewport.
/// Post effects run at this resolution too, so a low one is both the retro look and the fast path.
struct Resolution {
    float scale = 1.0f;     // fraction of the output size (when height == 0)
    int height = 0;         // fixed pixel height, e.g. 240 (width follows the aspect); 0 = use scale
    bool pixelated = false; // nearest-neighbour upscale (crisp pixels) instead of smooth

    [[nodiscard]] std::array<int, 2> size(int outW, int outH) const noexcept {
        outW = std::max(outW, 1), outH = std::max(outH, 1);
        if (height > 0) {
            const int h = std::min(height, outH * 2);
            return {std::max(1, static_cast<int>(std::lround(static_cast<double>(outW) * h / outH))), h};
        }
        return {std::max(1, static_cast<int>(static_cast<float>(outW) * scale)), std::max(1, static_cast<int>(static_cast<float>(outH) * scale))};
    }
};

/// Edge smoothing. MSAA is the window's multisampling: it smooths what's drawn straight to the
/// window (UI), not the 3D view, which renders to its own target. New methods (FXAA, ...) go here.
enum class AntiAliasing : uint8_t { Off, Msaa4x };
inline constexpr std::array<std::string_view, 2> kAntiAliasingNames{"off", "msaa4x"};
inline constexpr std::array<const char*, 2> kAntiAliasingLabels{"Off", "MSAA 4x (window / UI only)"};

/// One effect in the chain: a .post.glsl file and overrides of its parameters (uniforms).
struct PostEffect {
    std::string shader;
    bool enabled = true;
    std::unordered_map<std::string, material::ParamValue> params;
    friend bool operator==(const PostEffect&, const PostEffect&) = default;

    [[nodiscard]] static PostEffect of(std::string_view shader) {
        PostEffect e;
        e.shader = shader;
        return e;
    }
};

/// Glow around bright pixels (HDR only). Dual-filter blur on a half-resolution mip chain.
struct BloomSettings {
    float intensity = 0.0f; // 0 = off (no passes run)
    float threshold = 1.0f; // linear brightness where glow starts
    float knee = 0.5f;      // softness of the threshold
    int levels = 4;         // mip levels: more = wider glow
    friend bool operator==(const BloomSettings&, const BloomSettings&) = default;
};

/// Screen-space reflections (HDR, before bloom): rays marched through the depth prepass from smooth
/// surfaces (the prepass keeps each material's roughness and metal), hits taking the lit image's
/// color there. What's off screen or hidden behind things can't reflect: it fades to the material's
/// own reflection (sky / planar).
struct ScreenReflectionSettings {
    bool enabled = false;
    float intensity = 1.0f;
    float maxRoughness = 0.5f; // rougher surfaces don't reflect (their blur isn't traced)
    float maxDistance = 40.0f; // metres a ray travels
    float thickness = 0.5f;    // metres: how deep a surface counts (rays further behind it pass)
    int steps = 32;            // per ray, plus a few to refine the hit
    bool halfResolution = true;
    friend bool operator==(const ScreenReflectionSettings&, const ScreenReflectionSettings&) = default;
};

/// Light shafts (god rays) from the sun: the bright sky around it streaked toward the viewer past
/// what blocks it, from the depth prepass. Half resolution, two radial blur passes.
struct LightShaftSettings {
    bool enabled = false;
    float intensity = 0.6f;
    float length = 0.85f;     // how far toward the sun each pixel gathers (fraction of the way)
    float threshold = 0.4f;   // sky brightness (linear) below which nothing streaks
    float decay = 0.97f;      // per sample: shorter, softer rays below 1
    float skyDistance = 500.0f; // metres: anything farther counts as sky
    friend bool operator==(const LightShaftSettings&, const LightShaftSettings&) = default;
};

/// Scene (HDR) -> reflections, light shafts -> depth of field (the camera's) -> bloom -> tonemap (to
/// display colors) -> effects, in order -> screen.
struct PostSettings {
    static constexpr std::string_view kTonemap = "engine:post/Tonemap.post.glsl";

    bool enabled = true; // off: materials tonemap themselves, no extra passes (cheapest)
    bool hdr = true;     // 16-bit float scene target (needed for bloom); off = 8-bit
    PostEffect tonemap = PostEffect::of(kTonemap);
    BloomSettings bloom;
    ScreenReflectionSettings reflections;
    LightShaftSettings lightShafts;
    std::vector<PostEffect> effects; // after tonemapping, in display (sRGB) colors
    friend bool operator==(const PostSettings&, const PostSettings&) = default;
};

} // namespace eng
