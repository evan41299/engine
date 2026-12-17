#include "engine/render/Reflections.hpp"

#include <algorithm>
#include <cmath>

namespace eng {

namespace {
float sgn(float x) { return x > 0.0f ? 1.0f : x < 0.0f ? -1.0f : 0.0f; }
} // namespace

Matrix obliqueProjection(Matrix p, Vector4 c) noexcept {
    // The clip-space corner opposite the plane, back in view space; scale the plane through it and
    // make it the third row (raylib's m2, m6, m10, m14) so near-plane clipping happens on the plane.
    const Vector4 q{(sgn(c.x) + p.m8) / p.m0, (sgn(c.y) + p.m9) / p.m5, -1.0f, (1.0f + p.m10) / p.m14};
    const float k = 2.0f / (c.x * q.x + c.y * q.y + c.z * q.z + c.w * q.w);
    p.m2 = c.x * k;
    p.m6 = c.y * k;
    p.m10 = c.z * k + 1.0f;
    p.m14 = c.w * k;
    return p;
}

Vector4 planeInView(const Plane& plane, const Matrix& view) noexcept {
    const Matrix m = MatrixInvert(view); // row r, column c is m[4c + r]: (M^T C)_i = sum_j m[4i + j] C_j
    const float c0 = plane.n.x, c1 = plane.n.y, c2 = plane.n.z, c3 = plane.d;
    return {m.m0 * c0 + m.m1 * c1 + m.m2 * c2 + m.m3 * c3, m.m4 * c0 + m.m5 * c1 + m.m6 * c2 + m.m7 * c3,
            m.m8 * c0 + m.m9 * c1 + m.m10 * c2 + m.m11 * c3, m.m12 * c0 + m.m13 * c1 + m.m14 * c2 + m.m15 * c3};
}

int reflectionLevel(float distance, float fullDistance, int previous) noexcept {
    constexpr int kLast = 2;
    const float l = std::log2(std::max(distance, fullDistance) / std::max(fullDistance, 0.01f)); // 0 up close, +1 per doubling
    if (previous >= 0 && previous <= kLast && l > previous - 0.1f && (previous == kLast || l < previous + 1.1f)) return previous;
    return std::clamp(static_cast<int>(std::floor(l)), 0, kLast);
}

} // namespace eng
