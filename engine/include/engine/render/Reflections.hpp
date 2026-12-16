#pragma once
#include <cmath>

#include <raylib.h>
#include <raymath.h>

namespace eng {

/// A plane n . x + d = 0 (n unit length). Its positive side (where n points) is the side it reflects.
struct Plane {
    Vector3 n{0, 1, 0};
    float d = 0.0f;
    [[nodiscard]] float distance(Vector3 p) const noexcept { return Vector3DotProduct(n, p) + d; }
    [[nodiscard]] Vector3 mirror(Vector3 p) const noexcept { return Vector3Subtract(p, Vector3Scale(n, 2.0f * distance(p))); }
    [[nodiscard]] Vector3 mirrorDir(Vector3 v) const noexcept { return Vector3Subtract(v, Vector3Scale(n, 2.0f * Vector3DotProduct(n, v))); }
    [[nodiscard]] bool same(const Plane& o, float slack = 0.05f) const noexcept {
        return Vector3DotProduct(n, o.n) > 0.999f && std::abs(d - o.d) < slack;
    }
};

/// The camera that sees what `plane` reflects to `view`: mirrored across it (looking at the
/// surface point P from the mirrored eye shows what P reflects).
[[nodiscard]] inline Camera3D mirrorCamera(const Camera3D& view, const Plane& plane) noexcept {
    Camera3D c = view;
    c.position = plane.mirror(view.position);
    c.target = plane.mirror(view.target);
    c.up = plane.mirrorDir(view.up);
    return c;
}

/// `projection` with its near plane replaced by `clip` (Lengyel's oblique frustum): everything on
/// clip's negative side is cut, so nothing under a mirror shows in its reflection. `clip` is in view
/// space, with the camera on its negative side. Only depth changes: x, y and w (so where things land
/// on screen) stay as they were.
[[nodiscard]] Matrix obliqueProjection(Matrix projection, Vector4 clip) noexcept;

/// A world-space plane in the view space of `view` (a MatrixLookAt): (V^-1)^T (n, d).
[[nodiscard]] Vector4 planeInView(const Plane& plane, const Matrix& view) noexcept;

/// What the lit shader needs to show one planar reflection (MaterialLibrary::setReflection).
struct ReflectionFrame {
    unsigned texture = 0;           // linear HDR color, mipmapped
    Matrix viewProjection{};        // the mirrored camera's: world -> its clip space
    Vector3 normal{0, 1, 0};        // the plane's
    float strength = 1.0f;          // PlanarReflection::strength
    float distortion = 0.0f;        // how far bumpy normals shift the lookup
    float maxLod = 0.0f;            // the texture's last mip
    float blurDistance = 8.0f;      // meters from the camera per extra mip of blur (0: none)
    float fadeEnd = 40.0f;          // meters from the camera where it has faded into the sky reflection
    [[nodiscard]] bool active() const noexcept { return texture != 0; }
};

/// How much a reflection at `distance` from the camera is shrunk: 0 full size, 1 half, 2 quarter.
/// Each doubling of the distance past `fullDistance` halves it. `previous` (-1: none) is kept while
/// the distance is within 10% of its range, so a plane at a boundary doesn't flip size every frame.
[[nodiscard]] int reflectionLevel(float distance, float fullDistance, int previous = -1) noexcept;

} // namespace eng
