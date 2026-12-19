#include "engine/render/StaticGeometry.hpp"

#include <bit>
#include <cstring>
#include <string_view>

#include <raymath.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/render/MaterialLibrary.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"
#include "engine/scene/Terrain.hpp"

namespace eng {

namespace {

constexpr uint64_t kFnvOffset = 1469598103934665603ull, kFnvPrime = 1099511628211ull;

void mix(uint64_t& h, const void* data, size_t size) {
    const auto* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * kFnvPrime;
}

material::GISurface tinted(material::GISurface s, Color tint) {
    if (!s.tinted) return s;
    const float t[3] = {material::toLinear(tint.r / 255.0f), material::toLinear(tint.g / 255.0f), material::toLinear(tint.b / 255.0f)};
    for (size_t i = 0; i < 3; ++i) s.albedo[i] *= t[i];
    return s;
}

template <class F> void forEachStatic(const Scene& scene, F&& f) {
    const auto& reg = scene.registry();
    for (auto [e, t, mr] : reg.view<const TransformComponent, const MeshRenderer>(entt::exclude<Inactive>).each())
        if (mr.isStatic && mr.visibleTo != Visibility::Debug) f(e, mr); // debug markers don't bounce light
}

/// What light bouncing off the terrain looks like: its material's GI colours if an instance sets
/// them, else an earthy average of its layers.
material::GISurface terrainSurface(const Terrain& land, MaterialLibrary& materials) {
    material::GISurface s = materials.giSurface(land.renderer().material);
    if (s == material::GISurface{}) s.albedo = {0.16f, 0.17f, 0.10f};
    s.tinted = false;
    return s;
}

} // namespace

uint64_t staticGeometryHash(const Scene& scene, MaterialLibrary& materials) {
    const auto& reg = scene.registry();
    uint64_t total = 0, count = 0;
    forEachStatic(scene, [&](entt::entity e, const MeshRenderer& mr) {
        uint64_t h = kFnvOffset;
        const auto id = static_cast<uint32_t>(e);
        mix(h, &id, sizeof id);
        const std::string_view model = scene.assets().key(mr.model);
        mix(h, model.data(), model.size());
        mix(h, mr.material.data(), mr.material.size());
        mix(h, &mr.tint, sizeof mr.tint);
        const Matrix world = hierarchy::worldMatrix(reg, e);
        mix(h, &world, sizeof world);
        const material::GISurface s = materials.giSurface(mr.material);
        mix(h, s.albedo.data(), sizeof s.albedo);
        mix(h, s.emissive.data(), sizeof s.emissive);
        mix(h, &s.emissiveStrength, sizeof s.emissiveStrength);
        // Order-independent: entity storage order may change without the geometry changing.
        total += h * 0x9E3779B97F4A7C15ull + (h >> 29);
        ++count;
    });
    if (const Terrain& land = scene.terrain(); land.enabled()) {
        uint64_t h = kFnvOffset;
        const uint64_t version = land.version();
        mix(h, &version, sizeof version);
        const material::GISurface s = terrainSurface(land, materials);
        mix(h, s.albedo.data(), sizeof s.albedo);
        total += h;
    }
    return total ^ (count * 0xC2B2AE3D27D4EB4Full);
}

std::vector<StaticMesh> collectStaticGeometry(const Scene& scene, MaterialLibrary& materials) {
    std::vector<StaticMesh> out;
    const auto& reg = scene.registry();
    forEachStatic(scene, [&](entt::entity e, const MeshRenderer& mr) {
        if (!scene.assets().get(mr.model)) return;
        // GI rays hit LOD1 when there is one: about half the triangles (faster BVH builds, less memory,
        // better cache use) within 1% of the shape, far finer than probes metres apart can see.
        const Model* model = &scene.assets().lods(mr.model).level(1);
        StaticMesh m;
        m.entity = e;
        m.surface = tinted(materials.giSurface(mr.material), mr.tint);
        const Matrix world = MatrixMultiply(model->transform, hierarchy::worldMatrix(reg, e));
        for (int i = 0; i < model->meshCount; ++i) appendMeshTriangles(model->meshes[i], world, m.vertices, m.indices);
        if (!m.indices.empty()) out.push_back(std::move(m));
    });
    if (const Terrain& land = scene.terrain(); land.enabled()) {
        StaticMesh m;
        m.surface = terrainSurface(land, materials);
        land.appendTriangles(m.vertices, m.indices);
        if (!m.indices.empty()) out.push_back(std::move(m));
    }
    return out;
}

} // namespace eng
