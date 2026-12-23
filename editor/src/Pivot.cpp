#include "Pivot.hpp"

#include <cfloat>

#include <raymath.h>

#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>

using namespace eng;

namespace editor {

std::optional<Vector3> pivotOf(const Model& model, std::string_view where) {
    if (where != "center" && where != "bottom" && where != "top") return std::nullopt;
    Vector3 lo{FLT_MAX, FLT_MAX, FLT_MAX}, hi{-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (int i = 0; i < model.meshCount; ++i) {
        if (!model.meshes[i].vertices) continue;
        const BoundingBox b = GetMeshBoundingBox(model.meshes[i]);
        for (int k = 0; k < 8; ++k) {
            const Vector3 c = Vector3Transform({k & 1 ? b.max.x : b.min.x, k & 2 ? b.max.y : b.min.y, k & 4 ? b.max.z : b.min.z}, model.transform);
            lo = Vector3Min(lo, c), hi = Vector3Max(hi, c);
        }
    }
    if (lo.x > hi.x) return std::nullopt;
    Vector3 p = Vector3Scale(Vector3Add(lo, hi), 0.5f);
    if (where == "bottom") p.y = lo.y;
    if (where == "top") p.y = hi.y;
    return p;
}

bool movePivot(Scene& scene, entt::entity e, Vector3 p) {
    auto& reg = scene.registry();
    auto* mr = reg.valid(e) ? reg.try_get<MeshRenderer>(e) : nullptr;
    if (!mr) return false;
    const Vector3 d = Vector3Subtract(p, mr->pivot);
    if (Vector3Length(d) < 1e-6f) return false;
    // The origin moves by d in the entity's own space: its position by that in its parent's, its children back by d.
    auto& t = reg.get<TransformComponent>(e);
    t.position = Vector3Add(t.position, Vector3RotateByQuaternion(Vector3Multiply(d, t.scale), t.rotation));
    for (const entt::entity c : hierarchy::childrenOf(reg, e)) {
        auto& ct = reg.get<TransformComponent>(c);
        ct.position = Vector3Subtract(ct.position, d);
    }
    mr->pivot = p;
    if (scene.simulating()) scene.invalidateBody(e);
    return true;
}

} // namespace editor
