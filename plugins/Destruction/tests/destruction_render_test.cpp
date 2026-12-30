// The Destruction plugin with a window, in the Demo's Snow Lab: a cannonball thrown through the brick wall and the
// glass pane breaks them where it hits, the pieces are drawn (lit, shadowed) and the wall's base still stands.
// RENDER_TEST_PNG=<folder> saves before / after pictures.
#include <cstdio>
#include <cstdlib>

#include <raylib.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/plugin/Plugins.hpp>
#include <engine/project/Project.hpp>
#include <engine/render/MaterialLibrary.hpp>
#include <engine/render/RenderPipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>

#include <destruction/Destruction.hpp>

using namespace eng;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) ++failures;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
}

entt::entity named(Scene& scene, const char* name) {
    for (auto [e, tag] : scene.registry().view<const Tag>().each())
        if (tag.name == name) return e;
    return entt::null;
}

void snowLab(MaterialLibrary& materials, AssetManager& assets) {
    Scene scene(assets);
    if (!scene_io::load(scene, assets.path("scenes/main.scene.json"))) return check(false, "the Snow Lab loads");
    const auto project = Project::load(assets.root().parent_path());
    ProjectSettings settings = project ? project->settings : ProjectSettings{};
    settings.post.enabled = false;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    const int kW = std::getenv("RENDER_TEST_PNG") ? 960 : 480, kH = kW * 9 / 16;
    const Camera3D cam{{-3.0f, 2.2f, 9.0f}, {-8.5f, 0.8f, 12.0f}, {0, 1, 0}, 70, CAMERA_PERSPECTIVE};
    const auto shoot = [&](const char* name) {
        for (int i = 0; i < 3; ++i) (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        ImageFlipVertical(&img);
        if (const char* dir = std::getenv("RENDER_TEST_PNG")) ExportImage(img, TextFormat("%s/destruction_%s.png", dir, name));
        return img;
    };
    auto* sub = scene.subsystem<DestructionSubsystem>();
    const entt::entity wall = named(scene, "BrickWall"), glass = named(scene, "GlassPane");
    check(sub && wall != entt::null && glass != entt::null, "the Snow Lab has a breakable wall and glass pane");
    if (!sub || wall == entt::null || glass == entt::null) return;
    sub->configure(settings);
    scene.setSimulating(true);
    for (int i = 0; i < 10; ++i) scene.fixedUpdate(1.0f / 60.0f);
    Image before = shoot("before");

    auto& reg = scene.registry();
    const auto throwAt = [&](Vector3 from, Vector3 v) {
        const entt::entity ball = scene.create("Cannonball");
        reg.get<TransformComponent>(ball).position = from;
        reg.get<TransformComponent>(ball).scale = {0.5f, 0.5f, 0.5f};
        auto& c = reg.emplace<Collider>(ball);
        c.shape = ColliderShape::Sphere;
        reg.emplace<RigidBody>(ball).density = 180.0f;
        scene.fixedUpdate(1.0f / 60.0f);
        scene.physics().setVelocity(reg.get<PhysicsBody>(ball).id, {v.x, v.y, v.z});
    };
    throwAt({-10.3f, 1.1f, 9.5f}, {0, 0, 14});
    throwAt({-6.0f, 1.0f, 10.0f}, {0, 0, 12});
    for (int i = 0; i < 45; ++i) scene.fixedUpdate(1.0f / 60.0f);
    size_t standing = 0, loose = 0;
    for (auto [e, c] : reg.view<const DebrisChunk>().each()) (c.anchored ? standing : loose) += c.pieces.size();
    std::printf("     wall and glass hit: %llu breaks, %zu pieces standing, %zu loose\n", static_cast<unsigned long long>(sub->breaks()), standing, loose);
    check(reg.all_of<Broken>(wall) && reg.all_of<Broken>(glass) && sub->breaks() >= 2, "a cannonball breaks the wall and the pane");
    check(standing > 0 && loose > 0, "the wall breaks where it's hit, its base still stands");
    Image after = shoot("after");
    size_t changed = 0;
    const auto *a = static_cast<const unsigned char*>(before.data), *b = static_cast<const unsigned char*>(after.data);
    for (int i = 0; i < kW * kH; ++i) changed += std::abs(a[i * 4] - b[i * 4]) + std::abs(a[i * 4 + 1] - b[i * 4 + 1]) > 40;
    std::printf("     %zu of %d pixels changed\n", changed, kW * kH);
    check(changed > static_cast<size_t>(kW * kH / 50), "the broken pieces are drawn where the whole was");
    UnloadImage(before), UnloadImage(after);
}

} // namespace

int main() {
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(64, 64, "destruction render tests");
    plugins::manager().setEngineDir(DESTRUCTION_PLUGINS_DIR);
    plugins::manager().load({}, {});
    {
        AssetManager assets(DESTRUCTION_DEMO_ASSETS);
        MaterialLibrary materials(assets);
        snowLab(materials, assets);
    }
    plugins::manager().shutdown();
    CloseWindow();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
