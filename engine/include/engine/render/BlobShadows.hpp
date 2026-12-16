#pragma once
#include <array>

#include <raylib.h>
#include <raymath.h>

namespace eng {

/// Blob shadows (Illumination::BlobShadows): every mesh with Cast Shadow on is a soft ellipsoid that shades the
/// sun's light on whatever is under it, leaning a little away from the sun. The lit shader tests each
/// pixel against them (blobs.glsl), so they follow stairs and slopes, not just flat ground.
struct BlobShadowSettings {
    float opacity = 0.75f;    // 0..1: how much sunlight a blob's core blocks
    float direction = 0.35f;  // 0 = straight down, 1 = the real sun direction (long shadows at sunset)
    float softness = 0.5f;    // 0 = hard edge, 1 = very soft
    float size = 1.6f;        // footprint vs the object's width
    float ambient = 0.35f;    // how much they also darken the indirect light (grounds objects in shade too)
    float distance = 60.0f;   // meters from the camera that get blobs
    float maxSize = 6.0f;     // meters: wider meshes (floors, walls) cast none
    int maxCasters = 32;      // nearest first (kMaxBlobs at most)
};

inline constexpr int kMaxBlobs = 32; // blobs.glsl's BLOB_MAX

/// What the lit shader gets (MaterialLibrary::setBlobShadows).
struct BlobFrame {
    int count = 0;
    std::array<Vector4, kMaxBlobs> centers{}; // world centre, -
    std::array<Vector4, kMaxBlobs> sizes{};   // radii (x, y, z), bottom y
    Vector4 params{};                         // opacity (sun fade in), softness, ambient share, -
    Vector3 dir{0, 1, 0};                     // towards the light the blobs use
};

/// The direction blobs fall along, towards the light: straight up blended `direction` of the way to
/// the real light (lightDir points from the light, like Environment::lightDir).
[[nodiscard]] inline Vector3 blobDirection(Vector3 lightDir, float direction) noexcept {
    const Vector3 toLight = Vector3Normalize(Vector3Negate(lightDir));
    return Vector3Normalize(Vector3Lerp({0, 1, 0}, toLight, direction));
}

/// 0 with the light under the horizon, 1 once it's ~15 degrees up: blobs fade out at dusk.
[[nodiscard]] inline float blobSunFade(Vector3 lightDir) noexcept {
    const float elevation = -Vector3Normalize(lightDir).y;
    return Clamp(elevation / 0.25f, 0.0f, 1.0f);
}

} // namespace eng
