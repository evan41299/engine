// The Terrain plugin with a window: tiles draw (near chunks and far meshes), take shadows and light,
// land in GI's static geometry. ENGINE_TEST_SHOTS=<folder> also saves a picture of every preset.
#include <cstdio>
#include <cstdlib>
#include <string>

#include <raylib.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/core/Application.hpp>
#include <engine/plugin/Plugins.hpp>
#include <engine/project/Project.hpp>
#include <engine/render/MaterialLibrary.hpp>
#include <engine/render/RenderPipeline.hpp>
#include <engine/render/StaticGeometry.hpp>
#include <engine/scene/Scene.hpp>

#include <terrain/TerrainSubsystem.hpp>

using namespace eng;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    if (!ok) ++failures;
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
}

/// Terrain: its tiles draw (near chunks and far meshes), take shadows and light, land in GI's static geometry.
void terrainView(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    scene.world().background = {255, 0, 255, 255}; // anything left magenta isn't ground or sky
    scene.world().sky.timeOfDay = 10.0f;
    TerrainSettings& t = scene.subsystem<TerrainSubsystem>()->settings();
    t.enabled = true;
    t.tilesX = t.tilesZ = 6;
    t.resolution = 128;
    applyTerrainPreset(t, "Alpine Valleys");
    scene.world().partition.cellSize = 256.0f;

    ProjectSettings settings;
    settings.lighting.method = Illumination::CascadedShadows;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    constexpr int kW = 480, kH = 270;
    const float ground = scene.groundHeight(0.0f, 300.0f);
    const Camera3D cam{{0.0f, ground + 60.0f, 300.0f}, {0.0f, ground - 40.0f, -200.0f}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE};
    for (int i = 0; i < 12; ++i) (void)pipeline.render(scene, 1.0f, cam, kW, kH); // meshes build over a few frames
    Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
    const auto* p = static_cast<const unsigned char*>(img.data);
    size_t magenta = 0, white = 0, green = 0;
    for (int i = 0; i < kW * kH; ++i) {
        const unsigned char r = p[i * 4], g = p[i * 4 + 1], b = p[i * 4 + 2];
        magenta += r > 240 && g < 15 && b > 240;
        white += r > 200 && g > 200 && b > 200;
        green += g > r && g > b;
    }
    if (const char* dir = std::getenv("ENGINE_TEST_SHOTS")) {
        Image flipped = ImageCopy(img);
        ImageFlipVertical(&flipped);
        ExportImage(flipped, TextFormat("%s/terrain.png", dir));
        UnloadImage(flipped);
    }
    UnloadImage(img);
    std::printf("     terrain: %zu magenta, %zu snowy, %zu green pixels of %d\n", magenta, white, green, kW * kH);
    check(magenta == 0, "terrain: the ground covers the view (no holes, no missing tiles)");
    check(green > static_cast<size_t>(kW * kH / 20), "terrain: grass in the valleys");
    if (const char* dir = std::getenv("ENGINE_TEST_SHOTS")) // every preset from the air
        for (const TerrainPreset& preset : terrainPresets()) {
            applyTerrainPreset(t, preset.name);
            const float y = scene.groundHeight(0.0f, 700.0f) + 250.0f;
            const Camera3D air{{0.0f, y, 700.0f}, {0.0f, y - 450.0f, -100.0f}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE};
            for (int i = 0; i < 16; ++i) (void)pipeline.render(scene, 1.0f, air, kW, kH);
            Image shot = LoadImageFromTexture(pipeline.render(scene, 1.0f, air, kW, kH));
            ImageFlipVertical(&shot);
            ExportImage(shot, TextFormat("%s/terrain_%s.png", dir, std::string(preset.name).c_str()));
            UnloadImage(shot);
        }
    const auto geometry = collectStaticGeometry(scene, materials);
    check(!geometry.empty() && geometry.back().entity == entt::null && geometry.back().indices.size() > 1000, "terrain: part of GI's static geometry");
    const uint64_t h = staticGeometryHash(scene, materials);
    t.generator.seed += 1;
    check(staticGeometryHash(scene, materials) != h, "terrain: a new seed rebuilds GI's geometry");
}

} // namespace

int main() {
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(64, 64, "terrain render tests");
    plugins::manager().setEngineDir(TERRAIN_PLUGINS_DIR);
    plugins::manager().load({}, {});
    {
        AssetManager assets(defaultAssetRoot());
        MaterialLibrary materials(assets);
        terrainView(assets, materials);
    }
    plugins::manager().shutdown();
    CloseWindow();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
