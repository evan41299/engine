// Headless physics tests (links eng::physics only: no window or GPU needed).
#include <algorithm>
#include <cmath>
#include <cstdio>

#include <engine/physics/PhysicsWorld.hpp>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

void bodyFallsAndRestsOnGround() {
    eng::PhysicsWorld world;
    (void)world.createBody({.type = eng::BodyType::Static, .halfExtents = {10, 0.5f, 10}, .userData = 1});
    const eng::BodyId box = world.createBody({.position = {0, 5, 0}, .userData = 2});
    check(box != 0, "createBody returns a valid id");
    check(world.bodyCount() == 2, "two bodies alive");

    float y = 5.0f;
    for (int i = 0; i < 240; ++i) {
        world.step(1.0f / 60.0f);
        for (const auto& m : world.moves())
            if (m.userData == 2) y = m.position.y;
    }
    check(std::abs(y - 1.0f) < 0.05f, "box settles on top of ground (y ~= 1)");

    world.destroyBody(box);
    check(world.bodyCount() == 1, "destroyBody removes body");
    world.destroyBody(box); // double destroy is a no-op
    check(world.bodyCount() == 1, "double destroy is safe");
}

void staticBodiesNeverReportMoves() {
    eng::PhysicsWorld world;
    (void)world.createBody({.type = eng::BodyType::Static, .userData = 7});
    world.step(1.0f / 60.0f);
    check(world.moves().empty(), "static bodies produce no move events");
}

} // namespace

void queries() {
    eng::PhysicsWorld world;
    (void)world.createBody({.type = eng::BodyType::Static, .halfExtents = {10, 0.5f, 10}, .userData = 1});
    (void)world.createBody({.type = eng::BodyType::Static, .position = {0, 2, 0}, .userData = 2});
    (void)world.createBody({.type = eng::BodyType::Static, .position = {5, 1, 0}, .sensor = true, .userData = 3});
    world.step(1.0f / 60.0f);
    const auto down = world.raycast({0, 5, 0}, {0, -10, 0});
    check(down && down->userData == 2, "ray hits the box above the ground first");
    const auto skip = world.raycast({0, 5, 0}, {0, -10, 0}, 2);
    check(skip && skip->userData == 1 && std::abs(skip->point.y - 0.5f) < 0.01f, "ray ignoring the box reaches the ground top");
    const auto sweep = world.sphereCast({3, 5, 0}, 0.5f, {0, -10, 0});
    check(sweep && sweep->userData == 1 && std::abs(sweep->fraction * 10.0f - 4.0f) < 0.05f, "sphere cast stops when its surface touches the ground");
    const auto sensorMiss = world.raycast({5, 5, 0}, {0, -10, 0});
    check(sensorMiss && sensorMiss->userData == 1, "casts pass through sensors");
    auto near = world.overlapSphere({0, 1.2f, 0}, 1.0f);
    std::ranges::sort(near);
    check(near.size() == 2 && near[0] == 1 && near[1] == 2, "overlap finds ground and box once each");
}

int main() {
    queries();
    bodyFallsAndRestsOnGround();
    staticBodiesNeverReportMoves();
    if (failures == 0) std::puts("all physics tests passed");
    return failures == 0 ? 0 : 1;
}
