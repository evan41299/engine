// Headless tests for parent/child transforms (raymath only, no window).
#include <cmath>
#include <cstdio>

#include <engine/scene/Components.hpp> // raylib.h before raymath.h
#include <engine/scene/Hierarchy.hpp>
#include <raymath.h>

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAIL: %s\n", what), ++failures;
}
bool near(Vector3 a, Vector3 b, float eps = 1e-4f) { return Vector3Distance(a, b) < eps; }
bool near(Quaternion a, Quaternion b) { return std::abs(std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w) - 1.0f) < 1e-4f; }

using namespace eng;

entt::entity make(entt::registry& reg, Vector3 pos, Quaternion rot = QuaternionIdentity(), Vector3 scale = {1, 1, 1}) {
    const entt::entity e = reg.create();
    reg.emplace<TransformComponent>(e, pos, rot, scale);
    return e;
}

void attachKeepsWorldPose() {
    entt::registry reg;
    const auto player = make(reg, {5, 0, 0}, QuaternionFromAxisAngle({0, 1, 0}, PI / 2), {2, 2, 2});
    const auto cam = make(reg, {5, 3, 4}, QuaternionFromEuler(-0.3f, 0.2f, 0));
    const auto before = hierarchy::worldPose(reg, cam);
    check(hierarchy::attach(reg, cam, player), "attach camera to player");
    const auto after = hierarchy::worldPose(reg, cam);
    check(near(before.position, after.position) && near(before.rotation, after.rotation), "world pose unchanged by attach");
    check(near(after.scale, {1, 1, 1}), "world scale unchanged by attach (local scale compensates)");

    // Moving/turning the parent carries the child.
    auto& pt = reg.get<TransformComponent>(player);
    pt.position = {0, 0, 0};
    pt.rotation = QuaternionIdentity();
    const auto moved = hierarchy::worldPose(reg, cam);
    // Undo the parent's old transform: child was at local = inverse(oldParent) * world.
    const Vector3 expected = Vector3Transform(before.position,
        MatrixInvert(MatrixMultiply(MatrixMultiply(MatrixScale(2, 2, 2), QuaternionToMatrix(QuaternionFromAxisAngle({0, 1, 0}, PI / 2))), MatrixTranslate(5, 0, 0))));
    check(near(moved.position, Vector3Multiply(expected, {2, 2, 2})), "child follows parent (with parent scale)");

    check(hierarchy::attach(reg, cam, entt::null), "detach");
    check(near(hierarchy::worldPose(reg, cam).position, moved.position), "detach keeps world pose");
    check(!reg.all_of<Parent>(cam), "detach removes Parent");
}

void cyclesAndSubtrees() {
    entt::registry reg;
    const auto a = make(reg, {}), b = make(reg, {1, 0, 0}), c = make(reg, {2, 0, 0});
    check(hierarchy::attach(reg, b, a) && hierarchy::attach(reg, c, b), "chain a > b > c");
    check(!hierarchy::attach(reg, a, c), "no cycle a under its grandchild");
    check(!hierarchy::attach(reg, a, a), "no self attach");
    check(hierarchy::isAncestor(reg, a, c) && !hierarchy::isAncestor(reg, c, a), "isAncestor");
    const auto tree = hierarchy::subtree(reg, a);
    check(tree.size() == 3 && tree[0] == a && tree[1] == b && tree[2] == c, "subtree order: root first, depth first");
    check(hierarchy::childrenOf(reg, a).size() == 1, "childrenOf");
    reg.destroy(b);
    check(hierarchy::parentOf(reg, c) == entt::null, "dangling parent reads as none");
}

void worldSetters() {
    entt::registry reg;
    const auto parent = make(reg, {10, 0, 0}, QuaternionFromAxisAngle({0, 1, 0}, 1.0f), {3, 1, 1});
    const auto child = make(reg, {});
    reg.emplace<Parent>(child, parent);
    const Quaternion q = QuaternionFromEuler(0.4f, -0.7f, 0.1f);
    hierarchy::setWorldPose(reg, child, {1, 2, 3}, q);
    const auto p = hierarchy::worldPose(reg, child);
    check(near(p.position, {1, 2, 3}, 1e-3f), "setWorldPosition lands there");
    const auto uniform = make(reg, {0, 5, 0}, QuaternionFromAxisAngle({1, 0, 0}, 0.5f));
    reg.emplace_or_replace<Parent>(child, uniform);
    hierarchy::setWorldRotation(reg, child, q);
    check(near(hierarchy::worldPose(reg, child).rotation, q), "setWorldRotation under a rotated parent");
    const Matrix m = MatrixMultiply(QuaternionToMatrix(q), MatrixTranslate(4, 5, 6));
    hierarchy::setWorldMatrix(reg, child, m);
    check(near(hierarchy::worldPose(reg, child).position, {4, 5, 6}, 1e-3f), "setWorldMatrix (gizmo path)");
}

} // namespace

int main() {
    attachKeepsWorldPose();
    cyclesAndSubtrees();
    worldSetters();
    if (failures == 0) std::puts("hierarchy tests: all passed");
    return failures == 0 ? 0 : 1;
}
