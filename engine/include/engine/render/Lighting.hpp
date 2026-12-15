#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace eng {

/// How the sun/moon light reaches surfaces. New techniques (GI, probes...) get a value here,
/// a case in SceneRenderer::prepare and their own settings struct below.
enum class Illumination : uint8_t { None, CascadedShadows };

inline constexpr std::array<std::string_view, 2> kIlluminationNames{"none", "cascadedShadows"};
inline constexpr std::array<const char*, 2> kIlluminationLabels{"None (unshadowed)", "Cascaded Shadow Maps"};

[[nodiscard]] constexpr std::string_view toString(Illumination m) noexcept { return kIlluminationNames[static_cast<size_t>(m)]; }
[[nodiscard]] constexpr std::optional<Illumination> illuminationFrom(std::string_view s) noexcept {
    for (size_t i = 0; i < kIlluminationNames.size(); ++i)
        if (kIlluminationNames[i] == s) return static_cast<Illumination>(i);
    return std::nullopt;
}

/// Cascaded shadow maps for the directional light. Biases are in shadow-map texels, so they
/// scale with each cascade's resolution instead of needing retuning per distance.
struct ShadowSettings {
    static constexpr int kMaxCascades = 4;
    int cascades = 3;           // 1..4 slices of the view, each with its own map
    int resolution = 2048;      // texels per cascade side
    float distance = 60.0f;     // meters from the camera that get shadows
    float splitLambda = 0.75f;  // 0 = even splits, 1 = logarithmic (more detail near the camera)
    float bias = 1.0f;          // depth bias, texels
    float normalBias = 1.5f;    // receiver offset along its normal, texels
    int softness = 1;           // PCF radius in texels: 0 = hard
    float strength = 1.0f;      // 0 = no darkening, 1 = full shadow
    float blend = 0.1f;         // fraction of each cascade cross-faded into the next (and out at the end)
};

struct LightingSettings {
    Illumination method = Illumination::CascadedShadows;
    ShadowSettings shadows;
};

} // namespace eng
