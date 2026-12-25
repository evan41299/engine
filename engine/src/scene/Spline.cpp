#include "engine/scene/Spline.hpp"

#include <algorithm>
#include <cmath>

#include <raymath.h>

#include "engine/game/Registry.hpp"

namespace eng {

ENGINE_COMPONENT(Spline);

namespace spline {

namespace {

const SplinePoint& point(const Spline& s, int i) {
    const int n = static_cast<int>(s.points.size());
    if (s.closed) return s.points[static_cast<size_t>(((i % n) + n) % n)];
    return s.points[static_cast<size_t>(std::clamp(i, 0, n - 1))];
}

/// Centripetal Catmull-Rom (alpha 0.5) between p1 and p2 at u in [0, 1] (Barry-Goldman).
Vector3 catmullRom(Vector3 p0, Vector3 p1, Vector3 p2, Vector3 p3, float u) {
    const auto knot = [](Vector3 a, Vector3 b) { return std::max(std::sqrt(Vector3Distance(a, b)), 1e-4f); };
    if (Vector3Equals(p0, p1)) p0 = Vector3Subtract(p1, Vector3Subtract(p2, p1)); // the ends: mirror the neighbour
    if (Vector3Equals(p3, p2)) p3 = Vector3Add(p2, Vector3Subtract(p2, p1));
    const float t0 = 0.0f, t1 = t0 + knot(p0, p1), t2 = t1 + knot(p1, p2), t3 = t2 + knot(p2, p3);
    const float t = t1 + (t2 - t1) * u;
    const auto mix = [](Vector3 a, Vector3 b, float ta, float tb, float tt) {
        return Vector3Add(Vector3Scale(a, (tb - tt) / (tb - ta)), Vector3Scale(b, (tt - ta) / (tb - ta)));
    };
    const Vector3 a1 = mix(p0, p1, t0, t1, t), a2 = mix(p1, p2, t1, t2, t), a3 = mix(p2, p3, t2, t3, t);
    const Vector3 b1 = mix(a1, a2, t0, t2, t), b2 = mix(a2, a3, t1, t3, t);
    return mix(b1, b2, t1, t2, t);
}

} // namespace

int spans(const Spline& s) {
    const int n = static_cast<int>(s.points.size());
    return n < 2 ? 0 : s.closed ? n : n - 1;
}

Vector3 at(const Spline& s, float t) {
    if (s.points.empty()) return {};
    const int n = spans(s);
    if (n == 0) return s.points[0].position;
    t = std::clamp(t, 0.0f, static_cast<float>(n));
    const int i = std::min(static_cast<int>(t), n - 1);
    return catmullRom(point(s, i - 1).position, point(s, i).position, point(s, i + 1).position, point(s, i + 2).position, t - static_cast<float>(i));
}

float widthAt(const Spline& s, float t) {
    if (s.points.empty()) return 1.0f;
    const int n = spans(s);
    if (n == 0) return s.points[0].width;
    t = std::clamp(t, 0.0f, static_cast<float>(n));
    const int i = std::min(static_cast<int>(t), n - 1);
    const float u = t - static_cast<float>(i), smooth = u * u * (3.0f - 2.0f * u);
    return Lerp(point(s, i).width, point(s, i + 1).width, smooth);
}

std::vector<Sample> sample(const Spline& s, const Matrix& world, int perSpan) {
    std::vector<Sample> out;
    const int n = spans(s);
    if (n == 0) {
        if (!s.points.empty()) out.push_back({Vector3Transform(s.points[0].position, world), s.points[0].width});
        return out;
    }
    perSpan = std::max(perSpan, 1);
    for (int i = 0; i <= n * perSpan; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(perSpan);
        out.push_back({Vector3Transform(at(s, t), world), widthAt(s, t)});
    }
    return out;
}

} // namespace spline
} // namespace eng
