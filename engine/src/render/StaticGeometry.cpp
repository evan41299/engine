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
#include "engine/scene/SceneSubsystem.hpp"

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

} // namespace

namespace {
uint64_t entityKey(const Scene& scene, MaterialLibrary& materials, entt::entity e, const MeshRenderer& mr) {
    uint64_t h = kFnvOffset;
    const auto id = static_cast<uint32_t>(e);
    mix(h, &id, sizeof id);
    const std::string_view model = scene.assets().key(mr.model);
    mix(h, model.data(), model.size());
    mix(h, mr.material.data(), mr.material.size());
    mix(h, &mr.tint, sizeof mr.tint);
    const Matrix world = hierarchy::worldMatrix(scene.registry(), e);
    mix(h, &world, sizeof world);
    mix(h, &mr.pivot, sizeof mr.pivot);
    const material::GISurface s = materials.giSurface(mr.material);
    mix(h, s.albedo.data(), sizeof s.albedo);
    mix(h, s.emissive.data(), sizeof s.emissive);
    mix(h, &s.emissiveStrength, sizeof s.emissiveStrength);
    return h;
}
} // namespace

material::GISurface giSurfaceOf(MaterialLibrary& materials, const MeshRenderer& look) { return tinted(materials.giSurface(look.material), look.tint); }

std::vector<StaticKey> staticGeometryKeys(const Scene& scene, MaterialLibrary& materials) {
    std::vector<StaticKey> out;
    forEachStatic(scene, [&](entt::entity e, const MeshRenderer& mr) { out.push_back({e, entityKey(scene, materials, e, mr)}); });
    return out;
}

uint64_t subsystemGeometryHash(const Scene& scene, MaterialLibrary& materials) {
    uint64_t total = 0;
    for (const auto& sub : scene.subsystems()) total += sub->staticGeometryHash(materials) * 0x9E3779B97F4A7C15ull; // plugins' (terrain)
    return total;
}

uint64_t staticGeometryHash(const Scene& scene, MaterialLibrary& materials) {
    uint64_t total = 0, count = 0;
    for (const StaticKey& k : staticGeometryKeys(scene, materials)) { // order-independent: storage order may change without the geometry changing
        total += k.key * 0x9E3779B97F4A7C15ull + (k.key >> 29);
        ++count;
    }
    return (total + subsystemGeometryHash(scene, materials)) ^ (count * 0xC2B2AE3D27D4EB4Full);
}

StaticMesh collectStaticMesh(const Scene& scene, MaterialLibrary& materials, entt::entity e) {
    StaticMesh m;
    m.entity = e;
    const auto& reg = scene.registry();
    const auto* mr = reg.valid(e) ? reg.try_get<MeshRenderer>(e) : nullptr;
    if (!mr || !scene.assets().get(mr->model)) return m;
    // GI rays hit LOD1 when there is one: about half the triangles (faster BVH builds, less memory,
    // better cache use) within 1% of the shape, far finer than probes metres apart can see.
    const Model* model = &scene.assets().lods(mr->model).level(1);
    m.surface = giSurfaceOf(materials, *mr);
    const Matrix world = meshMatrix(*model, *mr, hierarchy::worldMatrix(reg, e));
    for (int i = 0; i < model->meshCount; ++i) appendMeshTriangles(model->meshes[i], world, m.vertices, m.indices);
    return m;
}

std::vector<StaticMesh> collectSubsystemGeometry(const Scene& scene, MaterialLibrary& materials) {
    std::vector<StaticMesh> out;
    for (const auto& sub : scene.subsystems()) sub->appendStaticGeometry(materials, out);
    return out;
}

std::vector<StaticMesh> collectStaticGeometry(const Scene& scene, MaterialLibrary& materials) {
    std::vector<StaticMesh> out;
    forEachStatic(scene, [&](entt::entity e, const MeshRenderer&) {
        if (StaticMesh m = collectStaticMesh(scene, materials, e); !m.indices.empty()) out.push_back(std::move(m));
    });
    for (StaticMesh& m : collectSubsystemGeometry(scene, materials)) out.push_back(std::move(m));
    return out;
}

} // namespace eng
