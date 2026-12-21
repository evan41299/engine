#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

#include "engine/scene/Components.hpp"

/// The physical camera's maths (CameraComponent): sensor + focal length -> field of view, and the
/// thin-lens circle of confusion the depth of field post pass blurs by.
namespace eng::lens {

struct SensorPreset {
    const char* name;
    float width, height; // mm
};
inline constexpr std::array<SensorPreset, 8> kSensorPresets{{{"Full Frame (35mm)", 36.0f, 24.0f},
                                                             {"Super 35", 24.89f, 18.66f},
                                                             {"APS-C", 23.6f, 15.6f},
                                                             {"Micro Four Thirds", 17.3f, 13.0f},
                                                             {"Super 16", 12.52f, 7.41f},
                                                             {"IMAX 70mm", 70.41f, 52.63f},
                                                             {"Medium Format", 43.8f, 32.9f},
                                                             {"Phone", 9.8f, 7.3f}}};

/// The sensor height the view sees (mm): the sensor fills the view, cropping its long side when
/// the view's aspect (width / height; 0 = unknown) differs from the sensor's.
[[nodiscard]] inline float filmHeight(const CameraComponent& c, float aspect) noexcept {
    const float h = std::max(c.sensorHeight, 0.1f);
    return aspect > 0.0f ? std::min(h, std::max(c.sensorWidth, 0.1f) / aspect) : h;
}

/// Vertical field of view in degrees.
[[nodiscard]] inline float verticalFov(const CameraComponent& c, float aspect = 0.0f) noexcept {
    if (!c.physical) return c.fov;
    return 2.0f * std::atan(filmHeight(c, aspect) / (2.0f * std::max(c.focalLength, 1.0f))) * RAD2DEG;
}

/// Focal length (mm) with the same view on this sensor (a non-physical camera's fov as a lens).
[[nodiscard]] inline float focalLength(const CameraComponent& c, float aspect = 0.0f) noexcept {
    if (c.physical) return std::max(c.focalLength, 1.0f);
    return filmHeight(c, aspect) / (2.0f * std::tan(std::clamp(c.fov, 1.0f, 179.0f) * 0.5f * DEG2RAD));
}

/// What the depth of field pass needs. Thin lens: a point at distance d blurs to a circle of
///   c = f^2 / (N (s - f)) * |d - s| / d
/// on the sensor; `cocScale` is that factor over the film height, so c / film = cocScale |d - s| / d.
struct DepthOfField {
    float focusDistance = 5.0f; // metres
    float cocScale = 0.0f;
    float maxBlur = 0.02f;      // fraction of the view's height
    bool autoFocus = false;
};
[[nodiscard]] inline std::optional<DepthOfField> depthOfField(const CameraComponent& c, float aspect = 0.0f) noexcept {
    if (!c.depthOfField) return std::nullopt;
    const float f = focalLength(c, aspect) * 0.001f, film = filmHeight(c, aspect) * 0.001f; // metres
    const float s = std::max(c.focusDistance, f + 0.01f);
    return DepthOfField{s, f * f / (std::max(c.aperture, 0.5f) * (s - f)) / film, std::clamp(c.maxBlur, 0.1f, 10.0f) * 0.01f, c.autoFocus};
}

/// Hyperfocal distance (m): focus here and everything from half of it to infinity looks sharp
/// (a circle of confusion of film / 1500, the usual "acceptably sharp").
[[nodiscard]] inline float hyperfocal(const CameraComponent& c, float aspect = 0.0f) noexcept {
    const float f = focalLength(c, aspect) * 0.001f, coc = filmHeight(c, aspect) * 0.001f / 1500.0f;
    return f * f / (std::max(c.aperture, 0.5f) * coc) + f;
}

} // namespace eng::lens
