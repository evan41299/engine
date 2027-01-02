#pragma once
#include <cstdint>
#include <vector>

#include <entt/entity/entity.hpp>
#include <raylib.h>

#include "engine/render/MaterialParams.hpp"

namespace eng {

class Scene;
class MaterialLibrary;
struct MeshRenderer;

/// One static mesh in world space, the way global illumination sees it: triangles to hit and one
/// surface colour/glow (feeds SwagGI::TriScene::addMesh directly).
struct StaticMesh {
    entt::entity entity = entt::null;
    std::vector<Vector3> vertices;  // world space
    std::vector<uint32_t> indices;  // triangles, counter-clockwise seen from outside (mirroring is undone)
    material::GISurface surface;    // MeshRenderer tint already applied
};

/// What GI sees of a mesh drawn with `look`: its material's surface, tinted.
[[nodiscard]] material::GISurface giSurfaceOf(MaterialLibrary& materials, const MeshRenderer& look);

/// Changes whenever the static geometry does: a static MeshRenderer added, removed, moved, scaled,
/// switched to another model or material, retinted, or its material's GI surface edited. Rebuild the
/// GI scene when it differs from the last build. Cheap enough to check every frame.
[[nodiscard]] uint64_t staticGeometryHash(const Scene& scene, MaterialLibrary& materials);

/// The same, per static entity (its key changes when it does), and the plugins' part (terrain) apart:
/// what lets GI rebuild only what moved and re-light only the probes near it.
struct StaticKey {
    entt::entity entity = entt::null;
    uint64_t key = 0;
};
[[nodiscard]] std::vector<StaticKey> staticGeometryKeys(const Scene& scene, MaterialLibrary& materials);
[[nodiscard]] uint64_t subsystemGeometryHash(const Scene& scene, MaterialLibrary& materials);
/// One static entity's triangles (none: empty indices).
[[nodiscard]] StaticMesh collectStaticMesh(const Scene& scene, MaterialLibrary& materials, entt::entity e);
/// The plugins' static meshes (terrain tiles).
[[nodiscard]] std::vector<StaticMesh> collectSubsystemGeometry(const Scene& scene, MaterialLibrary& materials);

/// Every active static MeshRenderer's triangles in world space.
[[nodiscard]] std::vector<StaticMesh> collectStaticGeometry(const Scene& scene, MaterialLibrary& materials);

/// Appends `mesh`'s triangles transformed by `world` (raylib keeps mesh data on the CPU after upload).
/// A mirroring transform (negative scale) flips each triangle back so faces still point outward.
void appendMeshTriangles(const Mesh& mesh, const Matrix& world, std::vector<Vector3>& vertices, std::vector<uint32_t>& indices);

} // namespace eng
