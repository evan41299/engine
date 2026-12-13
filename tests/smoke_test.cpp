#include <engine/physics/PhysicsWorld.hpp>

int main() {
    eng::PhysicsWorld world;
    for (int i = 0; i < 60; ++i) world.step(1.0f / 60.0f);
    return 0;
}
