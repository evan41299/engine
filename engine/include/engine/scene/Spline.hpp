#pragma once
#include <vector>

#include <raylib.h>

#include "engine/game/Fields.hpp"

namespace eng {

/// One point a spline passes through, in the entity's space, and how wide whatever follows the spline is there.
struct SplinePoint {
    Vector3 position{};
    float width = 1.0f;
    void fields(Fields& f) {
        f("position", position, {.tip = "Where the curve passes, relative to the entity"});
        f("width", width, {.min = 0.0f, .max = 4.0f, .tip = "Scales what follows the spline here (a cloud bank's width and height)"});
    }
};

/// A smooth curve through points (centripetal Catmull-Rom: no loops or overshoot, whatever the spacing). On its own
/// it draws nothing; components that follow a spline read the one on their entity (CloudBank today; roads, rails,
/// rivers and camera paths can later). In the editor: select the entity, click a point to move it with the gizmo,
/// Ctrl+click to add one where you click, Delete to remove the selected point.
struct Spline {
    static constexpr const char* kName = "Spline";
    std::vector<SplinePoint> points{{{-30.0f, 0.0f, 0.0f}, 1.0f}, {{0.0f, 0.0f, 20.0f}, 1.0f}, {{30.0f, 0.0f, 0.0f}, 1.0f}};
    bool closed = false; // the last point joins back to the first
    void fields(Fields& f) {
        f("points", points, {.tip = "The points the curve passes through, in order"});
        f("closed", closed, {.tip = "Join the last point back to the first (a ring)"});
    }
};

namespace spline {

/// Spans between points (points - 1, or points when closed; 0 with fewer than two points).
[[nodiscard]] int spans(const Spline& s);
/// The curve at t in [0, spans] (local space; span i runs from point i to the next).
[[nodiscard]] Vector3 at(const Spline& s, float t);
[[nodiscard]] float widthAt(const Spline& s, float t);

struct Sample {
    Vector3 position; // world space
    float width;
};
/// `perSpan` samples along each span (and the end), through `world` (the entity's world matrix).
[[nodiscard]] std::vector<Sample> sample(const Spline& s, const Matrix& world, int perSpan);

} // namespace spline
} // namespace eng
