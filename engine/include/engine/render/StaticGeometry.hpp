#pragma once
#include <cstdint>
#include <vector>

#include <entt/entity/entity.hpp>
#include <raylib.h>

#include "engine/render/MaterialParams.hpp"

namespace eng {

class Scene;
class MaterialLibrary;

/// One static mesh in world space, the way global illumination sees it: triangles to hit and one
/// surface colour/glow (feeds SwagGI::TriScene::addMesh directly).
struct StaticMesh {
    entt::entity entity = entt::null;
    std::vector<Vector3> vertices;  // world space
    std::vector<uint32_t> indices;  // triangles, counter-clockwise seen from outside (mirroring is undone)
    material::GISurface surface;    // MeshRenderer tint already applied
};

/// Changes whenever the static geometry does: a static MeshRenderer added, removed, moved, scaled,
/// switched to another model or material, retinted, or its material's GI surface edited. Rebuild the
/// GI scene when it differs from the last build. Cheap enough to check every frame.
[[nodiscard]] uint64_t staticGeometryHash(const Scene& scene, MaterialLibrary& materials);

/// Every active static MeshRenderer's triangles in world space.
[[nodiscard]] std::vector<StaticMesh> collectStaticGeometry(const Scene& scene, MaterialLibrary& materials);

/// Appends `mesh`'s triangles transformed by `world` (raylib keeps mesh data on the CPU after upload).
/// A mirroring transform (negative scale) flips each triangle back so faces still point outward.
void appendMeshTriangles(const Mesh& mesh, const Matrix& world, std::vector<Vector3>& vertices, std::vector<uint32_t>& indices);

} // namespace eng
