// GPU-side pieces of the GI preparation, on a real GL context (opens a small window):
// the sky capture GI rays read, and static geometry gathered from real meshes and materials.
// Built with -DENGINE_RENDER_TESTS=ON.
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <chrono>
#include <thread>
#include <vector>

#include <raylib.h>
#include <raymath.h>

#include <rlgl.h>

#include <engine/core/Application.hpp>
#include <engine/core/Jobs.hpp>
#include <engine/render/GlobalIllumination.hpp>
#include <engine/render/MaterialLibrary.hpp>
#include <engine/render/PointLights.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/render/SkyCapture.hpp>
#include <engine/render/StaticGeometry.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>

using namespace eng;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

float lum(Vector3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }

void skyCapture(MaterialLibrary& materials) {
    SkySettings sky;
    sky.timeOfDay = 17.5f; // late afternoon: the sun is low, so its glow marks a side of the horizon
    sky.cloudCover = 0.0f;
    const SkyState state = evaluateSky(sky, 0.0);
    SkyCapture capture(materials);
    check(capture.stale(sky, state) && !capture.valid(), "stale before the first capture");
    check(capture.capture(sky, state, 0.0f) && capture.valid() && capture.version() == 1, "captures six faces");

    const Vector3 up = capture.radiance({0, 1, 0}), down = capture.radiance({0, -1, 0});
    check(lum(up) > 2.0f * lum(down) && up.z > up.x, "up is blue sky, down is the dark ground below the horizon");

    // Orientation: render the same sky through an ordinary camera aimed between faces and compare its
    // pixels with radiance() in the same directions, and with radiance() mirrored left-right.
    SkySettings cloudy = sky;
    cloudy.cloudCover = 0.6f; // clouds and the sun's glow make the picture lopsided enough to catch a mirror
    capture.capture(cloudy, state, 0.0f);
    constexpr int kSize = 48;
    RenderTexture2D rt{};
    rt.id = rlLoadFramebuffer();
    rt.texture = {rlLoadTexture(nullptr, kSize, kSize, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32, 1), kSize, kSize, 1, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32};
    rlFramebufferAttach(rt.id, rt.texture.id, RL_ATTACHMENT_COLOR_CHANNEL0, RL_ATTACHMENT_TEXTURE2D, 0);
    SkyRenderer skyRenderer(materials);
    const Vector3 fwd = Vector3Normalize({state.sunDir.x + 0.6f, 0.25f, state.sunDir.z + 0.7f}); // near the sun, across a face edge
    const Camera3D cam{{0, 0, 0}, fwd, {0, 1, 0}, 70.0f, CAMERA_PERSPECTIVE};
    BeginTextureMode(rt);
    ClearBackground(BLACK);
    BeginMode3D(cam);
    skyRenderer.draw(cam, cloudy, state, 1.0f, 0.0f, true, false);
    EndMode3D();
    EndTextureMode();
    auto* px = static_cast<float*>(rlReadTexturePixels(rt.texture.id, kSize, kSize, rt.texture.format));
    const Vector3 right = Vector3Normalize(Vector3CrossProduct(fwd, {0, 1, 0})), camUp = Vector3CrossProduct(right, fwd);
    const float halfTan = std::tan(35.0f * DEG2RAD);
    double errOk = 0, errMirror = 0;
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            const float u = ((static_cast<float>(x) + 0.5f) / kSize * 2.0f - 1.0f) * halfTan, v = ((static_cast<float>(y) + 0.5f) / kSize * 2.0f - 1.0f) * halfTan;
            const float* p = px + (static_cast<size_t>(y) * kSize + static_cast<size_t>(x)) * 4;
            const float want = lum({p[0], p[1], p[2]});
            errOk += std::abs(lum(capture.radiance(Vector3Add(fwd, Vector3Add(Vector3Scale(right, u), Vector3Scale(camUp, v))))) - want);
            errMirror += std::abs(lum(capture.radiance(Vector3Add(fwd, Vector3Add(Vector3Scale(right, -u), Vector3Scale(camUp, v))))) - want);
        }
    MemFree(px);
    UnloadRenderTexture(rt);
    std::printf("     mean error vs a direct render: %.4f (mirrored: %.4f)\n", errOk / (kSize * kSize), errMirror / (kSize * kSize));
    check(errOk < 0.5 * errMirror, "matches a direct render of the same sky (and not its mirror image)");
    capture.capture(sky, state, 0.0f);
    check(lum(capture.radiance(state.sunDir)) < 10.0f, "no sun disk in the capture (GI adds the sun as a light)");

    // Around the horizon and up over the top: no jumps where faces meet.
    float worst = 0.0f;
    for (const float y : {0.25f, 0.8f, 3.0f}) {
        Vector3 prev = capture.radiance({1, y, 0});
        for (int i = 1; i <= 720; ++i) {
            const float a = static_cast<float>(i) * PI / 360.0f;
            const Vector3 c = capture.radiance({std::cos(a), y, std::sin(a)});
            worst = std::max(worst, std::abs(lum(c) - lum(prev)) / std::max(lum(prev), 1e-3f));
            prev = c;
        }
    }
    check(worst < 0.15f, "continuous across face seams");

    SkyState moved = state;
    moved.sunDir = Vector3RotateByAxisAngle(state.sunDir, {0, 1, 0}, 2.0f * DEG2RAD);
    SkyState nudged = state;
    nudged.sunDir = Vector3RotateByAxisAngle(state.sunDir, {0, 1, 0}, 0.1f * DEG2RAD);
    cloudy.cloudCover = 0.8f;
    check(!capture.stale(sky, state) && !capture.stale(sky, nudged) && capture.stale(sky, moved) && capture.stale(cloudy, state),
          "stale when the sun moves 2 degrees or clouds change, not for 0.1 degrees");

    std::vector<std::thread> threads;
    std::vector<float> results(4);
    for (size_t t = 0; t < 4; ++t)
        threads.emplace_back([&, t] {
            float sum = 0;
            for (int i = 0; i < 20000; ++i) sum += lum(capture.radiance({std::sin(float(i)), std::cos(float(i) * 0.7f), 0.3f}));
            results[t] = sum;
        });
    for (auto& th : threads) th.join();
    check(results[0] == results[1] && results[1] == results[2] && results[2] == results[3], "radiance() from 4 threads at once agrees");
}

void nightAndMoon(MaterialLibrary& materials) {
    SkySettings sky;
    sky.cloudCover = 0.0f;
    sky.month = 6, sky.day = 29, sky.timeOfDay = 23.5f; // full moon, up in the south-east
    const SkyState state = evaluateSky(sky, 0.0);
    const auto envFor = [&](float night, float moon) {
        SkySettings s = sky;
        s.nightBrightness = night, s.moonBrightness = moon;
        return skyEnvironment(Environment{}, state, s);
    };
    const Environment dark = envFor(0, 0), base = envFor(1, 1), bright = envFor(3, 1), noMoon = envFor(1, 0), bigMoon = envFor(1, 3);
    check(state.sunDir.y < -0.2f && state.moonDir.y > 0.1f && state.moonPhase.fraction > 0.95f, "test night has a full moon up");
    check(dark.ambientIntensity == 0.0f && dark.lightIntensity == 0.0f, "night 0, moon 0: pitch black");
    check(base.ambientIntensity > 0.5f && bright.ambientIntensity > base.ambientIntensity, "night sky brightness raises the ambient");
    check(noMoon.lightIntensity == 0.0f && bigMoon.lightIntensity > 2.5f * base.lightIntensity - 1e-4f && base.lightIntensity > 0.5f,
          "moon brightness scales the moonlight");
    check(bigMoon.ambientIntensity > base.ambientIntensity, "a brighter moon lights the sky too");

    SkyCapture capture(materials);
    const auto zenith = [&](float night, float moon) {
        SkySettings s = sky;
        s.nightBrightness = night, s.moonBrightness = moon;
        capture.capture(s, state, 0.0f);
        return lum(capture.radiance({0, 1, 0}));
    };
    const float z0 = zenith(0, 0), z1 = zenith(1, 1), z3 = zenith(3, 0), z1NoMoon = zenith(1, 0), zMoon = zenith(1, 3);
    std::printf("     night zenith: %.4f (off) %.4f (default) %.4f (no moon) %.4f (no moon, night 3) %.4f (moon 3)\n", z0, z1, z1NoMoon, z3, zMoon);
    check(z0 < 0.25f * z1 && z3 > 2.5f * z1NoMoon && z1 > 1.5f * z1NoMoon && zMoon > 1.5f * z1, "night sky glow follows both settings");
    SkySettings changed = sky;
    changed.moonBrightness = 2.0f;
    check(capture.stale(changed, state), "changing moon brightness asks for a new capture");
}

void staticGeometry(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    const entt::entity wall = scene.create("Wall");
    auto& reg = scene.registry();
    reg.get<TransformComponent>(wall).position = {3, 0, 0};
    reg.get<TransformComponent>(wall).scale = {2, 1, 1};
    reg.emplace<MeshRenderer>(wall, assets.model("builtin:cube"), Color{255, 0, 0, 255}, std::string{}, true);
    const entt::entity crate = scene.create("Crate");
    reg.emplace<MeshRenderer>(crate, assets.model("builtin:cube"), WHITE, std::string{}, false);

    const auto meshes = collectStaticGeometry(scene, materials);
    check(meshes.size() == 1 && meshes[0].entity == wall && meshes[0].indices.size() == 36, "only static meshes: the cube's 12 triangles");
    if (meshes.size() == 1) {
        float maxX = -1e9f;
        for (const Vector3& v : meshes[0].vertices) maxX = std::max(maxX, v.x);
        check(std::abs(maxX - 4.0f) < 1e-4f, "vertices in world space (scaled and moved)");
        const auto& s = meshes[0].surface;
        check(s.albedo[0] > 0.1f && s.albedo[1] < 1e-4f, "MasterLit's grey, tinted red");
    }

    const uint64_t h0 = staticGeometryHash(scene, materials);
    check(h0 == staticGeometryHash(scene, materials), "hash is stable");
    reg.get<TransformComponent>(crate).position.x += 1.0f;
    check(h0 == staticGeometryHash(scene, materials), "moving a dynamic mesh doesn't change it");
    reg.get<TransformComponent>(wall).position.x += 0.01f;
    const uint64_t h1 = staticGeometryHash(scene, materials);
    check(h1 != h0, "moving a static mesh does");
    reg.get<MeshRenderer>(wall).tint = GREEN;
    const uint64_t h2 = staticGeometryHash(scene, materials);
    check(h2 != h1, "retinting does");
    reg.get<MeshRenderer>(wall).material = "materials/Lava.mat.json";
    const uint64_t h3 = staticGeometryHash(scene, materials);
    const auto lava = collectStaticGeometry(scene, materials);
    check(h3 != h2 && lava.size() == 1 && lava[0].surface.emissiveStrength > 1.0f && !lava[0].surface.tinted,
          "a lava material glows for GI and ignores the tint (its multiplyTint is off)");
    reg.get<MeshRenderer>(wall).isStatic = false;
    check(staticGeometryHash(scene, materials) != h3 && collectStaticGeometry(scene, materials).empty(), "no longer static: gone");
}

/// GI on the real Courtyard level: sky light reaches the shaded court, the covered walkways get
/// less of it, the glowing props light the dark spots, and probes re-light on the workers.
void courtyardGI(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    if (!scene_io::load(scene, assets.path("scenes/Courtyard.scene.json"))) {
        check(false, "Courtyard level loads");
        return;
    }
    Jobs jobs;
    jobs.start(2);
    GlobalIllumination::setDefaultJobs(&jobs);
    {
        GlobalIllumination gi(materials);
        EmitterLights emitters(materials);
        const auto& lights = emitters.collect(scene, 6.0f);
        bool bright = true;
        for (const PointLight& l : lights) bright &= std::max({l.color.x, l.color.y, l.color.z}) > 0.1f && l.radius > 0.1f;
        std::printf("     %zu point lights from the moving orbs\n", lights.size());
        // The level has 8 orbs and a dozen static glowing props (crystals, lanterns...): only the orbs count.
        check(lights.size() == 8 && bright, "the Courtyard's 8 moving orbs are point lights; static glowing props are not");
        GlobalIlluminationSettings settings;
        settings.enabled = true;
        gi.configure(settings);
        const SkyState state = evaluateSky(scene.world().sky, 0.0);
        const Environment env = skyEnvironment(scene.world().environment, state, scene.world().sky);
        const Vector3 eye{0, 1.7f, 4};
        double mainMs = 0;
        for (int frame = 0; frame < 120; ++frame) {
            const double t0 = GetTime();
            gi.update(scene, env, &state, scene.world().sky, eye, emitters.collect(scene, 6.0f), 6.0f);
            if (frame >= 60) mainMs += (GetTime() - t0) * 1000.0;
            std::this_thread::sleep_for(std::chrono::milliseconds(4)); // the rest of a frame: the workers' window
        }
        std::printf("     main thread: %.3f ms per frame in update() (steady state)\n", mainMs / 60);
        check(mainMs / 60 < 2.0, "GI costs the main thread under 2 ms a frame (the probes re-light on the workers)");
        const auto st = gi.stats();
        std::printf("     %zu triangles, %d probes re-lit in the last update, %d dirty, %.1f ms on %u threads, frame active %d\n", st.triangles,
                    st.probes, st.dirty, st.totalMs, st.threads, gi.frame().active() ? 1 : 0);
        check(st.triangles > 1500 && gi.frame().active(), "courtyard: static geometry in the ray scene, probes on the GPU");
        const auto& grid = gi.worker()->grid();
        const auto E = [&](Vector3 p, Vector3 n) { const auto c = grid.sampleIrradiance({p.x, p.y, p.z}, {n.x, n.y, n.z}); return lum({c.r, c.g, c.b}); };
        const Vector3 up{0, 1, 0};
        const float court = E({-4, 0.1f, 2}, up), sunny = E({4, 0.1f, 2}, up), walkway = E({-7.5f, 0.1f, 2}, up);
        const Vector3 skyLin = {material::toLinear(env.ambientSky.r / 255.0f) * env.ambientIntensity, 0, 0};
        std::printf("     irradiance: court %.3f, sunny court %.3f, walkway %.3f (plain ambient would give %.3f)\n", court, sunny, walkway,
                    PI * lum({material::toLinear(env.ambientSky.r / 255.0f), material::toLinear(env.ambientSky.g / 255.0f),
                              material::toLinear(env.ambientSky.b / 255.0f)}) * env.ambientIntensity);
        (void)skyLin;
        check(court > 0.1f && sunny > court && walkway < 0.5f * court && walkway > 0.0f,
              "open court gets sky light, the covered walkway much less (but not none)");
        int valid = 0, total = 0;
        for (const auto& level : grid.clipmap.levels)
            for (const auto& p : level.probes) valid += p.valid ? 1 : 0, ++total;
        std::printf("     probes valid %d / %d\n", valid, total);
    }
    GlobalIllumination::setDefaultJobs(nullptr);
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(64, 64, "render tests");
    {
        AssetManager assets(defaultAssetRoot());
        MaterialLibrary materials(assets);
        skyCapture(materials);
        nightAndMoon(materials);
        staticGeometry(assets, materials);
        courtyardGI(assets, materials);
    }
    CloseWindow();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
