#include "engine/scene/Hierarchy.hpp"

#include <cmath>

#include <algorithm>

#include <raymath.h>

#include "engine/scene/Components.hpp"

namespace eng::hierarchy {

namespace {

constexpr int kMaxDepth = 256; // guards against a corrupt file with a cycle

Matrix localMatrix(const entt::registry& reg, entt::entity e, float alpha) {
    const auto* t = reg.try_get<TransformComponent>(e);
    if (!t) return MatrixIdentity();
    TransformComponent pose = *t;
    if (alpha < 1.0f)
        if (const auto* prev = reg.try_get<PreviousPose>(e)) {
            pose.position = Vector3Lerp(prev->position, t->position, alpha);
            pose.rotation = QuaternionNlerp(prev->rotation, t->rotation, alpha);
        }
    return pose.matrix();
}

void collect(const entt::registry& reg, entt::entity e, std::vector<entt::entity>& out, int depth) {
    out.push_back(e);
    if (depth >= kMaxDepth) return;
    for (const entt::entity c : childrenOf(reg, e)) collect(reg, c, out, depth + 1);
}

} // namespace

entt::entity parentOf(const entt::registry& reg, entt::entity e) {
    const auto* p = reg.try_get<Parent>(e);
    return p && reg.valid(p->id) ? p->id : entt::entity{entt::null};
}

PlayerId ownerOf(const entt::registry& reg, entt::entity e) {
    for (int depth = 0; reg.valid(e) && depth < 256; ++depth, e = parentOf(reg, e)) // depth cap: a corrupt loop can't hang
        if (const auto* o = reg.try_get<Owner>(e)) return o->player;
    return kAnyPlayer;
}

bool isAncestor(const entt::registry& reg, entt::entity ancestor, entt::entity e) {
    int depth = 0;
    for (entt::entity p = parentOf(reg, e); p != entt::null && depth < kMaxDepth; p = parentOf(reg, p), ++depth)
        if (p == ancestor) return true;
    return false;
}

std::vector<entt::entity> childrenOf(const entt::registry& reg, entt::entity e) {
    std::vector<entt::entity> out;
    for (auto [c, p] : reg.view<const Parent>().each())
        if (p.id == e) out.push_back(c);
    std::ranges::sort(out, {}, [](entt::entity x) { return entt::to_integral(x); });
    return out;
}

std::vector<entt::entity> subtree(const entt::registry& reg, entt::entity root) {
    std::vector<entt::entity> out;
    if (reg.valid(root)) collect(reg, root, out, 0);
    return out;
}

Matrix worldMatrix(const entt::registry& reg, entt::entity e, float alpha) {
    Matrix m = localMatrix(reg, e, alpha);
    int depth = 0;
    for (entt::entity p = parentOf(reg, e); p != entt::null && depth < kMaxDepth; p = parentOf(reg, p), ++depth)
        m = MatrixMultiply(m, localMatrix(reg, p, alpha)); // raymath: left is applied first
    return m;
}

namespace {
/// A TRS matrix back into position, rotation and scale, by its columns (its axes): raymath's MatrixDecompose takes
/// the scale from its rows, which swaps a non-uniform scale around under a rotation (a plank turned 90 degrees came
/// back turned 90 degrees more).
Pose decompose(const Matrix& m) {
    Vector3 x{m.m0, m.m1, m.m2}, y{m.m4, m.m5, m.m6}, z{m.m8, m.m9, m.m10};
    Pose pose;
    pose.position = {m.m12, m.m13, m.m14};
    pose.scale = {Vector3Length(x), Vector3Length(y), Vector3Length(z)};
    if (Vector3DotProduct(Vector3CrossProduct(x, y), z) < 0.0f) pose.scale.x = -pose.scale.x; // mirrored
    const auto unit = [](Vector3 v, float s) { return std::fabs(s) > 1e-8f ? Vector3Scale(v, 1.0f / s) : v; };
    x = unit(x, pose.scale.x), y = unit(y, pose.scale.y), z = unit(z, pose.scale.z);
    Matrix r = MatrixIdentity();
    r.m0 = x.x, r.m1 = x.y, r.m2 = x.z, r.m4 = y.x, r.m5 = y.y, r.m6 = y.z, r.m8 = z.x, r.m9 = z.y, r.m10 = z.z;
    pose.rotation = QuaternionNormalize(QuaternionFromMatrix(r));
    return pose;
}
} // namespace

Pose worldPose(const entt::registry& reg, entt::entity e, float alpha) { return decompose(worldMatrix(reg, e, alpha)); }

void setWorldPosition(entt::registry& reg, entt::entity e, Vector3 position) {
    auto* t = reg.try_get<TransformComponent>(e);
    if (!t) return;
    const entt::entity p = parentOf(reg, e);
    t->position = p == entt::null ? position : Vector3Transform(position, MatrixInvert(worldMatrix(reg, p)));
}

void setWorldRotation(entt::registry& reg, entt::entity e, Quaternion rotation) {
    auto* t = reg.try_get<TransformComponent>(e);
    if (!t) return;
    const entt::entity p = parentOf(reg, e);
    rotation = QuaternionNormalize(rotation);
    t->rotation = p == entt::null ? rotation
                                  : QuaternionNormalize(QuaternionMultiply(QuaternionInvert(worldPose(reg, p).rotation), rotation));
}

void setWorldPose(entt::registry& reg, entt::entity e, Vector3 position, Quaternion rotation) {
    setWorldPosition(reg, e, position);
    setWorldRotation(reg, e, rotation);
}

void setWorldMatrix(entt::registry& reg, entt::entity e, const Matrix& world) {
    auto* t = reg.try_get<TransformComponent>(e);
    if (!t) return;
    const entt::entity p = parentOf(reg, e);
    const Matrix local = p == entt::null ? world : MatrixMultiply(world, MatrixInvert(worldMatrix(reg, p)));
    const Pose pose = decompose(local);
    t->position = pose.position, t->rotation = pose.rotation, t->scale = pose.scale;
}

bool attach(entt::registry& reg, entt::entity child, entt::entity parent) {
    if (!reg.valid(child) || child == parent) return false;
    if (parent != entt::null && (!reg.valid(parent) || isAncestor(reg, child, parent))) return false;
    if (parentOf(reg, child) == parent) return true;
    const Matrix world = worldMatrix(reg, child);
    if (parent == entt::null) reg.remove<Parent>(child);
    else reg.emplace_or_replace<Parent>(child, parent);
    setWorldMatrix(reg, child, world);
    return true;
}

} // namespace eng::hierarchy
