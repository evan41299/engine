// Headless tests for parent/child transforms, sun/moon positions and shadow cascade fitting
// (raymath only, no window).
#include <cmath>
#include <cstdio>

#include <engine/scene/Components.hpp> // raylib.h before raymath.h
#include <engine/render/Astronomy.hpp>
#include <engine/render/Shadows.hpp>
#include <engine/render/StaticGeometry.hpp>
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

void sunAndMoon() {
    // Reference values from suncalc's own tests: 2013-03-05 00:00 UTC at 50.5 N, 30.5 E.
    const double d = astro::daysSinceJ2000({2013, 3, 5}, 0.0);
    const auto s = astro::sun(d, 50.5f, 30.5f);
    check(std::abs(s.azimuth - (-2.5003175907168385 + PI)) < 1e-4 && std::abs(s.altitude - -0.7000406838781611) < 1e-4, "sun position");
    const auto m = astro::moon(d, 50.5f, 30.5f);
    check(std::abs(m.azimuth - (-0.9783999522438226 + PI)) < 1e-3, "moon azimuth");
    const auto p = astro::moonPhase(d);
    check(std::abs(p.fraction - 0.4848068202456373) < 1e-3 && std::abs(p.phase - 0.7548368838538762) < 1e-3, "moon phase");
    const auto leap = astro::addDays({2024, 2, 28}, 2), year = astro::addDays({2026, 12, 31}, 1);
    check(leap.month == 3 && leap.day == 1 && year.year == 2027 && year.month == 1 && year.day == 1, "calendar rollover");
    const Vector3 east = astro::toDirection({PI / 2, 0});
    check(near(east, {1, 0, 0}), "azimuth 90 deg is +X (east)");
}

// Every corner of every cascade's frustum slice must land inside that cascade's map (and its depth
// range); the fit must not change size as the camera turns, and must slide in whole texels.
void shadowCascades() {
    ShadowSettings s;
    s.cascades = 4;
    s.distance = 80.0f;
    const float aspect = 16.0f / 9.0f;
    std::array<Cascade, ShadowSettings::kMaxCascades> cs{};
    const Vector3 lights[] = {{-0.4f, -1.0f, -0.3f}, {0.0f, -1.0f, 0.0f}, {0.9f, -0.15f, 0.2f}};
    const Camera3D cams[] = {{{0, 6, 14}, {0, 0, 0}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE},
                             {{3, 1.7f, -2}, {13, 2.5f, 7}, {0, 1, 0}, 90, CAMERA_PERSPECTIVE},
                             {{0, 40, 0}, {0.1f, 0, 0}, {0, 1, 0}, 45, CAMERA_PERSPECTIVE}};
    bool inside = true, monotonic = true;
    for (const Vector3 light : lights)
        for (const Camera3D& cam : cams) {
            const int n = fitCascades(cam, aspect, light, s, cs);
            const Vector3 f = Vector3Normalize(Vector3Subtract(cam.target, cam.position));
            const Vector3 r = Vector3Normalize(Vector3CrossProduct(f, cam.up)), u = Vector3CrossProduct(r, f);
            const float th = std::tan(cam.fovy * DEG2RAD / 2), tw = th * aspect;
            float a = 0.1f;
            for (int i = 0; i < n; ++i) {
                const Cascade& c = cs[static_cast<size_t>(i)];
                monotonic &= c.splitFar > a;
                const Matrix vp = MatrixMultiply(c.view, c.proj);
                for (const float d : {a, c.splitFar})
                    for (const float sx : {-1.0f, 1.0f})
                        for (const float sy : {-1.0f, 1.0f}) {
                            const Vector3 p = Vector3Add(cam.position, Vector3Add(Vector3Scale(f, d), Vector3Add(Vector3Scale(r, sx * tw * d), Vector3Scale(u, sy * th * d))));
                            const Vector3 ndc = Vector3Transform(p, vp);
                            inside &= std::abs(ndc.x) <= 1.0001f && std::abs(ndc.y) <= 1.0001f && std::abs(ndc.z) <= 1.0f;
                        }
                a = c.splitFar;
            }
            check(std::abs(cs[static_cast<size_t>(n - 1)].splitFar - s.distance) < 1e-3f, "last cascade ends at the shadow distance");
        }
    check(inside, "every frustum-slice corner is inside its cascade's map");
    check(monotonic, "cascade splits increase");

    // Turning the camera in place: same radii (no size pumping); moving it: centers on the texel grid.
    const Vector3 light{-0.4f, -1.0f, -0.3f};
    Camera3D cam{{0, 2, 0}, {0, 2, -10}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE};
    fitCascades(cam, aspect, light, s, cs);
    const auto before = cs;
    cam.target = {7, 1, 4};
    fitCascades(cam, aspect, light, s, cs);
    bool sameSize = true;
    for (size_t i = 0; i < 4; ++i) sameSize &= before[i].radius == cs[i].radius && before[i].texel == cs[i].texel;
    check(sameSize, "cascade size doesn't change as the camera turns");
    const auto [right, up] = lightBasis(Vector3Normalize(light));
    bool snapped = true;
    for (const float dx : {0.013f, 0.37f, 5.2f}) {
        cam.position.x += dx;
        fitCascades(cam, aspect, light, s, cs);
        for (const Cascade& c : cs)
            for (const Vector3 axis : {right, up}) {
                const float t = Vector3DotProduct(c.center, axis) / c.texel;
                snapped &= std::abs(t - std::round(t)) < 1e-2f;
            }
    }
    check(snapped, "cascade centers sit on whole texels");

    for (int n = 1; n <= 4; ++n) {
        bool ok = true;
        for (int i = 0; i < n; ++i) {
            const Vector4 t = atlasTile(i, n);
            ok &= t.x >= 0 && t.y >= 0 && t.x + t.z <= 1.0f && t.y + t.w <= 1.0f;
            for (int j = 0; j < i; ++j) ok &= !(atlasTile(j, n).x == t.x && atlasTile(j, n).y == t.y);
        }
        check(ok, "atlas tiles are distinct and inside the atlas");
    }
}

// Static geometry for GI: a mesh's triangles in world space, faces still pointing outward when mirrored.
void meshTriangles() {
    float verts[] = {0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1};
    unsigned short idx[] = {0, 2, 1, 0, 1, 3}; // two triangles
    Mesh mesh{};
    mesh.vertexCount = 4;
    mesh.triangleCount = 2;
    mesh.vertices = verts;
    mesh.indices = idx;
    std::vector<Vector3> v;
    std::vector<uint32_t> i;
    v.push_back({9, 9, 9}); // already holding another mesh: indices must offset
    appendMeshTriangles(mesh, MatrixMultiply(MatrixScale(2, 2, 2), MatrixTranslate(5, 0, 0)), v, i);
    check(v.size() == 5 && i.size() == 6 && i[0] == 1 && i[1] == 3 && i[2] == 2, "indices offset past existing vertices, order kept");
    check(std::abs(v[2].x - 7.0f) < 1e-5f && std::abs(v[3].y - 2.0f) < 1e-5f, "vertices transformed to world space (scale then move)");

    const auto normalOf = [&](size_t t) {
        const Vector3 a = v[i[t * 3]], b = v[i[t * 3 + 1]], c = v[i[t * 3 + 2]];
        return Vector3Normalize(Vector3CrossProduct(Vector3Subtract(b, a), Vector3Subtract(c, a)));
    };
    const Vector3 before = normalOf(0);
    v.clear(), i.clear();
    appendMeshTriangles(mesh, MatrixScale(-1, 1, 1), v, i); // mirrored in x
    const Vector3 after = normalOf(0);
    check(std::abs(after.z - before.z) < 1e-5f && after.z != 0.0f, "a mirrored mesh's triangles are flipped back (normal keeps pointing the same way)");

    mesh.indices = nullptr;
    mesh.vertexCount = 3;
    v.clear(), i.clear();
    appendMeshTriangles(mesh, MatrixIdentity(), v, i);
    check(v.size() == 3 && i.size() == 3 && i[2] == 2, "meshes without indices: consecutive vertices are triangles");
}

} // namespace

int main() {
    meshTriangles();
    shadowCascades();
    sunAndMoon();
    attachKeepsWorldPose();
    cyclesAndSubtrees();
    worldSetters();
    if (failures == 0) std::puts("hierarchy tests: all passed");
    return failures == 0 ? 0 : 1;
}
