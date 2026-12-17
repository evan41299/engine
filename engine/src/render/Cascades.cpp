#include "engine/render/Shadows.hpp"

#include <algorithm>
#include <cmath>

#include <raymath.h>

// Cascade fitting: pure math (raymath is header-only), so it's unit-tested without a GPU.
namespace eng {

namespace {

constexpr float kNear = 0.1f; // shadows start here (the camera's own near plane is tinier)

Vector3 upFor(Vector3 dir) { return std::fabs(dir.y) > 0.99f ? Vector3{0, 0, 1} : Vector3{0, 1, 0}; }

} // namespace

std::array<Vector3, 2> lightBasis(Vector3 dir) noexcept {
    const Vector3 back = Vector3Negate(dir), x = Vector3Normalize(Vector3CrossProduct(upFor(dir), back));
    return {x, Vector3CrossProduct(back, x)};
}

std::array<int, 2> atlasGrid(int n) noexcept {
    const int cols = n <= 1 ? 1 : n <= 4 ? 2 : 3; // 1, 2x1, 2x2, 3x2 (4 cascades + the far map)
    return {cols, (std::max(n, 1) + cols - 1) / cols};
}

Cascade fitFar(Vector3 center, Vector3 lightDir, float radius, int resolution, float bias) noexcept {
    const Vector3 dir = Vector3Normalize(lightDir);
    const auto [right, up] = lightBasis(dir);
    Cascade cs;
    cs.radius = radius;
    cs.texel = 2.0f * radius / static_cast<float>(std::max(resolution, 16));
    cs.splitFar = radius;
    const auto snap = [&](Vector3 axis) { return std::floor(Vector3DotProduct(center, axis) / cs.texel) * cs.texel; };
    cs.center = Vector3Add(Vector3Add(Vector3Scale(right, snap(right)), Vector3Scale(up, snap(up))), Vector3Scale(dir, Vector3DotProduct(center, dir)));
    const float back = radius + 200.0f; // tall things up-sun of the area still cast into it
    cs.view = MatrixLookAt(Vector3Subtract(cs.center, Vector3Scale(dir, back)), cs.center, upFor(dir));
    cs.proj = MatrixOrtho(-radius, radius, -radius, radius, 0.0, back + radius);
    const Vector3 nudge = Vector3Scale(dir, -bias * cs.texel);
    cs.receiver = MatrixMultiply(MatrixTranslate(nudge.x, nudge.y, nudge.z), MatrixMultiply(cs.view, cs.proj));
    return cs;
}

Vector4 atlasTile(int i, int n) noexcept {
    const auto [cols, rows] = atlasGrid(n);
    const float sx = 1.0f / static_cast<float>(cols), sy = 1.0f / static_cast<float>(rows);
    return {static_cast<float>(i % cols) * sx, static_cast<float>(i / cols) * sy, sx, sy};
}

int fitCascades(const Camera3D& view, float aspect, Vector3 lightDir, const ShadowSettings& s,
                std::span<Cascade, ShadowSettings::kMaxCascades> out) {
    const int n = std::clamp(s.cascades, 1, ShadowSettings::kMaxCascades);
    const float far = std::max(s.distance, kNear * 2.0f), res = static_cast<float>(std::max(s.resolution, 16));
    const Vector3 dir = Vector3Normalize(lightDir), fwd = Vector3Normalize(Vector3Subtract(view.target, view.position));
    const auto [right, up] = lightBasis(dir);
    // Squared slope of the frustum's corner ray: a slice [a, b] has corners b * sqrt(k) off-axis.
    const float tanV = std::tan(view.fovy * DEG2RAD * 0.5f), k = tanV * tanV * (1.0f + aspect * aspect);

    float a = kNear;
    for (int i = 0; i < n; ++i) {
        const float t = static_cast<float>(i + 1) / static_cast<float>(n);
        const float b = std::lerp(kNear + (far - kNear) * t, kNear * std::pow(far / kNear, t), std::clamp(s.splitLambda, 0.0f, 1.0f));
        // Smallest sphere through the slice's near and far corners (center on the view axis).
        float c = 0.5f * (a + b) * (1.0f + k), r;
        if (c >= b) c = b, r = b * std::sqrt(k);
        else r = std::sqrt((b - c) * (b - c) + b * b * k);
        r = std::ceil(r * 16.0f) / 16.0f; // quantized so the texel size doesn't creep frame to frame

        Cascade& cs = out[static_cast<size_t>(i)];
        cs.texel = 2.0f * r / res;
        cs.radius = r;
        cs.splitFar = b;
        // Snap the center to whole texels in the light's plane: the map then slides in texel steps.
        const Vector3 center = Vector3Add(view.position, Vector3Scale(fwd, c));
        const auto snap = [&](Vector3 axis) { return std::floor(Vector3DotProduct(center, axis) / cs.texel) * cs.texel; };
        cs.center = Vector3Add(Vector3Add(Vector3Scale(right, snap(right)), Vector3Scale(up, snap(up))),
                               Vector3Scale(dir, Vector3DotProduct(center, dir)));
        // Casters behind the slice (a tall tree out of view) still need to land in the map.
        const float back = r + std::max(s.distance, 20.0f);
        cs.view = MatrixLookAt(Vector3Subtract(cs.center, Vector3Scale(dir, back)), cs.center, upFor(dir));
        cs.proj = MatrixOrtho(-r, r, -r, r, 0.0, back + r);
        // Depth bias as a nudge toward the light, in texels of this cascade.
        const Vector3 nudge = Vector3Scale(dir, -s.bias * cs.texel);
        cs.receiver = MatrixMultiply(MatrixTranslate(nudge.x, nudge.y, nudge.z), MatrixMultiply(cs.view, cs.proj));
        a = b;
    }
    return n;
}

} // namespace eng
