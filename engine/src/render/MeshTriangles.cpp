#include "engine/render/StaticGeometry.hpp"

#include <raymath.h>

// Pure CPU (raymath only): unit-tested without a window.
namespace eng {

void appendMeshTriangles(const Mesh& mesh, const Matrix& world, std::vector<Vector3>& vertices, std::vector<uint32_t>& indices) {
    if (!mesh.vertices || mesh.vertexCount <= 0) return;
    const auto base = static_cast<uint32_t>(vertices.size());
    for (int i = 0; i < mesh.vertexCount; ++i) {
        const float* v = mesh.vertices + static_cast<size_t>(i) * 3;
        vertices.push_back(Vector3Transform({v[0], v[1], v[2]}, world));
    }
    // A negative determinant mirrors the mesh, which turns counter-clockwise triangles clockwise.
    const float det = MatrixDeterminant(world);
    const bool flip = det < 0.0f;
    const auto add = [&](uint32_t a, uint32_t b, uint32_t c) {
        indices.push_back(base + a);
        indices.push_back(base + (flip ? c : b));
        indices.push_back(base + (flip ? b : c));
    };
    if (mesh.indices) {
        for (int t = 0; t < mesh.triangleCount; ++t) {
            const unsigned short* tri = mesh.indices + static_cast<size_t>(t) * 3;
            add(tri[0], tri[1], tri[2]);
        }
    } else {
        for (uint32_t t = 0; t + 2 < static_cast<uint32_t>(mesh.vertexCount); t += 3) add(t, t + 1, t + 2);
    }
}

} // namespace eng
