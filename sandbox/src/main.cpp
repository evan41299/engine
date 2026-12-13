#include <engine/core/Application.hpp>
#include <raylib.h>

namespace {

class GameLayer final : public eng::Layer {
public:
    void onUpdate(float) override { UpdateCamera(&camera_, CAMERA_ORBITAL); }

    void onRender() override {
        BeginMode3D(camera_);
        DrawCube({0, 0.5f, 0}, 1, 1, 1, ORANGE);
        DrawCubeWires({0, 0.5f, 0}, 1, 1, 1, BLACK);
        DrawGrid(20, 1.0f);
        EndMode3D();
    }

private:
    Camera3D camera_{{6, 4, 6}, {0, 0, 0}, {0, 1, 0}, 45.0f, CAMERA_PERSPECTIVE};
};

} // namespace

int main() {
    eng::Application app({.title = "Sandbox"});
    app.push<GameLayer>();
    app.run();
}
