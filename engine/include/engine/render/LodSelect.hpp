#pragma once
#include <algorithm>
#include <cmath>
#include <span>

namespace eng {

/// Project Settings > Rendering > Level of Detail.
struct LodSettings {
    bool enabled = true;     // models get simplified levels (LodBuild) drawn by size on screen
    float pixelError = 1.0f; // a level is used while its difference from LOD0 stays under this many pixels
    float fade = 0.25f;      // seconds a switch cross-fades over (0 = pops)
    [[nodiscard]] bool operator==(const LodSettings&) const = default;
};

/// Screen pixels per world unit at `distance` from a camera with vertical field of view `fovyDeg`
/// rendering `heightPixels` tall.
[[nodiscard]] inline float pixelsPerUnit(float distance, float fovyDeg, float heightPixels) noexcept {
    const float halfHeight = std::max(distance, 0.01f) * std::tan(fovyDeg * 0.5f * 0.0174532925f);
    return heightPixels / (2.0f * halfHeight);
}

/// The coarsest level whose `errors` (world units, increasing) project under `budget` pixels. Moving
/// to a coarser level needs a 20% margin (an object at the boundary doesn't flicker); a level that's
/// grown too coarse is left at once.
[[nodiscard]] inline int pickLod(std::span<const float> errors, float pixelsPerUnit, float budget, int current) noexcept {
    const int n = static_cast<int>(errors.size());
    if (n <= 1) return 0;
    int want = 0;
    while (want + 1 < n && errors[static_cast<size_t>(want + 1)] * pixelsPerUnit <= budget) ++want;
    if (current < 0 || current >= n) return want;
    if (want > current) { // coarser: only with the margin
        int margin = current;
        while (margin + 1 < n && errors[static_cast<size_t>(margin + 1)] * pixelsPerUnit <= budget * 0.8f) ++margin;
        return margin;
    }
    return want; // finer (or the same): right away
}

/// Dither threshold for a draw: 0 draws every pixel; t > 0 draws the pixels whose noise is under t (the
/// level fading in); -t draws the rest (the level fading out). Together a pair covers each pixel once.
[[nodiscard]] constexpr float lodFadeIn(float t) noexcept { return t >= 1.0f ? 0.0f : std::max(t, 1e-3f); }
[[nodiscard]] constexpr float lodFadeOut(float t) noexcept { return -std::max(t, 1e-3f); }

} // namespace eng
