// GPU-side pieces of the GI preparation, on a real GL context (opens a small window):
// the sky capture GI rays read, and static geometry gathered from real meshes and materials.
// Built with -DENGINE_RENDER_TESTS=ON.
#include <cmath>
#include "engine/gfx/Gfx.hpp"
#include "engine/render/Clouds.hpp"
#include "engine/scene/Spline.hpp"
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <thread>
#include <set>
#include <vector>
#include <filesystem>
#include <fstream>

#include <raylib.h>
#include <raymath.h>


#include <engine/anim/Animator.hpp>
#include <engine/core/Application.hpp>
#include <engine/core/Jobs.hpp>
#include <engine/render/GlobalIllumination.hpp>
#include <engine/project/Project.hpp>
#include <engine/render/GameView.hpp>
#include <engine/render/MaterialLibrary.hpp>
#include <engine/render/PostChain.hpp>
#include <engine/render/SceneRenderer.hpp>
#include <engine/render/ViewBuffers.hpp>
#include <engine/render/ShaderBuild.hpp>
#include <engine/render/PointLights.hpp>
#include <engine/scene/CameraLens.hpp>
#include <engine/core/Log.hpp>
#include <engine/render/BlobShadows.hpp>
#include <engine/render/Reflections.hpp>
#include <engine/render/Lods.hpp>
#include <engine/render/ViewMode.hpp>
#include <engine/debug/DebugDraw.hpp>
#include <engine/assets/AssetManager.hpp>
#include <engine/render/RenderPipeline.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/render/SkyCapture.hpp>
#include <engine/render/StaticGeometry.hpp>
#include <engine/scene/Components.hpp>
#include <engine/render/ShaderWarmup.hpp>
#include <engine/scene/Particles.hpp>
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
    rt.id = gfx::createFramebuffer();
    rt.texture = {gfx::createTexture(nullptr, kSize, kSize, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32, 1), kSize, kSize, 1, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32};
    gfx::attach(rt.id, rt.texture.id, 0);
    SkyRenderer skyRenderer(materials);
    const Vector3 fwd = Vector3Normalize({state.sunDir.x + 0.6f, 0.25f, state.sunDir.z + 0.7f}); // near the sun, across a face edge
    const Camera3D cam{{0, 0, 0}, fwd, {0, 1, 0}, 70.0f, CAMERA_PERSPECTIVE};
    BeginTextureMode(rt);
    ClearBackground(BLACK);
    BeginMode3D(cam);
    skyRenderer.draw(cam, cloudy, state, 1.0f, 0.0f, true, false);
    EndMode3D();
    EndTextureMode();
    auto* px = static_cast<float*>(gfx::readPixels(rt.texture.id, kSize, kSize, rt.texture.format));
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
        for (int n = 0; n < 400 && (n < 2 || gi.stats().dirty > 0); ++n) { // let it catch up (update() doesn't wait for the workers)
            gi.waitForUpdate();
            gi.update(scene, env, &state, scene.world().sky, eye, emitters.collect(scene, 6.0f), 6.0f);
        }
        gi.waitForUpdate();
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
        { // fine vs coarse level at the same points (both cover them): they should agree
            const auto only = [&](size_t level) {
                SwagGI::ProbeGrid g = grid;
                g.clipmap.levels = {grid.clipmap.levels[level]};
                g.cfg.clipmapLevels = 1;
                return g;
            };
            const SwagGI::ProbeGrid fine = only(0), coarse = only(1);
            const auto lumOf = [](SwagGI::RGB c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; };
            const SwagGI::ClipMapLevel& l0 = grid.clipmap.levels[0];
            std::vector<float> ratios;
            double sumF = 0, sumC = 0;
            for (int ix = 1; ix < l0.dimX - 1; ++ix)
                for (int iz = 1; iz < l0.dimZ - 1; ++iz)
                    for (const Vector3 n : {Vector3{0, 1, 0}, Vector3{1, 0, 0}, Vector3{-1, 0, 0}, Vector3{0, 0, 1}}) {
                        const SwagGI::Vec3 p{(l0.baseX + ix + 0.5f) * l0.spacing, 0.3f, (l0.baseZ + iz + 0.5f) * l0.spacing};
                        const float f = lumOf(fine.sampleIrradiance(p, {n.x, n.y, n.z})), c = lumOf(coarse.sampleIrradiance(p, {n.x, n.y, n.z}));
                        if (f > 0.02f) ratios.push_back(c / f), sumF += f, sumC += c;
                    }
            std::ranges::sort(ratios);
            std::printf("     coarse/fine at %zu points: mean of sums %.2f, median %.2f, p10 %.2f, p90 %.2f\n", ratios.size(), sumC / sumF,
                        ratios[ratios.size() / 2], ratios[ratios.size() / 10], ratios[ratios.size() * 9 / 10]);
        }
        int valid = 0, total = 0;
        for (const auto& level : grid.clipmap.levels)
            for (const auto& p : level.probes) valid += p.valid ? 1 : 0, ++total;
        std::printf("     probes valid %d / %d\n", valid, total);
    }
    GlobalIllumination::setDefaultJobs(nullptr);
}

/// Evaluates the GI lookup GLSL (gi.glsl's giIrradiance, or SwaGI's own swaggiIndirectIrradiance) at
/// points on the GPU, through the real shader include chain.
class GIProbeHarness {
public:
    explicit GIProbeHarness(MaterialLibrary& materials) {
        const std::string fs = R"(#version 330
#include "engine:shaders/include/gi.glsl"
uniform sampler2D points;  // row 0: positions, row 1: normals
uniform int useSwaggiBlend;
out vec4 finalColor;
void main() {
    int i = int(gl_FragCoord.x);
    vec3 p = texelFetch(points, ivec2(i, 0), 0).xyz, n = texelFetch(points, ivec2(i, 1), 0).xyz;
    vec3 E = useSwaggiBlend != 0 ? swaggiIndirectIrradiance(p, n) * giIntensity : giIrradiance(p, n, vec3(1.0));
    finalColor = vec4(E, 1.0);
})";
        const shader::Reader read = [&](const std::string& k) -> std::optional<std::string> { return k == "test:gi.fs" ? std::optional(fs) : materials.read(k); };
        const auto built = shader::preprocess("test:gi.fs", read, shader::native());
        shader_ = gfx::loadProgram(nullptr, built.code.c_str());
        ok_ = built.problems.empty() && shader_.id && !gfx::isDefault(shader_);
    }
    ~GIProbeHarness() {
        if (ok_) gfx::unloadProgram(shader_);
    }
    [[nodiscard]] bool ok() const { return ok_; }

    std::vector<float> eval(const GIFrame& gi, const std::vector<Vector3>& pos, const std::vector<Vector3>& normals, bool swaggiBlend) {
        const int n = static_cast<int>(pos.size());
        std::vector<float> data(static_cast<size_t>(n) * 2 * 4);
        for (int i = 0; i < n; ++i) {
            const auto put = [&](int row, Vector3 v) {
                float* t = &data[(static_cast<size_t>(row) * static_cast<size_t>(n) + static_cast<size_t>(i)) * 4];
                t[0] = v.x, t[1] = v.y, t[2] = v.z, t[3] = 1;
            };
            put(0, pos[static_cast<size_t>(i)]);
            put(1, normals[static_cast<size_t>(i)]);
        }
        const unsigned tex = gfx::createTexture(data.data(), n, 2, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32, 1);
        RenderTexture2D out{};
        out.id = gfx::createFramebuffer();
        out.texture = {gfx::createTexture(nullptr, n, 1, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32, 1), n, 1, 1, PIXELFORMAT_UNCOMPRESSED_R32G32B32A32};
        gfx::attach(out.id, out.texture.id, 0);
        const auto at = [&](const char* name) { return gfx::uniformLocation(shader_, name); };
        const int pointsUnit = 1, atlasUnit = 12, blend = swaggiBlend ? 1 : 0;
        gfx::setUniform(shader_, at("points"), &pointsUnit, gfx::Uniform::Int);
        gfx::setUniform(shader_, at("swaggiAtlas"), &atlasUnit, gfx::Uniform::Int);
        gfx::setUniform(shader_, at("useSwaggiBlend"), &blend, gfx::Uniform::Int);
        gfx::setUniform(shader_, at("giIntensity"), &gi.intensity, gfx::Uniform::Float);
        gfx::setUniform(shader_, at("giFocus"), gi.focus.data(), gfx::Uniform::Vec3);
        gfx::setUniform(shader_, at("swaggiLevelCount"), &gi.levels.count, gfx::Uniform::Int);
        gfx::setUniform(shader_, at("swaggiProbeDim"), gi.levels.dim, gfx::Uniform::IVec3);
        gfx::setUniform(shader_, at("swaggiLevelSpacing"), gi.levels.spacing, gfx::Uniform::Float, SwagGI::MAX_GPU_LEVELS);
        gfx::setUniform(shader_, at("swaggiLevelBase"), gi.levels.base, gfx::Uniform::IVec3, SwagGI::MAX_GPU_LEVELS);
        gfx::setUniform(shader_, at("swaggiLatticeOffset"), &gi.levels.offset, gfx::Uniform::Float);
        gfx::setUniform(shader_, at("swaggiLevelFade"), &gi.levels.fade, gfx::Uniform::Float);
        gfx::setUniform(shader_, at("swaggiNormalBias"), &gi.normalBias, gfx::Uniform::Float);
        gfx::setUniform(shader_, at("swaggiVisMargin"), &gi.visMargin, gfx::Uniform::Float);
        BeginTextureMode(out);
        gfx::setBlending(false);
        gfx::bindTexture(pointsUnit, tex);
        gfx::bindTexture(atlasUnit, gi.texture);
        BeginShaderMode(shader_);
        DrawRectangle(0, 0, n, 1, WHITE);
        EndShaderMode();
        gfx::setBlending(true);
        EndTextureMode();
        auto* px = static_cast<float*>(gfx::readPixels(out.texture.id, n, 1, out.texture.format));
        std::vector<float> result;
        for (int i = 0; i < n; ++i) result.push_back(lum({px[i * 4], px[i * 4 + 1], px[i * 4 + 2]}));
        MemFree(px);
        UnloadRenderTexture(out);
        gfx::destroyTexture(tex);
        return result;
    }

private:
    Shader shader_{};
    bool ok_ = false;
};

/// The GI lookup's level blend on the GPU: distant surfaces don't change when only the fine level
/// scrolls (they flickered), and surfaces brighten/darken little as the fine level takes them over.
void giLevelBlend(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    if (!scene_io::load(scene, assets.path("scenes/Courtyard.scene.json"))) return;
    GIProbeHarness harness(materials);
    check(harness.ok(), "GI lookup GLSL builds standalone (test harness)");
    if (!harness.ok()) return;
    GlobalIllumination gi(materials);
    GlobalIlluminationSettings settings;
    settings.enabled = true;
    settings.dynamicEmitters = false;
    settings.smoothing = 0.0f; // compare settled light, not light still easing in
    gi.configure(settings);
    const SkyState state = evaluateSky(scene.world().sky, 0.0);
    const Environment env = skyEnvironment(scene.world().environment, state, scene.world().sky);
    const auto settle = [&](Vector3 eye) { // until every probe is lit and its bounces have died down
        for (int f = 0; f < 600 && (f < 3 || gi.stats().dirty > 0); ++f) gi.update(scene, env, &state, scene.world().sky, eye, {}, 6.0f);
        gi.update(scene, env, &state, scene.world().sky, eye, {}, 6.0f); // uploads the last of it
    };

    // Far flicker: points 9+ m from the camera; the camera moves one fine cell along x without the coarse window moving.
    std::vector<Vector3> far, up;
    for (int i = 0; i < 24; ++i) far.push_back({-4.5f + static_cast<float>(i % 6) * 1.7f, 0.06f + static_cast<float>(i / 12) * 2.0f, -11.0f + static_cast<float>((i / 6) % 2) * 0.9f});
    up.assign(far.size(), {0, 1, 0});
    float worstNew = 0, worstOld = 0;
    for (const float x0 : {0.05f, 0.85f}) {
        settle({x0, 1.7f, 2.0f});
        const auto baseNew = harness.eval(gi.frame(), far, up, false), baseOld = harness.eval(gi.frame(), far, up, true);
        const int coarseBase = gi.worker()->grid().clipmap.levels[1].baseX;
        settle({x0 + 0.8f, 1.7f, 2.0f});
        if (gi.worker()->grid().clipmap.levels[1].baseX != coarseBase) continue; // the coarse window moved too: not this test
        const auto nextNew = harness.eval(gi.frame(), far, up, false), nextOld = harness.eval(gi.frame(), far, up, true);
        for (size_t i = 0; i < far.size(); ++i) {
            worstNew = std::max(worstNew, std::abs(nextNew[i] - baseNew[i]) / std::max(baseNew[i], 1e-3f));
            worstOld = std::max(worstOld, std::abs(nextOld[i] - baseOld[i]) / std::max(baseOld[i], 1e-3f));
        }
    }
    std::printf("     far points when only the fine level scrolls: worst change %.1f%% (SwaGI's blend: %.1f%%)\n", worstNew * 100, worstOld * 100);
    check(worstNew < 0.01, "distant GI doesn't move when the camera moves a fine cell (no far flicker)");

    // Walking up to things in 10 cm steps (about a frame's movement): the biggest step-to-step change at
    // points the fine level takes over. A pop is one step carrying most of the change.
    std::vector<Vector3> targets{{-4.0f, 0.06f, -6.0f}, {4.0f, 0.06f, -6.0f}, {-5.65f, 1.5f, -6.5f}, {5.65f, 1.5f, -5.5f}, {0.0f, 0.06f, -8.0f}};
    std::vector<Vector3> normals{{0, 1, 0}, {0, 1, 0}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}};
    float jumpNew = 0, jumpOld = 0;
    std::vector<float> prevNew, prevOld;
    settle({0, 1.7f, 8.0f});
    for (int step = 0; step <= 80; ++step) {
        for (int f = 0; f < 6; ++f) gi.update(scene, env, &state, scene.world().sky, {0, 1.7f, 8.0f - static_cast<float>(step) * 0.1f}, {}, 6.0f);
        const auto eNew = harness.eval(gi.frame(), targets, normals, false), eOld = harness.eval(gi.frame(), targets, normals, true);
        for (size_t i = 0; step > 0 && i < targets.size(); ++i) {
            jumpNew = std::max(jumpNew, std::abs(eNew[i] - prevNew[i]) / std::max(prevNew[i], 1e-3f));
            jumpOld = std::max(jumpOld, std::abs(eOld[i] - prevOld[i]) / std::max(prevOld[i], 1e-3f));
        }
        prevNew = eNew, prevOld = eOld;
    }
    std::printf("     walking up (10 cm steps): biggest step at a point %.1f%% (SwaGI's window-edge blend: %.1f%%)\n", jumpNew * 100, jumpOld * 100);
    check(jumpNew < 0.5f * jumpOld, "surfaces fade into the fine level smoothly as you walk up (no brightness pop)");
}

/// Contact shadows on the Courtyard through the real passes: the prepass into a G-buffer, then SwaGI's
/// GTAO and blur through our adapter. Floor right against the fountain's base is darker than open floor.
void contactShadows(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    if (!scene_io::load(scene, assets.path("scenes/Courtyard.scene.json"))) return;
    constexpr int kW = 320, kH = 180;
    RenderTexture2D target = makeTarget(kW, kH, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8, true);
    ViewBuffers buffers(materials);
    SceneRenderer renderer(materials);
    LightingSettings lighting;
    lighting.contactShadows.enabled = true;
    renderer.setLighting(lighting);
    const Camera3D cam{{0, 1.7f, 6}, {0, 0.2f, 0}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE};
    check(target.id && buffers.ensure(kW, kH, target.depth.id), "G-buffer shares the scene target's depth");
    renderer.prepare(scene, 1.0f, cam, static_cast<float>(kW) / kH);
    BeginTextureMode(buffers.gbuffer());
    ClearBackground({128, 255, 128, 0});
    BeginMode3D(cam);
    renderer.drawPrepass(cam);
    EndMode3D();
    EndTextureMode();
    const bool ran = buffers.resolveContactShadows(lighting.contactShadows, renderer.prepassView(), renderer.prepassProjection());
    check(ran && buffers.aoFrame().active(), "contact shadow passes build and run (SwaGI's GTAO + blur on our G-buffer)");
    if (ran) {
        // Read at the AO texture's own size: at half resolution it's a quarter of the view (reading it as
        // full size leaves three quarters of the buffer uninitialized, which made this check flaky).
        const int scale = buffers.aoFrame().scale, w = kW / scale, h = kH / scale;
        auto* px = static_cast<unsigned char*>(gfx::readPixels(buffers.aoFrame().texture, w, h, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8));
        const auto aoAt = [&](Vector3 world) {
            const Vector2 s = GetWorldToScreenEx(world, cam, kW, kH);
            const int x = static_cast<int>(s.x) / scale, y = h - 1 - static_cast<int>(s.y) / scale; // texture rows count from the bottom
            return x < 0 || y < 0 || x >= w || y >= h ? -1.0f : px[(y * w + x) * 4] / 255.0f;
        };
        const float crease = aoAt({0, 0.06f, 1.68f}), open = aoAt({0.0f, 0.06f, 3.5f});
        MemFree(px);
        std::printf("     AO: floor against the fountain base %.2f, open floor %.2f\n", crease, open);
        check(crease >= 0 && open > 0.85f && crease < open - 0.1f, "contact shadows darken creases, not open ground");
    }
    freeTarget(target);
}

} // namespace

/// Split-screen GI: players close together share one GI centred between them; apart, one each,
/// centred on each; back together, one again.
void sharedGI(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    if (!scene_io::load(scene, assets.path("scenes/Courtyard.scene.json"))) return;
    const auto camera = [&](Vector3 at, PlayerId owner) {
        const entt::entity e = scene.create("Cam");
        scene.registry().get<TransformComponent>(e).position = at;
        scene.registry().emplace<CameraComponent>(e, CameraComponent{60, true});
        scene.registry().emplace<Owner>(e, owner);
        return e;
    };
    camera({-2, 1.7f, 4}, 0);
    const entt::entity walker = camera({2, 1.7f, 2}, 1);
    Jobs jobs;
    jobs.start(2);
    GlobalIllumination::setDefaultJobs(&jobs);
    {
        ProjectSettings settings;
        settings.lighting.gi.enabled = true;
        settings.resolution.scale = 0.5f;
        GameView shared(materials), plain(materials);
        shared.configure(settings);
        settings.splitScreenGI = false;
        plain.configure(settings);
        constexpr int kW = 256, kH = 128;
        double giMs = 0;
        for (int frame = 0; frame < 90; ++frame) {
            const double t0 = GetTime();
            shared.render(scene, 1.0f, kW, kH, 2);
            if (frame >= 60) giMs += (GetTime() - t0) * 1000.0;
            std::this_thread::sleep_for(std::chrono::milliseconds(4)); // the workers' window
        }
        const GlobalIllumination* gi = shared.viewGI(0);
        check(gi && gi == shared.viewGI(1) && shared.giGroupCount() == 1 && gi->frame().active(),
              "players close together share one GI, and it has probes on the GPU");
        if (gi) {
            const auto f = gi->frame().focus;
            std::printf("     shared GI centred at (%.2f, %.2f, %.2f); players at x = -2 and 2\n", f[0], f[1], f[2]);
            check(std::abs(f[0]) < 0.6f && std::abs(f[2] - 3.0f) < 0.6f, "shared GI is centred between the players");
        }
        // Per pixel: GI brightens some places and darkens others, so whole-view averages can cancel out.
        // Both images are stored upside down; side by side, view two spans the full height, so its
        // rectangle covers the same pixels either way. Against a noise floor: two renders without GI.
        const Rectangle second = shared.views()[1].rect;
        const auto viewDiff = [&](const Texture2D& ta, const Texture2D& tb) {
            Image a = LoadImageFromTexture(ta);
            Image b = LoadImageFromTexture(tb);
            const auto* pa = static_cast<const unsigned char*>(a.data);
            const auto* pb = static_cast<const unsigned char*>(b.data);
            double diff = 0;
            for (int y = static_cast<int>(second.y); y < static_cast<int>(second.y + second.height); ++y)
                for (int x = static_cast<int>(second.x); x < static_cast<int>(second.x + second.width); ++x)
                    for (int c = 0; c < 3; ++c) diff += std::abs(pa[(y * kW + x) * 4 + c] - pb[(y * kW + x) * 4 + c]);
            UnloadImage(a);
            UnloadImage(b);
            return diff / (second.width * second.height * 3);
        };
        GameView plain2(materials);
        plain2.configure(settings);
        const double gi2 = viewDiff(shared.render(scene, 1.0f, kW, kH, 2), plain.render(scene, 1.0f, kW, kH, 2));
        const double noise = viewDiff(plain2.render(scene, 1.0f, kW, kH, 2), plain.render(scene, 1.0f, kW, kH, 2));
        std::printf("     player two's view: %.2f levels per channel different with shared GI (two renders without: %.2f)\n", gi2, noise);
        check(gi2 > 4.0 * noise + 1.0, "player two's view draws with the GI player one's view updates");
        // Player two walks off to the far side of the courtyard: a GI each, centred on each.
        scene.registry().get<TransformComponent>(walker).position = {16, 1.7f, 2};
        for (int frame = 0; frame < 90; ++frame) {
            shared.render(scene, 1.0f, kW, kH, 2);
            std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
        const GlobalIllumination *g1 = shared.viewGI(0), *g2 = shared.viewGI(1);
        check(shared.giGroupCount() == 2 && g1 && g2 && g1 != g2 && g2->frame().active(), "players far apart get a GI each");
        if (g1 && g2) {
            const auto f1 = g1->frame().focus, f2 = g2->frame().focus;
            std::printf("     apart: GIs centred at x = %.2f and %.2f (players at -2 and 16)\n", f1[0], f2[0]);
            check(std::abs(f1[0] + 2) < 0.6f && std::abs(f2[0] - 16) < 0.6f, "...each centred on its own player");
        }
        scene.registry().get<TransformComponent>(walker).position = {0, 1.7f, 3};
        shared.render(scene, 1.0f, kW, kH, 2);
        check(shared.giGroupCount() == 1 && shared.viewGI(0) == shared.viewGI(1), "back together: one GI again");

        shared.render(scene, 1.0f, kW, kH, 1);
        check(shared.viewGI(0) == nullptr && shared.giGroupCount() == 0, "one view: its own GI, following its own camera (the single-player path)");
        std::printf("     two views with shared GI: %.1f ms a frame on the main thread\n", giMs / 30);
    }
    GlobalIllumination::setDefaultJobs(nullptr);
}

/// Split screen: MeshRenderer::visibleTo shows a mesh to its owner only, or to everyone else.
void perPlayerVisibility(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    for (const PlayerId p : {PlayerId{0}, PlayerId{1}}) { // both players look at the same spot
        const entt::entity cam = scene.create("Cam");
        scene.registry().get<TransformComponent>(cam).position = {0, 0, 4};
        scene.registry().emplace<CameraComponent>(cam, CameraComponent{60, true});
        scene.registry().emplace<Owner>(cam, p);
    }
    const entt::entity marker = scene.create("Marker");
    auto& mr = scene.registry().emplace<MeshRenderer>(marker, MeshRenderer{assets.model("builtin:cube"), RED, {}, false, Visibility::Owner});
    scene.registry().emplace<Owner>(marker, PlayerId{1});
    ProjectSettings settings;
    settings.post.enabled = false;
    GameView view(materials);
    view.configure(settings);
    constexpr int kW = 128, kH = 64;
    const auto centreRed = [&](size_t v) {
        Image img = LoadImageFromTexture(view.render(scene, 1.0f, kW, kH, 2));
        const Rectangle r = view.views()[v].rect;
        const int x = static_cast<int>(r.x + r.width / 2), y = static_cast<int>(r.y + r.height / 2);
        const auto* px = static_cast<const unsigned char*>(img.data) + (y * kW + x) * 4;
        const bool red = px[0] > 60 && px[0] > px[1] + 30;
        UnloadImage(img);
        return red;
    };
    check(centreRed(1) && !centreRed(0), "Owner only: player two sees their marker, player one doesn't");
    mr.visibleTo = Visibility::Others;
    check(centreRed(0) && !centreRed(1), "Others only: everyone but its owner sees it (your own first-person body)");
    mr.visibleTo = Visibility::Everyone;
    check(centreRed(0) && centreRed(1), "Everyone: both views");
}

/// Planar reflections: the clipping math, a glowing ball showing up mirrored in a polished floor,
/// smaller reflections for farther planes, and the distance and plane budget.
void planarReflections(AssetManager& assets, MaterialLibrary& materials) {
    // ---- math ----
    const Plane ground{{0, 1, 0}, 0};
    const Camera3D eye{{0, 2, 5}, {0, 0, 0}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE};
    const Camera3D m = mirrorCamera(eye, ground);
    check(Vector3Equals(m.position, Vector3{0, -2, 5}) && Vector3Equals(m.up, Vector3{0, -1, 0}), "the mirrored camera sits under the plane");
    const Matrix v = MatrixLookAt(m.position, m.target, m.up), p = MatrixPerspective(60 * DEG2RAD, 1.6, 0.01, 1000);
    const Matrix po = obliqueProjection(p, planeInView(ground, v));
    const auto clip = [](const Matrix& mat, Vector3 x) {
        const Vector4 h{x.x, x.y, x.z, 1};
        return Vector4{mat.m0 * h.x + mat.m4 * h.y + mat.m8 * h.z + mat.m12, mat.m1 * h.x + mat.m5 * h.y + mat.m9 * h.z + mat.m13,
                       mat.m2 * h.x + mat.m6 * h.y + mat.m10 * h.z + mat.m14, mat.m3 * h.x + mat.m7 * h.y + mat.m11 * h.z + mat.m15};
    };
    const Vector4 above = clip(MatrixMultiply(v, po), {0.3f, 1, -1}), under = clip(MatrixMultiply(v, po), {0, -1, 2.5f});
    const Vector4 plain = clip(MatrixMultiply(v, p), {0.3f, 1, -1});
    check(above.z >= -above.w && above.z <= above.w && under.z < -under.w, "the oblique near plane keeps what's above the mirror and cuts what's under it");
    check(std::abs(above.x - plain.x) < 1e-4f && std::abs(above.y - plain.y) < 1e-4f && std::abs(above.w - plain.w) < 1e-4f,
          "...without moving anything on screen");
    check(reflectionLevel(3, 8) == 0 && reflectionLevel(20, 8) == 1 && reflectionLevel(40, 8) == 2 && reflectionLevel(500, 8) == 2,
          "reflections halve with each doubling of distance, down to a quarter");
    check(reflectionLevel(15.5f, 8, 0) == 0 && reflectionLevel(15.5f, 8, -1) == 0 && reflectionLevel(17.5f, 8, 0) == 1 && reflectionLevel(15.0f, 8, 1) == 1,
          "...with a margin, so a plane at the boundary doesn't flip size every frame");

    // ---- a glowing ball over a polished floor ----
    {
        Scene scene(assets);
        const entt::entity floor = scene.create("Floor");
        scene.registry().get<TransformComponent>(floor).position = {0, -0.05f, 0};
        scene.registry().get<TransformComponent>(floor).scale = {40, 0.1f, 40};
        scene.registry().emplace<MeshRenderer>(floor, MeshRenderer{assets.model("builtin:cube"), WHITE, "materials/PolishedTiles.mat.json", false});
        scene.registry().emplace<PlanarReflection>(floor);
        const entt::entity ball = scene.create("Ball");
        scene.registry().get<TransformComponent>(ball).position = {0, 1.5f, 0};
        scene.registry().emplace<MeshRenderer>(ball, MeshRenderer{assets.model("builtin:sphere"), WHITE, "materials/GlowAmber.mat.json", false});
        ProjectSettings settings;
        settings.post.enabled = false;
        settings.lighting.reflections.enabled = true;
        RenderPipeline pipeline(materials);
        constexpr int kW = 320, kH = 180;
        const Camera3D cam{{0, 1, 6}, {0, 0, 0}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE};
        const Vector2 at = GetWorldToScreenEx({0, -1.5f, 0}, cam, kW, kH); // where the ball's mirror image shows on the floor
        const auto pixel = [&](bool on) {
            settings.lighting.reflections.enabled = on;
            pipeline.configure(settings);
            Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
            const int x = static_cast<int>(at.x), y = kH - 1 - static_cast<int>(at.y); // texture rows count from the bottom
            const auto* px = static_cast<const unsigned char*>(img.data) + (y * kW + x) * 4;
            const Color c{px[0], px[1], px[2], 255};
            UnloadImage(img);
            return c;
        };
        const Color off = pixel(false);
        (void)pixel(true); // targets made (their creation logs)
        Color on;
        {
            const log::Capture quiet;
            SetTraceLogLevel(LOG_INFO); // what the editor logs at (the tests run at WARNING)
            on = pixel(true);
            SetTraceLogLevel(LOG_WARNING);
            check(std::ranges::none_of(quiet.messages(), [](const std::string& msg) { return msg.find("ipmaps") != std::string::npos; }),
                  "regenerating reflection mips every frame doesn't log every frame");
        }
        const auto& stats = pipeline.stats().scene;
        std::printf("     floor under the ball's mirror image: off %d,%d,%d  on %d,%d,%d (%u reflection, %u draws)\n", off.r, off.g, off.b, on.r,
                    on.g, on.b, stats.reflections, stats.reflectionDrawCalls);
        check(stats.reflections == 1 && stats.reflectionDrawCalls >= 1, "the floor gets a reflection, and the floor itself isn't drawn into it");
        check(on.r > off.r + 25 && on.r > on.b + 20, "the glowing ball shows up mirrored in the floor");
        // Under the floor, right in the mirrored camera's line of sight to that spot: clipped out.
        scene.registry().get<TransformComponent>(ball).position = {0, -0.5f, 4.8f};
        scene.registry().get<TransformComponent>(ball).scale = {0.6f, 0.6f, 0.6f};
        const Color hiddenOff = pixel(false), hiddenOn = pixel(true);
        std::printf("     ball under the floor: off %d,%d,%d  on %d,%d,%d\n", hiddenOff.r, hiddenOff.g, hiddenOff.b, hiddenOn.r, hiddenOn.g, hiddenOn.b);
        check(std::abs(hiddenOn.r - hiddenOff.r) < 15, "what's under the floor isn't reflected (the oblique near plane cuts it)");
        settings.lighting.reflections.enabled = false;
        pipeline.configure(settings);
        (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        check(pipeline.stats().scene.reflections == 0, "the toggle turns them off");
    }

    // ---- lower resolution far away, distance and plane budget ----
    {
        Scene scene(assets);
        const auto plane = [&](float y, float z) {
            const entt::entity e = scene.create("Plane");
            scene.registry().get<TransformComponent>(e).position = {0, y - 0.05f, z};
            scene.registry().get<TransformComponent>(e).scale = {6, 0.1f, 6};
            scene.registry().emplace<MeshRenderer>(e, MeshRenderer{assets.model("builtin:cube"), WHITE, "materials/PolishedTiles.mat.json", false});
            scene.registry().emplace<PlanarReflection>(e);
        };
        plane(0, 0);    // ~11 m: full
        plane(2, -14);  // ~22 m: half
        plane(4, -32);  // ~39 m: quarter
        plane(6, -90);  // ~100 m: past Max Distance
        SceneRenderer renderer(materials);
        LightingSettings lighting;
        lighting.reflections.enabled = true;
        lighting.reflections.resolution = 0.5f;
        lighting.reflections.fullDistance = 6.0f;
        lighting.reflections.distance = 60.0f;
        lighting.reflections.maxPlanes = 4;
        constexpr int kW = 320, kH = 180;
        const Camera3D cam{{0, 8, 10}, {0, 0, -20}, {0, 1, 0}, 70, CAMERA_PERSPECTIVE}; // sees all four
        const auto run = [&] {
            renderer.setLighting(lighting);
            renderer.prepare(scene, 1.0f, cam, static_cast<float>(kW) / kH);
            renderer.renderReflections(scene, cam, kW, kH);
            return renderer.reflections();
        };
        auto r = run();
        std::printf("     reflection widths by distance:");
        for (const ReflectionInfo& i : r) std::printf(" %.0fm=%d", i.distance, i.width);
        std::printf("\n");
        check(r.size() == 4 && r[0].width == 160 && r[1].width == 80 && r[2].width == 40, "near planes get full resolution, farther ones half, then a quarter");
        check(r[3].width == 0, "planes past Max Distance get none (they show the sky reflection)");
        lighting.reflections.maxPlanes = 1;
        r = run();
        check(r[0].width == 160 && r[1].width == 0 && r[2].width == 0, "Max Planes keeps the nearest");
    }
}

/// Blob shadows: one soft shadow per shadow-casting mesh (Static ones too), leaning a little away from
/// the sun; nothing on the object itself; oversized meshes and ones with Cast Shadow off add none.
void blobShadows(AssetManager& assets, MaterialLibrary& materials) {
    const Vector3 overhead{-0.2f, -1.0f, -0.1f}, low{1.0f, -0.1f, 0.0f};
    check(Vector3Equals(blobDirection({0, -1, 0}, 0.35f), Vector3{0, 1, 0}), "with the sun overhead, blobs fall straight down");
    const Vector3 lean = blobDirection(low, 0.35f);
    check(lean.x < -0.2f && lean.y > 0.8f, "at sunset they lean a little away from the sun (not all the way)");
    check(blobSunFade({0, 0.2f, 1}) == 0.0f && blobSunFade(overhead) == 1.0f, "...and fade out once the sun is down");

    Scene scene(assets);
    scene.world().sky.enabled = false;
    scene.world().environment.lightDir = overhead;
    auto& reg = scene.registry();
    const auto box = [&](const char* name, Vector3 at, Vector3 size, bool isStatic) {
        const entt::entity e = scene.create(name);
        reg.get<TransformComponent>(e).position = at;
        reg.get<TransformComponent>(e).scale = size;
        reg.emplace<MeshRenderer>(e, MeshRenderer{assets.model("builtin:cube"), WHITE, "", isStatic});
        return e;
    };
    reg.get<MeshRenderer>(box("Floor", {0, -0.05f, 0}, {40, 0.1f, 40}, true)).tint = GRAY; // not clipped at white: the shadow is measurable
    box("Hero", {0, 0.9f, 0}, {0.6f, 1.8f, 0.6f}, false);
    box("Pillar", {4, 1.5f, -3}, {0.5f, 3, 0.5f}, true);     // Static props cast blobs too
    box("Barge", {-12, 3, -12}, {12, 1, 8}, false);           // wider than Max Object Size
    reg.get<MeshRenderer>(box("Sign", {-3, 1, -2}, {1, 1, 0.1f}, true)).castShadow = false;

    ProjectSettings settings;
    settings.post.enabled = false;
    settings.lighting.blobs.size = 2.0f;
    RenderPipeline pipeline(materials);
    constexpr int kW = 320, kH = 180;
    const Camera3D cam{{0, 2.5f, 4.5f}, {0, 0.6f, 0}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
    const auto read = [&](Illumination mode, std::initializer_list<Vector3> points) {
        settings.lighting.method = mode;
        pipeline.configure(settings);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        std::vector<int> out;
        for (const Vector3 p : points) {
            const Vector2 s = GetWorldToScreenEx(p, cam, kW, kH);
            const auto* px = static_cast<const unsigned char*>(img.data) + ((kH - 1 - static_cast<int>(s.y)) * kW + static_cast<int>(s.x)) * 4;
            out.push_back(px[0] + px[1] + px[2]);
        }
        UnloadImage(img);
        return out;
    };
    const std::initializer_list<Vector3> points{{0, 0, 0.5f}, {0, 1.2f, 0.31f}, {2.5f, 0, 1.0f}}; // floor at its feet, its chest, open floor
    const auto none = read(Illumination::None, points), blob = read(Illumination::BlobShadows, points);
    std::printf("     floor by its feet %d -> %d, its chest %d -> %d, open floor %d -> %d (%u blob)\n", none[0], blob[0], none[1], blob[1], none[2],
                blob[2], pipeline.stats().scene.blobs);
    check(pipeline.stats().scene.blobs == 2, "the hero and the Static pillar cast blobs; the oversized barge and the Cast Shadow-off sign don't");
    check(blob[0] < none[0] * 0.8, "the floor at its feet is in its shadow");
    check(std::abs(blob[1] - none[1]) < 6 && std::abs(blob[2] - none[2]) < 6, "its own body and open floor are untouched");
    (void)read(Illumination::CascadedShadows, points);
    check(pipeline.stats().scene.blobs == 0, "cascades replace them");

    const auto file = std::filesystem::temp_directory_path() / "cast_shadow_test.scene.json";
    check(scene_io::save(scene, file), "scene saved");
    Scene loaded(assets);
    check(scene_io::load(loaded, file), "scene loaded");
    const auto meshes = loaded.registry().view<const MeshRenderer>();
    const auto off = std::ranges::count_if(meshes, [&](entt::entity e) { return !meshes.get<const MeshRenderer>(e).castShadow; });
    check(off == 1 && std::ranges::distance(meshes) == 5, "Cast Shadow round-trips (off on the sign only; on is the default)");
    std::filesystem::remove(file);
}

/// Retro Precision: vertices snapped to a coarse screen grid: a cube sliding slowly jumps in steps (the same picture
/// several frames running) where it otherwise moves every frame; the depth prepass snaps the same (no holes).
void retroPrecision(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    scene.world().sky.enabled = false;
    auto& reg = scene.registry();
    const entt::entity floor = scene.create("Floor");
    reg.get<TransformComponent>(floor).scale = {20, 0.1f, 20};
    reg.emplace<MeshRenderer>(floor, MeshRenderer{assets.model("builtin:cube"), DARKGRAY, "", true});
    const entt::entity cube = scene.create("Cube");
    reg.emplace<MeshRenderer>(cube, MeshRenderer{assets.model("builtin:cube"), WHITE, "", false});
    ProjectSettings settings;
    settings.post.enabled = false;
    settings.lighting.method = Illumination::None;
    RenderPipeline pipeline(materials);
    constexpr int kW = 320, kH = 180;
    const Camera3D cam{{0, 2, 6}, {0, 0.5f, 0}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
    const auto slide = [&](int snap, bool prepass) { // distinct pictures over 12 small steps, and the last one
        settings.retro = {};
        settings.retro.vertexSnap = snap;
        settings.depthPrepass = prepass;
        pipeline.configure(settings);
        std::set<std::vector<unsigned char>> seen;
        std::vector<unsigned char> last;
        for (int i = 0; i < 12; ++i) {
            reg.get<TransformComponent>(cube).position = {0.004f * static_cast<float>(i), 0.55f, 0};
            Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
            last.assign(static_cast<unsigned char*>(img.data), static_cast<unsigned char*>(img.data) + kW * kH * 4);
            seen.insert(last);
            UnloadImage(img);
        }
        return std::pair{seen.size(), last};
    };
    const auto [smooth, plainLast] = slide(0, true);
    const auto [snapped, snapLast] = slide(30, true);
    const auto [noPrepass, noPrepassLast] = slide(30, false);
    std::printf("     a cube sliding 4 mm a frame for 12 frames: %zu different pictures, snapped to a 30 px grid %zu\n", smooth, snapped);
    check(smooth >= 8 && snapped * 2 <= smooth, "Retro Precision: vertex snap: it moves in steps (integer screen coordinates' jitter)");
    check(snapLast == noPrepassLast, "...and the depth prepass snaps the same way (the same picture with it as without)");
    RetroPrecision r;
    r.apply(RetroPrecision::Preset::PS1);
    check(r.vertexSnap == 240 && r.affine == 1.0f && r.on(), "the PS1 preset: a 240 px grid, affine textures");
}

/// Far shadows: a cached map of Static meshes past the cascades; the last cascade fades into it. Redrawn
/// only when the camera has moved a quarter of its range, the light turned, or static geometry changed.
void farShadows(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    scene.world().sky.enabled = false;
    scene.world().environment.lightDir = {0.7f, -0.6f, 0.0f}; // shadows fall towards +x
    auto& reg = scene.registry();
    const auto box = [&](Vector3 at, Vector3 size, bool isStatic) {
        const entt::entity e = scene.create("Box");
        reg.get<TransformComponent>(e).position = at;
        reg.get<TransformComponent>(e).scale = size;
        reg.emplace<MeshRenderer>(e, MeshRenderer{assets.model("builtin:cube"), GRAY, "", isStatic});
        return e;
    };
    box({0, -0.05f, -100}, {600, 0.1f, 600}, true);
    const entt::entity tower = box({0, 10, -110}, {3, 20, 40}, true);  // a long wall ~110 m away: past the 60 m cascades
    box({-45, 10, -150}, {3, 20, 30}, false);                          // moving: not in the far map

    ProjectSettings settings;
    settings.post.enabled = false;
    RenderPipeline pipeline(materials);
    constexpr int kW = 320, kH = 180;
    Camera3D cam{{0, 30, 10}, {0, 0, -110}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE}; // high: far ground isn't a sliver of pixels
    const auto frame = [&](std::initializer_list<Vector3> points) {
        pipeline.configure(settings);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        std::vector<int> out;
        for (const Vector3 p : points) {
            const Vector2 s = GetWorldToScreenEx(p, cam, kW, kH);
            const auto* px = static_cast<const unsigned char*>(img.data) + ((kH - 1 - static_cast<int>(s.y)) * kW + static_cast<int>(s.x)) * 4;
            out.push_back(px[0] + px[1] + px[2]);
        }
        UnloadImage(img);
        return out;
    };
    // In the static wall's shadow, open ground the other side of it, and where the moving wall's shadow would be.
    const std::initializer_list<Vector3> points{{10, 0, -110}, {-12, 0, -110}, {-30, 0, -150}};
    settings.lighting.shadows.farShadows = false;
    const auto off = frame(points);
    settings.lighting.shadows.farShadows = true;
    const auto on = frame(points);
    std::printf("     110 m away: wall's shadow %d -> %d, open ground %d -> %d, moving wall's %d -> %d\n", off[0], on[0], off[1], on[1], off[2], on[2]);
    check(std::abs(off[0] - off[1]) < 6, "without far shadows, nothing past the cascades is shadowed");
    check(on[0] < on[1] * 0.85, "with them, a Static wall 110 m away shadows the ground");
    check(std::abs(on[2] - on[1]) < 6, "moving objects aren't in the far map");

    const auto redraws = [&] { return pipeline.stats().scene.farShadowRedraws; };
    const uint32_t r0 = redraws();
    for (int i = 0; i < 3; ++i) (void)frame({});
    check(redraws() == r0, "cached: a still camera never redraws it");
    cam.position.x += 10, cam.target.x += 10;
    (void)frame({});
    check(redraws() == r0, "...nor one that moved a little (10 m of 300)");
    cam.position.z -= 90, cam.target.z -= 90;
    (void)frame({});
    check(redraws() == r0 + 1, "it's redrawn once the camera has moved a quarter of its range");
    scene.world().environment.lightDir = {0.7f, -0.62f, 0.0f};
    (void)frame({});
    check(redraws() == r0 + 2, "...when the sun turns");
    reg.get<TransformComponent>(tower).position.x += 1;
    (void)frame({});
    check(redraws() == r0 + 3, "...and when a Static mesh moves");
    (void)frame({});
    check(redraws() == r0 + 3, "then it's cached again");
    // The same casters in another order (the draw list re-sorts as the camera moves): still the same far map.
    // (A material key sorts the draws; it isn't something the depth-only far map cares about.)
    reg.get<MeshRenderer>(tower).material = "engine:materials/Blockout.mat.json";
    (void)frame({});
    check(redraws() == r0 + 3, "...whatever order the casters come in");
}

/// A UV sphere as an OBJ file (what modelling tools export): `rings` x `sectors`, radius 1.
void writeSphereObj(const std::filesystem::path& file, int rings, int sectors) {
    std::ofstream out(file);
    for (int r = 0; r <= rings; ++r)
        for (int s = 0; s <= sectors; ++s) {
            const float th = static_cast<float>(r) / static_cast<float>(rings) * PI, ph = static_cast<float>(s) / static_cast<float>(sectors) * 2.0f * PI;
            const float x = std::sin(th) * std::cos(ph), y = std::cos(th), z = std::sin(th) * std::sin(ph);
            out << "v " << x << ' ' << y << ' ' << z << "\nvn " << x << ' ' << y << ' ' << z << "\nvt " << static_cast<float>(s) / static_cast<float>(sectors)
                << ' ' << 1.0f - static_cast<float>(r) / static_cast<float>(rings) << '\n';
        }
    const auto at = [&](int r, int s) { return r * (sectors + 1) + s + 1; };
    const auto tri = [&](int a, int b, int c) { out << "f " << a << '/' << a << '/' << a << ' ' << b << '/' << b << '/' << b << ' ' << c << '/' << c << '/' << c << '\n'; };
    for (int r = 0; r < rings; ++r)
        for (int s = 0; s < sectors; ++s) {
            if (r > 0) tri(at(r, s), at(r, s + 1), at(r + 1, s));
            if (r < rings - 1) tri(at(r, s + 1), at(r + 1, s + 1), at(r + 1, s));
        }
}

/// LODs: chains made once and cached on disk, per-model overrides, levels by size on screen with a
/// cross-fade, images that match where the difference is under a pixel, GI tracing LOD1.
void lods(MaterialLibrary& materials) {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "lod_render_test";
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    writeSphereObj(root / "assets" / "ball.obj", 48, 72); // ~6.8k triangles
    writeSphereObj(root / "assets" / "plain.obj", 48, 72);
    std::ofstream(root / "assets" / "plain.obj.lod.json") << R"({"enabled": false})";

    {
        AssetManager assets(root / "assets");
        const ModelHandle ball = assets.model("ball.obj");
        const LodChain& chain = assets.lods(ball);
        std::printf("     ball.obj LODs:");
        for (int i = 0; i < chain.count(); ++i) std::printf(" %d tris (err %.4f)", chain.triangles[static_cast<size_t>(i)], chain.errors[static_cast<size_t>(i)]);
        std::printf("\n");
        check(chain.count() == 4 && chain.triangles[3] < chain.triangles[0] / 6, "an OBJ sphere gets 3 simplified levels (about 1/2, 1/4, 1/8)");
        check(std::ranges::is_sorted(chain.errors) && chain.errors[1] > 0.0f, "...each straying a little further from the original");
        check(&assets.lods(ball) == &chain, "built once, then served from memory");
        check(assets.lods(assets.model("plain.obj")).count() == 1, "<model>.lod.json can turn LODs off for a model");
        std::error_code ec;
        check(std::ranges::distance(fs::directory_iterator(root / ".engine" / "cache" / "lod", ec), fs::directory_iterator{}) == 1,
              "the chain is cached on disk (one file per model that has LODs)");
    }
    {
        AssetManager again(root / "assets"); // a new session: from the cache file
        const auto t0 = std::chrono::steady_clock::now();
        const LodChain& chain = again.lods(again.model("ball.obj"));
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("     second session: chain from the cache in %.1f ms\n", ms);
        check(chain.count() == 4, "the next session reads the cached chain");
    }

    AssetManager assets(root / "assets");
    Scene scene(assets);
    scene.world().sky.enabled = false;
    const entt::entity e = scene.create("Ball");
    scene.registry().emplace<MeshRenderer>(e, MeshRenderer{assets.model("ball.obj"), WHITE, "", true});
    const LodChain& chain = assets.lods(assets.model("ball.obj"));

    ProjectSettings settings;
    settings.post.enabled = false;
    settings.lighting.method = Illumination::None;
    settings.lod.fade = 0.0f;
    RenderPipeline pipeline(materials);
    constexpr int kW = 320, kH = 180;
    const auto shot = [&](float distance, bool lodOn) {
        settings.lod.enabled = lodOn;
        pipeline.configure(settings);
        const Camera3D cam{{0, 0, distance}, {0, 0, 0}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        const auto* px = static_cast<const unsigned char*>(img.data);
        std::vector<unsigned char> out(px, px + kW * kH * 4);
        UnloadImage(img);
        return out;
    };
    const auto level = [&] {
        const auto& l = pipeline.stats().scene.lodLevels;
        return static_cast<int>(std::ranges::find_if(l, [](uint32_t c) { return c > 0; }) - l.begin());
    };
    // Share of pixels that differ visibly: a level within a pixel of LOD0 only moves edge pixels.
    const auto diff = [](const std::vector<unsigned char>& a, const std::vector<unsigned char>& b) {
        size_t off = 0;
        for (size_t i = 0; i < a.size(); i += 4)
            off += std::abs(a[i] - b[i]) + std::abs(a[i + 1] - b[i + 1]) + std::abs(a[i + 2] - b[i + 2]) > 24 ? 1 : 0;
        return 100.0 * static_cast<double>(off) / static_cast<double>(a.size() / 4);
    };
    const auto close = shot(1.3f, true);
    const int closeLevel = level();
    const auto closeRef = shot(1.3f, false);
    const auto mid = shot(4.0f, true);
    const int midLevel = level();
    const auto midRef = shot(4.0f, false);
    const auto far = shot(60.0f, true);
    const int farLevel = level();
    const auto farRef = shot(60.0f, false);
    std::printf("     levels at 1.3 / 4 / 60 m: %d / %d / %d; pixels off vs LOD0: %.2f%% / %.2f%% / %.2f%%\n", closeLevel, midLevel, farLevel,
                diff(close, closeRef), diff(mid, midRef), diff(far, farRef));
    check(closeLevel == 0 && midLevel > 0 && farLevel == chain.count() - 1, "close up LOD0, further out simpler levels, far away the coarsest");
    check(diff(close, closeRef) == 0.0, "close up the image is exactly LOD0's");
    check(diff(mid, midRef) < 1.0 && diff(far, farRef) < 1.0, "simplified levels only move a few edge pixels");

    // A switch cross-fades: both levels draw (dithered) for `fade` seconds, then only the new one.
    settings.lod.fade = 0.5f;
    (void)shot(1.3f, true);
    (void)shot(60.0f, true);
    const uint32_t fading = pipeline.stats().scene.lodFading;
    for (int i = 0; i < 12; ++i) { // ~0.6 s of frames (dt is capped per frame, so a hitch doesn't skip the fade)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        (void)shot(60.0f, true);
    }
    std::printf("     fading after the jump: %u, after 0.5 s: %u\n", fading, pipeline.stats().scene.lodFading);
    check(fading == 1 && pipeline.stats().scene.lodFading == 0, "a switch cross-fades for a moment, then settles");

    const auto statics = collectStaticGeometry(scene, materials);
    check(statics.size() == 1 && statics[0].indices.size() / 3 == static_cast<size_t>(chain.triangles[1]), "GI traces LOD1 (about half the triangles)");
    fs::remove_all(root);
}

/// Automatic instancing: a field of identical (rotated, stretched, tinted) cubes draws the same image
/// with a few instanced calls in the view, the prepass and the shadow maps.
void instancing(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    scene.world().sky.enabled = false;
    scene.world().environment.lightDir = {0.4f, -0.8f, 0.3f};
    auto& reg = scene.registry();
    const entt::entity floor = scene.create("Floor");
    reg.get<TransformComponent>(floor).position = {0, -0.5f, 0};
    reg.get<TransformComponent>(floor).scale = {80, 0.2f, 80};
    reg.emplace<MeshRenderer>(floor, MeshRenderer{assets.model("builtin:cube"), GRAY, "", true});
    constexpr int kSide = 20;
    for (int x = 0; x < kSide; ++x)
        for (int z = 0; z < kSide; ++z) {
            const entt::entity e = scene.create("Crate");
            auto& t = reg.get<TransformComponent>(e);
            t.position = {static_cast<float>(x - kSide / 2) * 2.0f, 0.3f, static_cast<float>(z - kSide / 2) * 2.0f};
            t.rotation = QuaternionFromEuler(0.3f * static_cast<float>(x), 0.2f * static_cast<float>(z), 0.0f);
            t.scale = {1.0f, 0.4f + 0.05f * static_cast<float>(z % 5), 0.6f}; // non-uniform: normals need the inverse-transpose
            const Color tint{static_cast<unsigned char>(60 + x * 9), static_cast<unsigned char>(60 + z * 9), 200, 255};
            reg.emplace<MeshRenderer>(e, MeshRenderer{assets.model("builtin:cube"), tint, "", (x + z) % 2 == 0});
        }

    ProjectSettings settings;
    settings.post.enabled = false;
    settings.lighting.method = Illumination::CascadedShadows;
    RenderPipeline pipeline(materials);
    constexpr int kW = 480, kH = 270;
    const Camera3D cam{{0, 14, 26}, {0, 0, 0}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
    struct Shot {
        std::vector<unsigned char> px;
        FrameStats stats;
        double ms;
    };
    const auto shot = [&](bool on) {
        settings.instancing.enabled = on;
        pipeline.configure(settings);
        (void)pipeline.render(scene, 1.0f, cam, kW, kH); // warm up (shader variants compile on first use)
        constexpr int kFrames = 5;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kFrames; ++i) (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        gfx::flush();
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / (kFrames + 1);
        const auto* p = static_cast<const unsigned char*>(img.data);
        Shot s{{p, p + kW * kH * 4}, pipeline.stats(), ms};
        UnloadImage(img);
        return s;
    };
    const Shot off = shot(false), on = shot(true);
    size_t differ = 0;
    int worst = 0;
    for (size_t i = 0; i < off.px.size(); i += 4) {
        const int d = std::abs(off.px[i] - on.px[i]) + std::abs(off.px[i + 1] - on.px[i + 1]) + std::abs(off.px[i + 2] - on.px[i + 2]);
        worst = std::max(worst, d);
        differ += d > 6 ? 1 : 0;
    }
    const auto& a = off.stats.scene;
    const auto& b = on.stats.scene;
    std::printf("     off: %u draw calls + %u shadow, %.1f ms | on: %u (%u instanced, %u meshes) + %u shadow (%u instanced), %.1f ms\n", a.drawCalls,
                a.shadowDrawCalls, off.ms, b.drawCalls, b.instancedDrawCalls, b.instances, b.shadowDrawCalls, b.shadowInstancedDrawCalls, on.ms);
    std::printf("     pixels that differ: %zu (worst %d)\n", differ, worst);
    check(a.instancedDrawCalls == 0 && b.instancedDrawCalls > 0 && b.instances + 4 > a.drawCalls, "identical meshes are grouped (and none when it's off)");
    check(b.drawCalls * 20 < a.drawCalls, "...into a handful of draw calls");
    check(b.shadowInstancedDrawCalls > 0 && b.shadowDrawCalls * 10 < a.shadowDrawCalls, "shadow maps draw their casters instanced too");
    check(differ * 2000 < off.px.size() / 4, "the image is the same (tints, rotations, stretched normals, shadows)");

    // Different materials or LOD meshes never share a call; a group under the minimum draws one by one.
    settings.instancing.minBatch = 1000;
    pipeline.configure(settings);
    (void)pipeline.render(scene, 1.0f, cam, kW, kH);
    check(pipeline.stats().scene.instancedDrawCalls == 0, "groups smaller than Minimum Group draw one by one");

    // ...but still from the instance buffer: a call each, the material bound once per run. Per-draw CPU cost,
    // at a tiny size so rasterizing doesn't hide it: packed singles vs ordinary draws (DrawMesh's uniforms per call).
    const auto drawCost = [&](bool pack) {
        settings.instancing.enabled = pack;
        settings.lighting.method = Illumination::None;
        pipeline.configure(settings);
        (void)pipeline.render(scene, 1.0f, cam, 64, 36);
        gfx::finish();
        constexpr int kFrames = 20;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kFrames; ++i) (void)pipeline.render(scene, 1.0f, cam, 64, 36);
        gfx::finish();
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / kFrames;
    };
    const double ordinary = drawCost(false), packed = drawCost(true);
    std::printf("     %u separate draws: ordinary %.2f ms, packed %.2f ms a frame\n", pipeline.stats().scene.drawCalls, ordinary, packed);
    check(pipeline.stats().scene.drawCalls > 300 && pipeline.stats().scene.instancedDrawCalls == 0, "packed singles are separate calls");
}

/// Debug view modes and show flags: each mode shows what it says on a floor with a box casting a
/// shadow, and the flags leave things out of this view only.
void viewModes(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    scene.world().sky.enabled = false;
    scene.world().environment.lightDir = {1.0f, -0.6f, 0.5f}; // low: the box's shadow runs long towards +x +z (to the camera)
    auto& reg = scene.registry();
    const entt::entity floor = scene.create("Floor");
    reg.get<TransformComponent>(floor).position = {0, -0.5f, 0};
    reg.get<TransformComponent>(floor).scale = {30, 1, 30};
    reg.emplace<MeshRenderer>(floor, MeshRenderer{assets.model("builtin:cube"), Color{200, 60, 60, 255}, "", true});
    const entt::entity box = scene.create("Box");
    reg.get<TransformComponent>(box).position = {0, 1.5f, 0};
    reg.get<TransformComponent>(box).scale = {2, 3, 2};
    reg.emplace<MeshRenderer>(box, MeshRenderer{assets.model("builtin:cube"), WHITE, "", false});

    ProjectSettings settings;
    settings.lighting.method = Illumination::CascadedShadows;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    constexpr int kW = 320, kH = 180;
    const Camera3D cam{{8, 9, 12}, {0, 0.5f, 0}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
    const auto shot = [&](ViewOptions v) {
        pipeline.setView(v);
        (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        const auto* p = static_cast<const unsigned char*>(img.data);
        std::vector<unsigned char> out(p, p + kW * kH * 4);
        UnloadImage(img);
        return out;
    };
    // Points to read: lit floor near the camera, floor inside the box's shadow (the top's shadow lands
    // near (5, 0, 2.5): (3, 0, 1.5) is well inside the band), the box's top, the floor far away.
    const auto at = [&](Vector3 world) {
        const Vector2 s = GetWorldToScreenEx(world, cam, kW, kH);
        return (static_cast<size_t>(kH - 1 - static_cast<int>(s.y)) * kW + static_cast<size_t>(s.x)) * 4; // images come back flipped
    };
    const Vector3 inShadow{3.0f, 0.0f, 1.5f};
    const size_t nearFloor = at({3.5f, 0, 5.0f}), shade = at(inShadow), top = at({0, 3.0f, 0}), farFloor = at({-12, 0, -12});
    const auto grey = [](const std::vector<unsigned char>& px, size_t i) { return (px[i] + px[i + 1] + px[i + 2]) / 3; };

    std::vector<std::vector<unsigned char>> images;
    bool noMagenta = true;
    for (const ViewModeInfo& m : kViewModes) {
        images.push_back(shot({.mode = m.mode}));
        const auto& px = images.back();
        for (size_t i = 0; i < px.size(); i += 4)
            noMagenta &= !(px[i] > 240 && px[i + 1] < 15 && px[i + 2] > 240);
    }
    if (const char* dir = std::getenv("ENGINE_TEST_SHOTS")) // a look at every mode: ENGINE_TEST_SHOTS=<folder>
        for (size_t m = 0; m < images.size(); ++m) {
            Image im{images[m].data(), kW, kH, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
            Image flipped = ImageCopy(im);
            ImageFlipVertical(&flipped);
            ExportImage(flipped, TextFormat("%s/view_%02zu.png", dir, m));
            UnloadImage(flipped);
        }
    const auto& lit = images[static_cast<size_t>(ViewMode::Lit)];
    const auto& img = [&](ViewMode m) -> const std::vector<unsigned char>& { return images[static_cast<size_t>(m)]; };
    bool allDiffer = true;
    for (size_t i = 1; i < images.size(); ++i) allDiffer &= images[i] != lit;
    check(noMagenta && allDiffer, "every view mode compiles and shows something of its own");
    pipeline.setView({});
    check(shot({}) == lit, "back to Lit: the same image as before");

    const auto& n = img(ViewMode::Normals);
    std::printf("     normals floor %d %d %d, top %d %d %d\n", n[nearFloor], n[nearFloor + 1], n[nearFloor + 2], n[top], n[top + 1], n[top + 2]);
    check(std::abs(n[nearFloor] - 128) < 6 && n[nearFloor + 1] > 250 && std::abs(n[nearFloor + 2] - 128) < 6, "World Normals: the floor faces up (128, 255, 128)");
    const auto& d = img(ViewMode::Depth);
    check(grey(d, nearFloor) < grey(d, farFloor), "Depth: farther is lighter");
    const auto& sh = img(ViewMode::Shadows);
    std::printf("     shadows: lit floor %d, under the box's shadow %d\n", grey(sh, nearFloor), grey(sh, shade));
    check(grey(sh, nearFloor) > 230 && grey(sh, shade) < 40, "Shadows: white in the sun, black in the box's shadow");
    const auto& bc = img(ViewMode::BaseColor);
    check(bc[nearFloor] > 140 && bc[nearFloor + 1] < 70 && bc[nearFloor + 2] < 70, "Base Color: the floor's red, unlit");
    const auto& ro = img(ViewMode::Roughness);
    check(std::abs(grey(ro, nearFloor) - grey(ro, top)) < 4, "Roughness: one value for one material");
    const auto& w = img(ViewMode::Wireframe);
    size_t background = 0;
    for (size_t i = 0; i < w.size(); i += 4) background += w[i] == 18 && w[i + 1] == 18 && w[i + 2] == 22;
    std::printf("     wireframe: %.0f%% background\n", 100.0 * static_cast<double>(background) / (kW * kH));
    check(background > kW * kH / 2, "Wireframe: lines on a dark background (mostly background)");
    const auto& lod = img(ViewMode::LodColoration);
    check(lod[top] > 200 && lod[top + 1] > 200 && lod[top + 2] > 200, "LOD Coloration: a close cube draws LOD0 (white)");

    // Show flags: this view only.
    const auto noStatic = shot({.staticMeshes = false});
    check(noStatic[nearFloor] != lit[nearFloor] && noStatic[top] == lit[top], "hiding static meshes removes the (static) floor, not the box");
    const auto noShadows = shot({.shadows = false});
    std::printf("     lit floor in the shadow spot: %d with shadows, %d without\n", grey(lit, shade), grey(noShadows, shade));
    check(grey(noShadows, shade) > grey(lit, shade) + 20, "the Shadows flag turns shadows off in this view");
    pipeline.setView({});
    check(shot({}) == lit, "...and on again: the same image");
}

/// Camera-facing sprites (a material's vertex section): seen edge-on from the side, a quad still shows
/// its face; the masked circle cuts its corners out; several identical ones draw instanced the same.
void sprites(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    scene.world().sky.enabled = false;
    scene.world().background = {255, 0, 255, 255};
    auto& reg = scene.registry();
    const auto sprite = [&](Vector3 at) {
        const entt::entity e = scene.create("Sprite");
        reg.get<TransformComponent>(e).position = at;
        reg.get<TransformComponent>(e).scale = {2, 2, 1};
        MeshRenderer& mr = reg.emplace<MeshRenderer>(e, assets.model("builtin:quad"));
        mr.material = "engine:materials/Sprite.material.glsl";
        mr.tint = Color{255, 220, 60, 255};
        mr.castShadow = false;
        return e;
    };
    sprite({0, 0, 0});
    ProjectSettings settings;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    constexpr int kW = 160, kH = 120;
    const auto shot = [&](Camera3D cam) {
        (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        std::vector<unsigned char> px(static_cast<unsigned char*>(img.data), static_cast<unsigned char*>(img.data) + kW * kH * 4);
        if (const char* dir = std::getenv("ENGINE_TEST_SHOTS")) {
            static int n = 0;
            ImageFlipVertical(&img);
            ExportImage(img, TextFormat("%s/sprite_%d.png", dir, n++));
        }
        UnloadImage(img);
        return px;
    };
    const auto at = [&](const std::vector<unsigned char>& px, int x, int y) {
        const size_t i = (static_cast<size_t>(kH - 1 - y) * kW + static_cast<size_t>(x)) * 4;
        return std::array<int, 3>{px[i], px[i + 1], px[i + 2]};
    };
    const auto magenta = [](std::array<int, 3> c) { return c[0] > 200 && c[1] < 40 && c[2] > 200; }; // the background, after tonemapping
    const auto& diag = materials.program("engine:materials/Sprite.material.glsl").diagnostics;
    for (const auto& d : diag) std::printf("     %s:%d %s\n", d.file.c_str(), d.line, d.message.c_str());
    check(std::ranges::none_of(diag, &shader::Diagnostic::error), "the Sprite material compiles (vertex section and all)");

    const Camera3D side{{8, 0, 0}, {0, 0, 0}, {0, 1, 0}, 40, CAMERA_PERSPECTIVE}; // the quad's plane points straight at this camera's side
    const auto px = shot(side);
    check(!magenta(at(px, kW / 2, kH / 2)) && at(px, kW / 2, kH / 2)[0] > 120, "edge-on from the side, it still faces the camera");
    const Camera3D above{{5, 6, 5}, {0, 0, 0}, {0, 1, 0}, 40, CAMERA_PERSPECTIVE};
    check(!magenta(at(shot(above), kW / 2, kH / 2)), "...and from above");

    // The circle mask: the middle drawn, the quad's corners not.
    MaterialInstance* inst = materials.instance("engine:materials/Sprite.material.glsl");
    const auto setShape = [&](float v) {
        material::ParamValue pv;
        pv.v[0] = v;
        inst->set("shape", pv);
    };
    setShape(1.0f);
    const auto circle = shot(side);
    const float half = static_cast<float>(kH) / 2.0f / std::tan(20.0f * DEG2RAD) / 8.0f; // pixels per meter at the sprite
    const int corner = static_cast<int>(0.9f * half);
    check(!magenta(at(circle, kW / 2, kH / 2)) && magenta(at(circle, kW / 2 + corner, kH / 2 + corner)), "Mask: the circle's corners are cut out");
    setShape(0.0f);

    for (int i = 1; i <= 5; ++i) sprite({0, 0, static_cast<float>(i) * 2.5f}); // identical: drawn instanced
    const auto many = shot(Camera3D{{14, 1, 6}, {0, 0, 6}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE});
    int drawn = 0;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) drawn += magenta(at(many, x, y)) ? 0 : 1;
    std::printf("     %d of %d pixels show sprites\n", drawn, kW * kH);
    check(drawn > kW * kH / 20, "several identical sprites (instanced) face the camera too");
}


/// Particles: one instanced draw per emitter; Unlit adds light (over what's behind, under what's in
/// front: depth tested, not written), Lit blends by alpha and is lit.
void particleDraws(AssetManager& assets, MaterialLibrary& materials) {
    using P = ParticleEmitter;
    Scene scene(assets);
    scene.world().sky.enabled = false;
    scene.world().background = {30, 30, 30, 255};
    auto& reg = scene.registry();
    for (const char* key : {P::kUnlit, P::kLit}) {
        const auto& diag = materials.program(key).diagnostics;
        for (const auto& d : diag) std::printf("     %s:%d %s\n", d.file.c_str(), d.line, d.message.c_str());
        check(std::ranges::none_of(diag, &shader::Diagnostic::error) && materials.instanceable(key), TextFormat("%s compiles (instanced)", key));
    }
    check(materials.blend(P::kUnlit) == shader::Blend::Additive && materials.blend(P::kLit) == shader::Blend::Alpha && !materials.opaque(P::kLit),
          "particle materials blend (additive, alpha) and stay out of the depth prepass");

    const entt::entity e = scene.create("Particles");
    P& p = reg.emplace<P>(e);
    p.mode = P::Mode::Burst, p.burstCount = 300, p.burstInterval = 0.0f, p.speed = 0.0f, p.shape = P::Shape::Sphere, p.radius = 0.5f;
    p.sizeStart = p.sizeEnd = 0.5f, p.lifetime = 100.0f, p.fadeIn = 0.0f, p.colorStart = p.colorEnd = {255, 140, 40, 255};
    const auto respawn = [&] {
        particles::reset(reg, e);
        particles::update(reg, 1.0f / 60.0f);
    };
    respawn();
    const entt::entity cube = scene.create("Cube");
    reg.emplace<MeshRenderer>(cube, assets.model("builtin:cube"), Color{40, 80, 255, 255});
    reg.get<TransformComponent>(cube).scale = {3, 3, 0.2f};
    reg.emplace_or_replace<Inactive>(cube);

    ProjectSettings settings;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    constexpr int kW = 120, kH = 90;
    const Camera3D cam{{0, 0, 6}, {0, 0, 0}, {0, 1, 0}, 40, CAMERA_PERSPECTIVE};
    const auto centre = [&] {
        (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        if (const char* dir = std::getenv("ENGINE_TEST_SHOTS")) {
            static int n = 0;
            Image copy = ImageCopy(img);
            ImageFlipVertical(&copy);
            ExportImage(copy, TextFormat("%s/particles_%d.png", dir, n++));
            UnloadImage(copy);
        }
        const Color c = GetImageColor(img, kW / 2, kH / 2);
        UnloadImage(img);
        return std::array<int, 3>{c.r, c.g, c.b};
    };
    reg.get<P>(e).playing = false;
    particles::reset(reg, e);
    particles::update(reg, 1.0f / 60.0f);
    const auto empty = centre();
    reg.get<P>(e).playing = true;
    respawn();
    const auto glow = centre();
    std::printf("     empty %d %d %d, glow %d %d %d\n", empty[0], empty[1], empty[2], glow[0], glow[1], glow[2]);
    check(glow[0] > empty[0] + 60 && glow[0] >= glow[1] && glow[1] >= glow[2], "Unlit particles glow, drawn by one instanced draw");

    reg.remove<Inactive>(cube);
    reg.get<TransformComponent>(cube).position = {0, 0, -2};
    const auto behind = centre();
    reg.get<P>(e).playing = false;
    particles::reset(reg, e);
    particles::update(reg, 1.0f / 60.0f);
    const auto cubeOnly = centre();
    check(behind[0] > cubeOnly[0] + 40 && behind[2] >= cubeOnly[2] - 2, "...adding light over a mesh behind them");
    reg.get<TransformComponent>(cube).position = {0, 0, 2};
    const auto frontAlone = centre();
    reg.get<P>(e).playing = true;
    respawn();
    const auto front = centre();
    check(std::abs(front[0] - frontAlone[0]) <= 3 && std::abs(front[2] - frontAlone[2]) <= 3, "...hidden by a mesh in front of them (depth tested)");

    reg.emplace_or_replace<Inactive>(cube);
    reg.get<P>(e).material = P::kLit;
    reg.get<P>(e).colorStart = reg.get<P>(e).colorEnd = {200, 200, 200, 255};
    respawn();
    const auto lit = centre();
    std::printf("     lit %d %d %d\n", lit[0], lit[1], lit[2]);
    check(lit[0] > empty[0] + 20 && std::abs(lit[0] - lit[2]) < 40, "Lit particles draw, shaded grey");
}


/// The Particles demo level: every emitter runs and draws.
void particlesDemo(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    if (!scene_io::load(scene, assets.path("scenes/Particles.scene.json"))) return;
    auto& reg = scene.registry();
    for (int i = 0; i < 150; ++i) particles::update(reg, 1.0f / 60.0f);
    size_t emitters = 0, empty = 0;
    for (auto [e, ps] : reg.view<const ParticleState>().each()) ++emitters, empty += ps.count() == 0 ? 1 : 0;
    std::printf("     %zu emitters, %zu particles\n", emitters, particles::alive(reg));
    check(emitters == 8 && empty == 0, "Particles demo: all 8 emitters have particles after 2.5 s");
    ProjectSettings settings;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    constexpr int kW = 480, kH = 270;
    const char* dir = std::getenv("ENGINE_TEST_SHOTS");
    int n = 0;
    for (const Camera3D& cam : {Camera3D{{0, 4.5f, 15}, {0, 1.2f, 0}, {0, 1, 0}, 70, CAMERA_PERSPECTIVE},
                                Camera3D{{-10.5f, 2.2f, 5}, {-10.5f, 1.4f, 0}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE},
                                Camera3D{{3.5f, 2.2f, 6}, {3.5f, 1.5f, 0}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE},
                                Camera3D{{14, 2.5f, 7}, {14, 2.5f, 0}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE}}) {
        (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        if (!dir) continue;
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        ImageFlipVertical(&img);
        ExportImage(img, TextFormat("%s/particles_demo_%d.png", dir, n++));
        UnloadImage(img);
    }
}


/// A Light component lights what's around it; the Dithered particle material draws solid-or-nothing
/// (no blending) and writes depth.
void spotsAndDepthOfField(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    scene.world().sky.enabled = false;
    scene.world().background = {0, 0, 0, 255};
    scene.world().sky.timeOfDay = 0.0f;
    auto& reg = scene.registry();
    const entt::entity floor = scene.create("Floor");
    reg.emplace<MeshRenderer>(floor, assets.model("builtin:plane"), Color{200, 200, 200, 255});
    reg.get<TransformComponent>(floor).scale = {20, 1, 20};
    ProjectSettings settings;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    constexpr int kW = 120, kH = 90;
    const Camera3D cam{{0, 6, 5}, {0, 0, 0}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
    const auto at = [&](Vector3 p) { // brightness of the floor at p
        (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        const Vector2 s = GetWorldToScreenEx(p, cam, kW, kH);
        const Color c = GetImageColor(img, static_cast<int>(s.x), kH - 1 - static_cast<int>(s.y));
        UnloadImage(img);
        return c.r + c.g + c.b;
    };
    const int dark = at({0, 0, 0});
    const entt::entity lamp = scene.create("Spot");
    reg.get<TransformComponent>(lamp).position = {0, 3, 0};
    reg.get<TransformComponent>(lamp).rotation = QuaternionFromAxisAngle({1, 0, 0}, -PI / 2); // facing down
    Light spot{{255, 255, 255, 255}, 40.0f, 10.0f, 0.1f, 0.0f, Light::Type::Spot, 15.0f, 20.0f};
    reg.emplace<Light>(lamp, spot);
    const int inside = at({0, 0, 0}), outside = at({2.5f, 0, 0});
    std::printf("     spot light: under it %d -> %d, outside its cone %d\n", dark, inside, outside);
    check(inside > dark + 60 && outside < dark + 15, "a spot light lights its cone and nothing outside it");
    reg.get<Light>(lamp).type = Light::Type::Point;
    check(at({2.5f, 0, 0}) > outside + 30, "the same light as a point light reaches there");
    reg.get<Light>(lamp).type = Light::Type::Spot;

    // Blinds: stripes across the pool of light.
    const auto stripes = [&] {
        (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        const Vector2 s = GetWorldToScreenEx({0, 0, 0}, cam, kW, kH);
        if (const char* dir = std::getenv("ENGINE_TEST_SHOTS")) {
            static int n = 0;
            Image copy = ImageCopy(img);
            ImageFlipVertical(&copy);
            ExportImage(copy, TextFormat("%s/lightfn%d.png", dir, n++));
            UnloadImage(copy);
        }
        int lo = 1 << 30, hi = 0;
        for (int k = -6; k <= 6; ++k)
            for (const Color c : {GetImageColor(img, static_cast<int>(s.x), kH - 1 - static_cast<int>(s.y) + k), GetImageColor(img, static_cast<int>(s.x) + k, kH - 1 - static_cast<int>(s.y))})
                lo = std::min(lo, c.r + c.g + c.b), hi = std::max(hi, c.r + c.g + c.b);
        UnloadImage(img);
        return hi - lo;
    };
    const int plain = stripes();
    reg.get<Light>(lamp).function = Light::Function::Blinds;
    reg.get<Light>(lamp).functionScale = 0.15f;
    const int blinds = stripes();
    std::printf("     light function: brightness range across the pool %d -> %d with blinds\n", plain, blinds);
    check(blinds > plain + 60, "a Blinds light function stripes what it lights");
    reg.get<Light>(lamp).functionIntensity = 0.3f;
    const int faint = stripes();
    check(faint < blinds * 2 / 3 && faint > plain, "Function intensity makes the stripes fainter");
    reg.get<Light>(lamp).functionIntensity = 1.0f;
    for (const Light::Function fn : {Light::Function::Leaves, Light::Function::Caustics}) { // looked at in the shots
        reg.get<Light>(lamp).function = fn, reg.get<Light>(lamp).functionScale = 1.0f, reg.get<Light>(lamp).outerAngle = 40.0f;
        (void)stripes();
    }
    reg.destroy(lamp);

    // Depth of field: a row of thin bright posts far away loses its contrast when focused near.
    scene.world().sky.timeOfDay = 12.0f;
    for (int i = -8; i <= 8; ++i) {
        const entt::entity post = scene.create("Post");
        reg.emplace<MeshRenderer>(post, assets.model("builtin:cube"), Color{255, 255, 255, 255});
        auto& t = reg.get<TransformComponent>(post);
        t.position = {static_cast<float>(i) * 0.9f, 1.0f, -14.0f}, t.scale = {0.35f, 2.0f, 0.35f};
    }
    constexpr int kDW = 240, kDH = 180;
    const Camera3D view{{0, 1, 6}, {0, 1, -14}, {0, 1, 0}, 40, CAMERA_PERSPECTIVE};
    const auto contrast = [&] {
        (void)pipeline.render(scene, 1.0f, view, kDW, kDH);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, view, kDW, kDH));
        static int shotN = 0;
        if (const char* dir = std::getenv("ENGINE_TEST_SHOTS")) {
            Image copy = ImageCopy(img);
            ImageFlipVertical(&copy);
            ExportImage(copy, TextFormat("%s/dof%d.png", dir, shotN++));
            UnloadImage(copy);
        }
        long sum = 0;
        const int y = kDH / 2;
        for (int x = 20; x < kDW - 21; ++x) {
            const Color a = GetImageColor(img, x, y), b = GetImageColor(img, x + 1, y);
            sum += std::abs(a.g - b.g);
        }
        UnloadImage(img);
        return sum;
    };
    const long sharp = contrast();
    CameraComponent lensCam;
    lensCam.physical = true, lensCam.focalLength = 50.0f, lensCam.aperture = 1.4f, lensCam.focusDistance = 1.0f;
    lensCam.depthOfField = true, lensCam.maxBlur = 5.0f;
    const float aspect = static_cast<float>(kDW) / kDH;
    pipeline.setDepthOfField(lens::depthOfField(lensCam, aspect));
    const long blurred = contrast();
    lensCam.focusDistance = 20.0f;
    pipeline.setDepthOfField(lens::depthOfField(lensCam, aspect));
    const long focused = contrast();
    lensCam.autoFocus = true;
    pipeline.setDepthOfField(lens::depthOfField(lensCam, aspect));
    const long auto_ = contrast();
    std::printf("     depth of field: edge contrast %ld sharp, %ld focused at 1 m, %ld at 20 m, %ld autofocus\n", sharp, blurred, focused, auto_);
    check(blurred * 2 < sharp, "depth of field focused near blurs the far posts");
    check(focused * 4 > sharp * 3 && auto_ * 4 > sharp * 3, "focused on them (or autofocus) they stay sharp");
    check(pipeline.stats().postPasses >= 3, "depth of field runs its passes");
    pipeline.setDepthOfField(std::nullopt);

    // The depth effects compile.
    for (const char* fx : {"engine:post/Outline.post.glsl", "engine:post/HeightFog.post.glsl", "engine:post/ScanPulse.post.glsl"}) {
        settings.post.effects = {PostEffect::of(fx)};
        pipeline.configure(settings);
        const long before = contrast();
        (void)before;
        const auto& diag = materials.program(fx).diagnostics;
        for (const auto& d : diag) std::printf("     %s:%d %s\n", d.file.c_str(), d.line, d.message.c_str());
        check(std::ranges::none_of(diag, &shader::Diagnostic::error), TextFormat("%s compiles", fx));
    }
}

void screenEffects(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    scene.world().sky.enabled = false;
    scene.world().background = {20, 20, 24, 255};
    auto& reg = scene.registry();
    const entt::entity floor = scene.create("Floor");
    reg.emplace<MeshRenderer>(floor, assets.model("builtin:plane"), Color{120, 120, 120, 255});
    reg.get<TransformComponent>(floor).scale = {40, 1, 40};
    const entt::entity cube = scene.create("Red");
    reg.emplace<MeshRenderer>(cube, assets.model("builtin:cube"), Color{255, 30, 30, 255});
    reg.get<TransformComponent>(cube).position = {0, 1.0f, -3};
    ProjectSettings settings;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    constexpr int kW = 160, kH = 120;
    const auto shot = [&](const Camera3D& cam) {
        (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        return LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
    };
    const auto at = [&](const Image& img, const Camera3D& cam, Vector3 p) {
        const Vector2 sp = GetWorldToScreenEx(p, cam, kW, kH);
        return GetImageColor(img, static_cast<int>(sp.x), kH - 1 - static_cast<int>(sp.y));
    };
    const auto save = [&](Image img, const char* name) {
        if (const char* dir = std::getenv("ENGINE_TEST_SHOTS")) {
            ImageFlipVertical(&img);
            ExportImage(img, TextFormat("%s/%s.png", dir, name));
        }
    };

    const auto num = [](float x) {
        material::ParamValue v;
        v.v[0] = x;
        return v;
    };
    // Screen-space reflections: the red cube shows in a smooth floor.
    material::ParamValue smooth;
    smooth.v[0] = 0.05f;
    materials.instance("")->set("roughness", smooth);
    const Camera3D low{{0, 1.0f, 4}, {0, 0.4f, -3}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
    const Vector3 mirrored{0, -1.0f, -3}; // the cube (floating 0.5 m up), seen in the floor
    Image off = shot(low);
    settings.post.reflections.enabled = true;
    pipeline.configure(settings);
    Image on = shot(low);
    save(ImageCopy(on), "ssr");
    const Color a = at(off, low, mirrored), b = at(on, low, mirrored);
    std::printf("     reflections: the floor under the red cube %d,%d,%d -> %d,%d,%d\n", a.r, a.g, a.b, b.r, b.g, b.b);
    check(b.r - b.g > a.r - a.g + 10, "screen-space reflections show the red cube in a smooth floor");
    UnloadImage(off), UnloadImage(on);
    materials.instance("")->set("metallic", num(1.0f)); // a metal mirror: much more of it
    on = shot(low);
    const Color metal = at(on, low, mirrored);
    std::printf("     ...in smooth metal: %d,%d,%d\n", metal.r, metal.g, metal.b);
    check(metal.r - metal.g > b.r - b.g + 25, "smooth metal reflects more (the prepass keeps metal for it)");
    UnloadImage(on);
    materials.instance("")->reset("metallic");
    materials.instance("")->set("roughness", num(1.0f));
    on = shot(low);
    const Color rough = at(on, low, mirrored);
    check(rough.r - rough.g < a.r - a.g + 8, "a rough floor doesn't reflect");
    UnloadImage(on);
    materials.instance("")->reset("roughness");
    settings.post.reflections.enabled = false;

    // Light shafts: the bright sky behind the cube streaks over it toward the camera.
    scene.world().background = {255, 255, 255, 255};
    scene.world().environment.lightDir = {0, -0.15f, 1.0f}; // the sun low, straight ahead
    const Camera3D ahead{{0, 1.0f, 4}, {0, 1.6f, -3}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE};
    pipeline.configure(settings);
    off = shot(ahead);
    settings.post.lightShafts.enabled = true, settings.post.lightShafts.intensity = 1.5f;
    pipeline.configure(settings);
    on = shot(ahead);
    save(ImageCopy(on), "shafts");
    const Color s0 = at(off, ahead, {0, 1.2f, -2.49f}), s1 = at(on, ahead, {0, 1.2f, -2.49f});
    std::printf("     light shafts: the cube's face in front of the sun %d -> %d (green)\n", s0.g, s1.g);
    check(s1.g > s0.g + 20, "light shafts brighten what stands in front of the sun");
    UnloadImage(off), UnloadImage(on);
    settings.post.lightShafts.enabled = false;
    scene.world().background = {20, 20, 24, 255};

    // Soft particles: a card standing in the floor fades out toward it.
    using P = ParticleEmitter;
    const entt::entity e = scene.create("Puff");
    reg.get<TransformComponent>(e).position = {2.5f, 0.0f, 0};
    P& pe = reg.emplace<P>(e);
    pe.mode = P::Mode::Burst, pe.burstCount = 1, pe.burstInterval = 0.0f, pe.speed = 0.0f, pe.sizeStart = pe.sizeEnd = 2.0f, pe.sizeRandom = 0.0f;
    pe.lifetime = 100.0f, pe.fadeIn = 0.0f, pe.colorStart = pe.colorEnd = {40, 255, 40, 255};
    pe.material = std::string(P::kLit);
    material::ParamValue square;
    square.v[0] = 4;
    materials.instance(P::kLit)->set("shape", square);
    materials.instance(P::kLit)->set("softness", num(0.0f));
    particles::reset(reg, e);
    particles::update(reg, 1.0f / 60.0f);
    const Camera3D side{{2.5f, 0.6f, 6}, {2.5f, 0.3f, 0}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
    pipeline.configure(settings);
    materials.instance(P::kLit)->set("depthFade", num(0.0f));
    off = shot(side);
    save(ImageCopy(off), "hard");
    materials.instance(P::kLit)->set("depthFade", num(1.5f));
    on = shot(side);
    save(ImageCopy(on), "soft");
    const Color hard = at(off, side, {2.5f, 0.05f, 0}), soft = at(on, side, {2.5f, 0.05f, 0}), high = at(on, side, {2.5f, 0.9f, 0});
    // The card is green (little red); the floor behind it is lit grey: red shows how much floor shows through.
    std::printf("     soft particles: red just above the floor %d hard, %d soft (%d higher up)\n", hard.r, soft.r, high.r);
    check(soft.r > hard.r + 50 && high.r + 50 < soft.r, "soft particles fade out where they meet the floor, not higher up");
    UnloadImage(off), UnloadImage(on);
    for (const char* k : {"shape", "softness", "depthFade"}) materials.instance(P::kLit)->reset(k);
    reg.destroy(e);

    // Post Process components: the highest priority applying at the camera replaces the project's.
    const Camera3D view{{0, 2, 6}, {0, 0.5f, -3}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
    const auto bright = [&] {
        Image img = shot(view);
        const Color c = at(img, view, {0, 0, 1});
        UnloadImage(img);
        return c.r + c.g + c.b;
    };
    const int plain = bright();
    const entt::entity low1 = scene.create("Dim"), high1 = scene.create("Bright"), box = scene.create("Box");
    PostProcess dim;
    dim.overrides.exposure = true, dim.exposure = 0.3f;
    reg.emplace<PostProcess>(low1, dim);
    const int dimmed = bright();
    PostProcess hot = dim;
    hot.exposure = 3.0f, hot.priority = 1;
    reg.emplace<PostProcess>(high1, hot);
    const int boosted = bright();
    reg.get<PostProcess>(high1).priority = -1;
    const int back = bright();
    std::printf("     post process: %d plain, %d dim, %d with a brighter higher priority, %d when it drops below\n", plain, dimmed, boosted, back);
    check(dimmed + 60 < plain && boosted > plain + 60 && back == dimmed, "Post Process: it applies, and the highest priority wins");
    reg.destroy(low1), reg.destroy(high1);
    PostProcess bounded = hot;
    bounded.unbound = false;
    reg.emplace<PostProcess>(box, bounded);
    reg.get<TransformComponent>(box).position = {20, 0, 0}, reg.get<TransformComponent>(box).scale = {4, 4, 4};
    const int outside = bright();
    reg.get<TransformComponent>(box).position = view.position;
    const int inside = bright();
    check(outside == plain && inside > plain + 60, "a bounded one applies only with the camera inside its box");
    PostProcess& bv = reg.get<PostProcess>(box);
    bv.overrides = {}, bv.overrides.lightShafts = true, bv.settings.lightShafts.enabled = true;
    (void)bright();
    check(pipeline.stats().postPasses > 2, "its sections switch passes on (light shafts here)");
}

void lightsAndDither(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    scene.world().sky.enabled = false;
    scene.world().background = {0, 0, 0, 255};
    scene.world().sky.timeOfDay = 0.0f; // night: the sun out of it
    auto& reg = scene.registry();
    const entt::entity floor = scene.create("Floor");
    reg.emplace<MeshRenderer>(floor, assets.model("builtin:plane"), Color{200, 200, 200, 255});
    reg.get<TransformComponent>(floor).scale = {20, 1, 20};
    ProjectSettings settings;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    constexpr int kW = 120, kH = 90;
    const Camera3D cam{{0, 4, 6}, {0, 0, 0}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
    const auto centre = [&] {
        (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        const Color c = GetImageColor(img, kW / 2, kH / 2);
        UnloadImage(img);
        return c.r + c.g + c.b;
    };
    const int dark = centre();
    const entt::entity lamp = scene.create("Lamp");
    reg.get<TransformComponent>(lamp).position = {0, 1, 0};
    reg.emplace<Light>(lamp, Light{{255, 255, 255, 255}, 10.0f, 8.0f, 0.1f, 0.0f});
    const int lit = centre();
    std::printf("     floor under a light: %d -> %d\n", dark, lit);
    check(lit > dark + 60, "a Light component lights the floor under it");
    reg.destroy(lamp);

    using P = ParticleEmitter;
    const auto& diag = materials.program(P::kDithered).diagnostics;
    for (const auto& d : diag) std::printf("     %s:%d %s\n", d.file.c_str(), d.line, d.message.c_str());
    check(std::ranges::none_of(diag, &shader::Diagnostic::error) && materials.instanceable(P::kDithered) && materials.blend(P::kDithered) == shader::Blend::Opaque,
          "Particle Dithered compiles (instanced) and doesn't blend");
    scene.world().sky.enabled = false;
    const entt::entity e = scene.create("Dust");
    reg.get<TransformComponent>(e).position = {0, 1, 0};
    P& p = reg.emplace<P>(e);
    p.mode = P::Mode::Burst, p.burstCount = 1, p.burstInterval = 0.0f, p.speed = 0.0f, p.sizeStart = p.sizeEnd = 3.0f, p.sizeRandom = 0.0f;
    p.lifetime = 100.0f, p.fadeIn = 0.0f, p.colorStart = p.colorEnd = {255, 40, 40, 128}; // half see-through
    p.material = P::kDithered;
    material::ParamValue square;
    square.v[0] = 4; // Square, hard edge: the same alpha all over
    materials.instance(P::kDithered)->set("shape", square);
    material::ParamValue hard;
    hard.v[0] = 0.0f;
    materials.instance(P::kDithered)->set("softness", hard);
    const Vector2 card = GetWorldToScreenEx({0, 1, 0}, cam, kW, kH);
    const int cx = static_cast<int>(card.x), cy = kH - 1 - static_cast<int>(card.y); // render textures read back upside down
    const auto shot = [&] {
        (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        return LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
    };
    reg.get<P>(e).playing = false;
    particles::update(reg, 1.0f / 60.0f);
    Image without = shot();
    reg.get<P>(e).playing = true;
    particles::reset(reg, e);
    particles::update(reg, 1.0f / 60.0f);
    Image with = shot();
    int drawn = 0, left = 0;
    for (int y = cy - 8; y < cy + 8; ++y)
        for (int x = cx - 8; x < cx + 8; ++x) {
            const Color a = GetImageColor(without, x, y), b = GetImageColor(with, x, y);
            (std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b) > 30 ? drawn : left) += 1;
        }
    if (const char* dir = std::getenv("ENGINE_TEST_SHOTS")) {
        ImageFlipVertical(&with);
        ExportImage(with, TextFormat("%s/dither.png", dir));
    }
    UnloadImage(without), UnloadImage(with);
    std::printf("     dithered half-alpha card: %d pixels drawn, %d left out\n", drawn, left);
    check(drawn > 100 && left > 100, "a half see-through dithered card: about half its pixels drawn, the rest left out");
    materials.instance(P::kDithered)->reset("shape"), materials.instance(P::kDithered)->reset("softness");
}

/// The debug overlay: debug drawing (on top or hidden by walls, channels), "Debug only" meshes (no
/// shadow, no GI) and collision show only in views that ask for them, after post processing.
void debugOverlay(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    scene.world().sky.enabled = false;
    scene.world().environment.lightDir = {1.0f, -0.6f, 0.5f};
    auto& reg = scene.registry();
    const entt::entity floor = scene.create("Floor");
    reg.get<TransformComponent>(floor).position = {0, -0.5f, 0};
    reg.get<TransformComponent>(floor).scale = {30, 1, 30};
    reg.emplace<MeshRenderer>(floor, MeshRenderer{assets.model("builtin:cube"), GRAY, "", true});
    const entt::entity marker = scene.create("Marker");
    reg.get<TransformComponent>(marker).position = {0, 1.5f, 0};
    reg.get<TransformComponent>(marker).scale = {2, 3, 2};
    MeshRenderer mr{assets.model("builtin:cube"), Color{255, 0, 255, 255}, "", true};
    mr.visibleTo = Visibility::Debug;
    reg.emplace<MeshRenderer>(marker, mr);
    const entt::entity crate = scene.create("Crate");
    reg.get<TransformComponent>(crate).position = {-4, 0.5f, 0};
    reg.emplace<Collider>(crate);

    ProjectSettings settings;
    settings.lighting.method = Illumination::CascadedShadows;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    constexpr int kW = 320, kH = 180;
    const Camera3D cam{{8, 9, 12}, {0, 0.5f, 0}, {0, 1, 0}, 50, CAMERA_PERSPECTIVE};
    const auto shot = [&](const ViewOptions& v) {
        pipeline.setView(v);
        (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        const auto* p = static_cast<const unsigned char*>(img.data);
        std::vector<unsigned char> out(p, p + kW * kH * 4);
        UnloadImage(img);
        return out;
    };
    const auto count = [](const std::vector<unsigned char>& px, Color c) { // pixels of exactly this colour
        size_t n = 0;
        for (size_t i = 0; i < px.size(); i += 4) n += px[i] == c.r && px[i + 1] == c.g && px[i + 2] == c.b;
        return n;
    };
    const auto magentaish = [](const std::vector<unsigned char>& px) {
        size_t n = 0;
        for (size_t i = 0; i < px.size(); i += 4) n += px[i] > 150 && px[i + 1] < 90 && px[i + 2] > 150;
        return n;
    };
    const auto at = [&](Vector3 world) {
        const Vector2 s = GetWorldToScreenEx(world, cam, kW, kH);
        return (static_cast<size_t>(kH - 1 - static_cast<int>(s.y)) * kW + static_cast<size_t>(s.x)) * 4;
    };
    ViewOptions game, debug;
    debug.debugDrawing = debug.debugMeshes = debug.collision = true;

    const Color red{255, 0, 0, 255}, cyan{0, 255, 255, 255}, yellow{255, 255, 0, 255};
    scene.debug().line({-6, 0.2f, 3}, {6, 0.2f, 3}, {.color = red, .onTop = true});
    scene.debug().line({0, 1.5f, -6}, {0, 1.5f, -2}, {.color = cyan}); // behind the marker box: hidden by it
    scene.debug().sphere({3, 1, 4}, 0.7f, {.color = yellow, .channel = "ai"});
    const auto off = shot(game), on = shot(debug);
    std::printf("     red line %zu px (overlay off %zu), yellow 'ai' sphere %zu px, magenta marker %zu px (off %zu)\n", count(on, red), count(off, red),
                count(on, yellow), magentaish(on), magentaish(off));
    if constexpr (DebugDraw::kEnabled) check(count(off, red) == 0 && count(on, red) > 50, "debug drawing shows only with the overlay, in its exact colour (after post)");
    else check(count(on, red) == 0, "a build without dev tools draws no debug shapes, overlay or not");
    check(magentaish(off) == 0 && magentaish(on) > 150, "a Debug only mesh shows only in debug views");
    debug.hiddenChannels = {"ai"};
    const auto noAi = shot(debug);
    check(count(noAi, yellow) == 0 && (count(on, yellow) > 20 || !DebugDraw::kEnabled), "a hidden channel's shapes don't draw");
    debug.hiddenChannels.clear();

    // The marker in debug view casts no shadow: the floor behind it (along the sun) is as bright as without it.
    const size_t behind = at({3.0f, 0.0f, 1.5f});
    reg.get<MeshRenderer>(marker).visibleTo = Visibility::Everyone;
    const auto solid = shot(game);
    reg.get<MeshRenderer>(marker).visibleTo = Visibility::Debug;
    std::printf("     floor behind the marker: %d debug-only, %d as a normal mesh, %d hidden\n", on[behind], solid[behind], off[behind]);
    check(std::abs(on[behind] - off[behind]) < 4 && solid[behind] + 20 < off[behind], "...and casts no shadow (a normal mesh there would)");
    check(collectStaticGeometry(scene, materials).size() == 1, "...nor counts as static geometry for GI");
    Scene loaded(assets);
    scene_io::fromJson(loaded, scene_io::toJson(scene));
    bool debugOnly = false;
    for (auto [x, m] : loaded.registry().view<const MeshRenderer>().each()) debugOnly |= m.visibleTo == Visibility::Debug;
    check(debugOnly, "\"Debug only\" saves and loads");

    // Collision: blue-ish static collider wires around the crate spot, only when asked.
    const auto blueish = [](const std::vector<unsigned char>& px) {
        size_t n = 0;
        for (size_t i = 0; i < px.size(); i += 4) n += px[i] == 90 && px[i + 1] == 170 && px[i + 2] == 255;
        return n;
    };
    check(blueish(off) == 0 && blueish(on) > 20, "collision draws as physics builds it, only when asked");
    scene.debug().beginStep(1 / 60.0f);
    check(count(shot(debug), red) == 0, "one-tick shapes are gone after the next tick");
}

/// Volumetric clouds: a sky looking up gets clouds (some of it whiter, some still blue), the ground in front
/// of them doesn't change, and they're steady from frame to frame once the history has built up.
void volumetricClouds(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    auto& reg = scene.registry();
    const entt::entity floor = scene.create("Floor");
    reg.get<TransformComponent>(floor).position = {0, -0.5f, 0};
    reg.get<TransformComponent>(floor).scale = {40, 1, 40};
    reg.emplace<MeshRenderer>(floor, MeshRenderer{assets.model("builtin:cube"), GRAY, "", true});
    ProjectSettings settings;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    const int kW = std::getenv("RENDER_TEST_PNG") ? 960 : 480, kH = kW * 9 / 16; // bigger when looking at it
    const Camera3D cam{{0, 2, 0}, {0, 9, 20}, {0, 1, 0}, 70, CAMERA_PERSPECTIVE}; // ground at the bottom, sky above
    scene.world().clouds.shadows = false; // first just the clouds themselves (their shadow comes last)
    scene.world().clouds.layers[0].coverage = 0.42f; // broken: hardly any overcast dimming the sun (cloudOvercast has its own test)
    const auto shot = [&](bool on, int frames) {
        scene.world().clouds.enabled = on;
        for (int i = 0; i < frames - 1; ++i) (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        static int shotNumber = 0;
        if (const char* dir = std::getenv("RENDER_TEST_PNG")) ExportImage(img, TextFormat("%s/clouds_%d_%s.png", dir, shotNumber++, on ? "on" : "off"));
        const auto* p = static_cast<const unsigned char*>(img.data);
        std::vector<unsigned char> px(p, p + kW * kH * 4);
        UnloadImage(img);
        return px;
    };
    const auto off = shot(false, 2), on = shot(true, 24), again = shot(true, 1);
    // A render target read back is upside down: row 0 is the bottom of the view (the ground).
    const auto region = [&](const std::vector<unsigned char>& a, const std::vector<unsigned char>& b, int y0, int y1) {
        double diff = 0;
        for (int y = y0; y < y1; ++y)
            for (int x = 0; x < kW; ++x)
                for (int c = 0; c < 3; ++c) diff += std::abs(a[(y * kW + x) * 4 + c] - b[(y * kW + x) * 4 + c]);
        return diff / ((y1 - y0) * kW * 3);
    };
    const double sky = region(off, on, kH * 2 / 3, kH), ground = region(off, on, 0, kH / 6), flicker = region(on, again, kH * 2 / 3, kH);
    std::printf("     sky changed by %.1f, ground by %.1f, frame to frame %.2f (0..255 per channel)\n", sky, ground, flicker);
    check(sky > 4.0, "clouds show in the sky");
    // The editor shows the image blended: anywhere below 255, its dark panel shows through (black clouds). Without
    // post processing the scene target itself is the image.
    ProjectSettings raw = settings;
    raw.post.enabled = false;
    RenderPipeline plain(materials);
    plain.configure(raw);
    for (int i = 0; i < 23; ++i) (void)plain.render(scene, 1.0f, cam, kW, kH);
    Image rawImg = LoadImageFromTexture(plain.render(scene, 1.0f, cam, kW, kH));
    int minAlpha = 255;
    for (int i = 0; i < kW * kH; ++i) minAlpha = std::min<int>(minAlpha, static_cast<const unsigned char*>(rawImg.data)[i * 4 + 3]);
    UnloadImage(rawImg);
    std::printf("     lowest alpha in the image with clouds: %d\n", minAlpha);
    check(minAlpha == 255, "the image stays opaque under the clouds (they blend into colour, not alpha)");
    check(ground < 0.5, "...not over the ground in front of them");
    check(flicker < 1.5, "...and hold still from frame to frame (temporal accumulation)");

    // No ghosts: a box in front of the clouds, then moved away; three frames later the sky where it was is close
    // to the settled sky (before: the history kept the box's outline, the clouds fading back in over dozens of frames).
    scene.world().clouds.layers[0].coverage = 0.85f; // plenty of cloud behind it
    const entt::entity blocker = scene.create("Blocker");
    reg.get<TransformComponent>(blocker).position = {0, 12, 30};
    reg.get<TransformComponent>(blocker).scale = {12, 8, 1};
    reg.emplace<MeshRenderer>(blocker, MeshRenderer{assets.model("builtin:cube"), DARKGRAY, "", false});
    (void)shot(true, 30);
    reg.get<TransformComponent>(blocker).position = {0, -50, 30}; // gone (under the floor)
    const auto after = shot(true, 3), settled = shot(true, 30);
    // Where the box was: the middle of the view (rows are bottom-up), its middle third across.
    double ghost = 0;
    for (int y = kH * 2 / 5; y < kH * 3 / 5; ++y)
        for (int x = kW / 3; x < kW * 2 / 3; ++x)
            for (int c = 0; c < 3; ++c) ghost += std::abs(after[(y * kW + x) * 4 + c] - settled[(y * kW + x) * 4 + c]);
    ghost /= (kH / 5) * (kW / 3) * 3.0;
    std::printf("     where a box left the sky, 3 frames on: %.2f from settled (0..255 per channel)\n", ghost);
    check(ghost < 3.0, "objects moving in front of the clouds leave no ghost");
    scene.destroy(blocker);
    scene.world().clouds.layers[0].coverage = 0.45f;

    // A cloud bank along a spline, low over the level, with the sky layer off: only it.
    scene.world().clouds.layerCount = 0;
    const entt::entity bank = scene.create("Bank");
    reg.get<TransformComponent>(bank).position = {0, 40, 160};
    reg.emplace<Spline>(bank, Spline{{{{-80, 0, 0}, 1.0f}, {{0, 10, -10}, 1.4f}, {{80, 0, 0}, 1.0f}}, false});
    reg.emplace<CloudBank>(bank, CloudBank{.width = 60.0f, .height = 40.0f});
    const auto none = [&] { reg.remove<CloudBank>(bank); auto px = shot(true, 2); reg.emplace<CloudBank>(bank, CloudBank{.width = 60.0f, .height = 40.0f}); return px; }();
    const auto banked = shot(true, 24);
    const double bankDiff = region(none, banked, kH / 3, kH);
    std::printf("     a spline cloud bank changes the sky by %.1f\n", bankDiff);
    check(bankDiff > 1.0, "a CloudBank along a spline shows, with the sky layer off");

    // Their shadow on the ground: an overcast layer darkens the floor, less with shadows off.
    scene.world().clouds.layerCount = 1, scene.world().clouds.layers[0].coverage = 0.9f;
    const auto brightness = [&](const std::vector<unsigned char>& a) {
        double sum = 0;
        for (int y = 0; y < kH / 6; ++y)
            for (int x = 0; x < kW; ++x) sum += a[(y * kW + x) * 4] + a[(y * kW + x) * 4 + 1] + a[(y * kW + x) * 4 + 2];
        return sum / (kH / 6 * kW * 3);
    };
    scene.world().clouds.shadows = false;
    const double lit = brightness(shot(true, 4));
    scene.world().clouds.shadows = true;
    const double shaded = brightness(shot(true, 4));
    std::printf("     floor %.1f without cloud shadows, %.1f with\n", lit, shaded);
    check(shaded < lit - 2.0, "the clouds shade the ground");

    // Three layers (low, middle, high) and the breakup; then a storm cloud with an anvil, on its own.
    scene.world().clouds.shadows = false, scene.world().clouds.layers[0].coverage = 0.45f;
    reg.remove<CloudBank>(bank);
    const auto oneLayer = shot(true, 12);
    scene.world().clouds.layerCount = 3;
    const auto threeLayers = shot(true, 24);
    const double layered = region(oneLayer, threeLayers, kH * 2 / 3, kH);
    std::printf("     three layers change the sky by %.1f over one\n", layered);
    check(layered > 1.0, "the middle and high layers show");
    scene.world().clouds.layerCount = 0;
    const entt::entity storm = scene.create("Storm");
    reg.get<TransformComponent>(storm).position = {0, 4200, 12000};
    reg.emplace<CloudBank>(storm, CloudBank{.width = 3500.0f, .height = 7000.0f, .density = 2.0f, .fill = 0.9f, .detail = 0.3f, .flatBase = 0.8f, .anvil = 0.85f});
    const auto stormy = shot(true, 24);
    const double stormDiff = region(none, stormy, kH / 3, kH);
    std::printf("     a storm cloud changes the sky by %.1f\n", stormDiff);
    check(stormDiff > 1.0, "a CloudBank with an anvil (Create > Storm Cloud) shows");
}

/// World Settings > Weather: open ground goes wet (darker, glossier), the ground under a roof stays dry, rain falls
/// around the camera; and fog reaches over the sky.
/// Clouds lit by a low sun: sunlit sides bright, the rest shaded (before, the sky's light drowned the sun's: flat grey).
/// Self Shadows off flattens them.
void cloudLighting(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    ProjectSettings settings;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    const int kW = 320, kH = 180;
    auto& w = scene.world();
    w.sky.timeOfDay = 7.4f;
    w.clouds.enabled = true, w.clouds.shadows = false;
    w.clouds.layers[0].coverage = 0.5f;
    const Vector3 sun = evaluateSky(w.sky, 0.0).sunDir, side = Vector3Normalize({sun.z, 0, -sun.x});
    const Camera3D cam{{0, 2, 0}, Vector3Add({0, 8, 0}, Vector3Scale(side, 20)), {0, 1, 0}, 70, CAMERA_PERSPECTIVE};
    const auto shade = [&](const char* name) { // the clouds' mean brightness (the upper half, read back upside down; not blue sky)
        for (int i = 0; i < 23; ++i) (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        if (const char* dir = std::getenv("RENDER_TEST_PNG")) ExportImage(img, TextFormat("%s/cloudlight_%s.png", dir, name));
        const auto* p = static_cast<const unsigned char*>(img.data);
        double sum = 0;
        int n = 0;
        for (int i = kW * (kH / 2); i < kW * kH; ++i) {
            if (p[i * 4 + 2] - p[i * 4] > 40) continue; // blue sky: only the clouds count
            const double l = 0.3 * p[i * 4] + 0.59 * p[i * 4 + 1] + 0.11 * p[i * 4 + 2];
            sum += l, ++n;
        }
        UnloadImage(img);
        return n ? sum / n : 0.0;
    };
    const double lit = shade("self");
    w.clouds.selfShadows = false;
    const double flat = shade("flat");
    std::printf("     the clouds' brightness: %.1f self-shadowed, %.1f without\n", lit, flat);
    check(lit < flat - 15.0 && lit > 100.0, "clouds shade themselves (Self Shadows: greyer away from the sun, not black); brighter and flatter without");
}

void weatherAndFog(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    auto& reg = scene.registry();
    const entt::entity floor = scene.create("Floor");
    reg.get<TransformComponent>(floor).position = {0, -0.5f, 0};
    reg.get<TransformComponent>(floor).scale = {40, 1, 40};
    reg.emplace<MeshRenderer>(floor, MeshRenderer{assets.model("builtin:cube"), LIGHTGRAY, "", true});
    const entt::entity roof = scene.create("Roof");
    reg.get<TransformComponent>(roof).position = {3, 2.5f, 6};
    reg.get<TransformComponent>(roof).scale = {4, 0.1f, 4};
    reg.emplace<MeshRenderer>(roof, MeshRenderer{assets.model("builtin:cube"), GRAY, "", true});
    ProjectSettings settings;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    const int kW = std::getenv("RENDER_TEST_PNG") ? 960 : 480, kH = kW * 9 / 16;
    const Camera3D cam{{0, 1.7f, -4}, {0, 0.2f, 6}, {0, 1, 0}, 70, CAMERA_PERSPECTIVE}; // under the roof's height: the ground below it shows
    WeatherSettings& w = scene.world().weather;
    const auto shot = [&](const char* name, int frames = 2) {
        for (int i = 0; i < frames - 1; ++i) (void)pipeline.render(scene, 1.0f, cam, kW, kH);
        for (int i = 0; i < 100 && pipeline.weather().snowPending(); ++i) (void)pipeline.render(scene, 1.0f, cam, kW, kH); // the snow all built
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
        if (const char* dir = std::getenv("RENDER_TEST_PNG")) ExportImage(img, TextFormat("%s/weather_%s.png", dir, name));
        const auto* p = static_cast<const unsigned char*>(img.data);
        std::vector<unsigned char> px(p, p + kW * kH * 4);
        UnloadImage(img);
        return px;
    };
    // Mean brightness in a small square around where a world point lands (rows are bottom-up).
    const auto at = [&](const std::vector<unsigned char>& px, Vector3 world) {
        const Vector2 s = GetWorldToScreenEx(world, cam, kW, kH);
        const int cx = static_cast<int>(s.x), cy = kH - 1 - static_cast<int>(s.y);
        double sum = 0;
        int n = 0;
        for (int y = cy - 4; y <= cy + 4; ++y)
            for (int x = cx - 4; x <= cx + 4; ++x, ++n)
                for (int c = 0; c < 3; ++c) sum += px[static_cast<size_t>((y * kW + x) * 4 + c)];
        return sum / (n * 3);
    };
    const Vector3 open{-3, 0, 6}, covered{3, 0, 6};
    const auto dry = shot("dry");
    w.enabled = true, w.rain = 0.0f, w.wetness = 1.0f;
    const auto wet = shot("wet", 3);
    std::printf("     open ground %.1f dry, %.1f wet; under the roof %.1f dry, %.1f wet\n", at(dry, open), at(wet, open), at(dry, covered), at(wet, covered));
    check(at(wet, open) < at(dry, open) - 8.0, "rain wets open ground (darker)");
    check(std::abs(at(wet, covered) - at(dry, covered)) < 3.0, "...but not the ground under a roof (the shelter map)");
    // Puddles (WetAsphalt): flat mirrors among the darkened ground, so some of the floor gets brighter when wet.
    const auto brighter = [&](const std::vector<unsigned char>& a, const std::vector<unsigned char>& b) {
        int n = 0, up = 0; // the open floor in the lower third (rows are bottom-up)
        for (int y = 0; y < kH / 3; ++y)
            for (int x = 0; x < kW / 2; ++x, ++n) {
                const size_t i = static_cast<size_t>((y * kW + x) * 4);
                up += b[i] + b[i + 1] + b[i + 2] > a[i] + a[i + 1] + a[i + 2] + 30;
            }
        return static_cast<double>(up) / n;
    };
    reg.get<MeshRenderer>(floor).material = "materials/WetAsphalt.mat.json";
    const entt::entity crate = scene.create("Crate");
    reg.get<TransformComponent>(crate).position = {-1.2f, 0.5f, 2.5f};
    reg.emplace<MeshRenderer>(crate, MeshRenderer{assets.model("builtin:cube"), WHITE, "materials/WetWood.mat.json", false});
    w.enabled = false;
    const auto dryAsphalt = shot("asphalt_dry", 3);
    w.enabled = true, w.rain = 0.0f, w.wetness = 1.0f;
    const auto puddles = shot("puddles", 3);
    std::printf("     puddles: %.1f%% of the open floor brighter when wet (plain material: %.1f%%)\n", brighter(dryAsphalt, puddles) * 100.0,
                brighter(dry, wet) * 100.0);
    check(brighter(dryAsphalt, puddles) > 0.03 && brighter(dryAsphalt, puddles) > brighter(dry, wet) * 3.0, "puddles pool on the ground (WetAsphalt)");
    // Drops and drips (WetWood): the crate's faces change as it rains on them (not just the streaks in front).
    w.rain = 1.0f;
    const auto onCrate = [&](const std::vector<unsigned char>& a, const std::vector<unsigned char>& b) {
        const Vector2 c = GetWorldToScreenEx({-1.2f, 0.5f, 2.5f}, cam, kW, kH);
        double d = 0;
        int n = 0;
        for (int y = kH - 1 - static_cast<int>(c.y) - 12; y < kH - 1 - static_cast<int>(c.y) + 12; ++y)
            for (int x = static_cast<int>(c.x) - 12; x < static_cast<int>(c.x) + 12; ++x, ++n)
                for (int k = 0; k < 3; ++k) d += std::abs(a[static_cast<size_t>((y * kW + x) * 4 + k)] - b[static_cast<size_t>((y * kW + x) * 4 + k)]);
        return d / (n * 3);
    };
    const auto rainOnProps = shot("props_rain", 3);
    std::printf("     drops and drips change the crate by %.1f\n", onCrate(puddles, rainOnProps));
    check(onCrate(puddles, rainOnProps) > 0.8, "drops and drips on props in the rain (WetWood)");
    reg.destroy(crate);
    reg.get<MeshRenderer>(floor).material = "";

    // Wind: rain blown toward the camera over a wall leaves a dry strip on the camera's side of it.
    const entt::entity wall = scene.create("Wall");
    reg.get<TransformComponent>(wall).position = {-2.0f, 1.0f, 8.0f};
    reg.get<TransformComponent>(wall).scale = {3.0f, 2.0f, 0.3f};
    reg.emplace<MeshRenderer>(wall, MeshRenderer{assets.model("builtin:cube"), GRAY, "", true});
    const Vector3 lee{-2.0f, 0.0f, 7.0f}; // a 2 m wall, rain at ~60 degrees: ~3 m of dry ground
    w.enabled = false;
    const auto dryWall = shot("wall_dry", 3);
    w.enabled = true, w.rain = 0.0f, w.wetness = 1.0f, w.slant = {0.0f, 0.0f};
    const auto calm = shot("wall_calm", 3);
    w.slant = {0.0f, -15.0f}; // blowing toward the camera (-z)
    const auto windy = shot("wall_windy", 3);
    std::printf("     behind a wall: %.1f dry, %.1f wet without wind, %.1f wet with it blowing over\n", at(dryWall, lee), at(calm, lee), at(windy, lee));
    check(at(calm, lee) < at(dryWall, lee) - 8.0 && std::abs(at(windy, lee) - at(dryWall, lee)) < 3.0, "wind-blown rain: a wall upwind keeps the ground behind it dry");
    w.slant = WeatherSettings{}.slant;
    reg.destroy(wall);

    w.wetness = 0.0f, w.rain = 1.0f;
    const auto raining = shot("rain", 3);
    double diff = 0;
    for (size_t i = 0; i < dry.size(); i += 4)
        for (int c = 0; c < 3; ++c) diff += std::abs(raining[i + c] - dry[i + c]);
    diff /= kW * kH * 3.0;
    std::printf("     rain: %d drops and splashes drawn, %.2f image change\n", pipeline.weather().instances(), diff);
    check(pipeline.weather().instances() > 5000 && diff > 0.3, "rain falls around the camera");
    Scene loaded(assets);
    w.enabled = true, w.rain = 0.25f;
    scene_io::fromJson(loaded, scene_io::toJson(scene));
    check(loaded.world().weather.enabled && std::abs(loaded.world().weather.rain - 0.25f) < 1e-4f, "World Settings > Weather saves and loads");
    w.enabled = false;

    // Snow: open ground turns white, the ground under the roof doesn't; caps stand on the static meshes; flakes fall.
    const entt::entity crate2 = scene.create("Crate");
    reg.get<TransformComponent>(crate2).position = {0.8f, 0.5f, 2.0f}; // clear of the lines to both test spots
    reg.emplace<MeshRenderer>(crate2, MeshRenderer{assets.model("builtin:cube"), Color{120, 90, 60, 255}, "", true});
    w.enabled = false;
    const auto bare = shot("snow_bare", 3);
    w.enabled = true, w.rain = 0.0f, w.wetness = 0.0f, w.snow = 1.0f, w.snowCover = 1.0f, w.snowDepth = 0.2f, w.slant = {0.0f, 0.0f};
    const auto snowy = shot("snow", 3);
    std::printf("     snow: open ground %.1f -> %.1f, under the roof %.1f -> %.1f; %zu snow caps, %d flakes and drops\n", at(bare, open), at(snowy, open),
                at(bare, covered), at(snowy, covered), pipeline.weather().snowDraws().size(), pipeline.weather().instances());
    check(at(snowy, open) > at(bare, open) + 15.0, "snow lies on open ground (white)");
    const size_t caps = pipeline.weather().snowDraws().size();
    const int flakes = pipeline.weather().instances();
    w.snow = 0.0f; // lying, not falling: no flake in the way of the spot under the roof
    const auto lying = shot("snow_lying", 2);
    w.snow = 1.0f;
    std::printf("     snow lying, none falling: under the roof %.1f\n", at(lying, covered));
    check(at(lying, covered) < at(bare, covered) + 6.0, "...not under the roof, nor blown in under it (On Walls & Lee): no whiter there"); // (the roof's shadow edge shifts onto the raised snow)
    check(caps > 0 && flakes > 3000, "snow caps stand on the static meshes, and flakes fall");
    Scene snowLoaded(assets);
    scene_io::fromJson(snowLoaded, scene_io::toJson(scene));
    check(std::abs(snowLoaded.world().weather.snowCover - 1.0f) < 1e-4f && std::abs(snowLoaded.world().weather.snowDepth - 0.2f) < 1e-4f, "snow settings save and load");
    w = WeatherSettings{};
    reg.destroy(crate2);

    // Fog over the sky: looking up, the sky turns toward the fog color with a fog height, and not at height 0.
    const Camera3D up{{0, 2, 0}, {0, 12, 10}, {0, 1, 0}, 70, CAMERA_PERSPECTIVE};
    const auto skyShot = [&](float height) {
        scene.world().environment.fogDensity = 0.004f, scene.world().environment.fogHeight = height;
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, up, kW, kH));
        if (const char* dir = std::getenv("RENDER_TEST_PNG")) ExportImage(img, TextFormat("%s/skyfog_%.0f.png", dir, height));
        const auto* p = static_cast<const unsigned char*>(img.data);
        std::vector<unsigned char> px(p, p + kW * kH * 4);
        UnloadImage(img);
        return px;
    };
    const auto clear = skyShot(0.0f), fogged = skyShot(600.0f);
    double skyDiff = 0;
    for (int y = kH * 3 / 4; y < kH; ++y)
        for (int x = 0; x < kW; ++x)
            for (int c = 0; c < 3; ++c) skyDiff += std::abs(fogged[(y * kW + x) * 4 + c] - clear[(y * kW + x) * 4 + c]);
    skyDiff /= (kH / 4) * kW * 3.0;
    std::printf("     fog 600 m deep changes the sky by %.1f\n", skyDiff);
    check(skyDiff > 3.0, "fog reaches over the sky");
    scene.world().environment.fogDensity = 0.0f;

    // Rain shafts: a raining storm cloud on the horizon gets a curtain under it.
    scene.world().clouds.enabled = true, scene.world().clouds.layerCount = 0, scene.world().clouds.shadows = false;
    const entt::entity storm = scene.create("Storm");
    reg.get<TransformComponent>(storm).position = {0, 3000, 9000};
    reg.emplace<CloudBank>(storm, CloudBank{.width = 3500.0f, .height = 7000.0f, .density = 2.0f, .fill = 0.9f, .detail = 0.3f, .flatBase = 0.8f,
                                            .anvil = 0.85f, .rain = 0.8f});
    const Camera3D level{{0, 2, 0}, {0, 3, 10}, {0, 1, 0}, 70, CAMERA_PERSPECTIVE};
    const auto stormShot = [&](float shafts) {
        w.enabled = true, w.rain = 0.0f, w.shafts = shafts;
        for (int i = 0; i < 23; ++i) (void)pipeline.render(scene, 1.0f, level, kW, kH);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, level, kW, kH));
        if (const char* dir = std::getenv("RENDER_TEST_PNG")) ExportImage(img, TextFormat("%s/shafts_%.0f.png", dir, shafts));
        const auto* p = static_cast<const unsigned char*>(img.data);
        std::vector<unsigned char> px(p, p + kW * kH * 4);
        UnloadImage(img);
        return px;
    };
    const auto dryStorm = stormShot(0.0f), wetStorm = stormShot(2.0f);
    double shaftDiff = 0; // just above the horizon, the middle third: under the storm
    for (int y = kH / 2; y < kH * 3 / 5; ++y)
        for (int x = kW / 3; x < kW * 2 / 3; ++x)
            for (int c = 0; c < 3; ++c) shaftDiff += std::abs(wetStorm[(y * kW + x) * 4 + c] - dryStorm[(y * kW + x) * 4 + c]);
    shaftDiff /= (kH / 10) * (kW / 3) * 3.0;
    std::printf("     rain shafts change the sky under a storm by %.1f\n", shaftDiff);
    check(shaftDiff > 1.0, "a raining CloudBank casts rain shafts");
}

/// Culling uses the mesh's own box: a stretched cylinder (whose model carries a -0.5 offset in model.transform) seen
/// only at its top is drawn. (Its box was offset twice, half its height too low, and culled.)
void cullingStretched(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    auto& reg = scene.registry();
    const entt::entity post = scene.create("Post");
    reg.get<TransformComponent>(post).position = {0, 2.5f, 5};
    reg.get<TransformComponent>(post).scale = {0.6f, 5.0f, 0.6f};
    reg.emplace<MeshRenderer>(post, MeshRenderer{assets.model("builtin:cylinder"), RED, "", true});
    ProjectSettings settings;
    settings.post.enabled = false;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    const int kW = 320, kH = 180;
    const Camera3D cam{{0, 6, 0}, {0, 8, 5}, {0, 1, 0}, 70, CAMERA_PERSPECTIVE}; // looking up: only the post's top 15 cm in view
    Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, cam, kW, kH));
    int red = 0;
    for (int i = 0; i < kW * kH; ++i) {
        const auto* p = static_cast<const unsigned char*>(img.data) + i * 4;
        red += p[0] > 100 && p[1] < 60 && p[2] < 60;
    }
    UnloadImage(img);
    std::printf("     a 5 m cylinder seen only at its top: %d red pixels\n", red);
    check(red > 5, "culling: a stretched cylinder whose top alone is in view is still drawn");
}

/// The raised snow from a height grid (CPU, SnowCaps.hpp): ground with a 3 m block on it and a 0.6 m crate.
SnowTileGrid snowTestGrid(float cell, int apron) {
    SnowTileGrid g;
    g.n = static_cast<int>(std::lround(8.0f / cell)), g.cell = cell, g.apron = apron, g.x0 = 0.0f, g.z0 = 0.0f;
    g.reset();
    const auto quad = [](float x0, float z0, float x1, float z1, float y) {
        return std::vector<float>{x0, y, z0, x1, y, z0, x1, y, z1, x0, y, z0, x1, y, z1, x0, y, z1};
    };
    std::vector<float> t = quad(-4, -4, 12, 12, 0.0f); // the ground
    const auto add = [&](const std::vector<float>& q) { t.insert(t.end(), q.begin(), q.end()); };
    add(quad(1.0f, 1.0f, 4.0f, 4.0f, 1.0f));           // a 3 m block, 1 m tall
    add(quad(5.7f, 5.7f, 6.3f, 6.3f, 0.6f));           // a 0.6 m crate
    rasterSnowTops(g, t.data(), t.size() / 9);
    return g;
}

void snowTile() {
    SnowShape shape;
    shape.depth = 0.3f, shape.lumps = 0.0f, shape.drifts = 0.0f, shape.rim = 0.5f, shape.minSize = 1.0f;
    const float cell = 0.25f;
    const SnowTileGrid g = snowTestGrid(cell, snowTileApron(shape, cell));
    const SnowCap cap = buildSnowTile(g, shape, {});
    // Heights of the snow's top over spots on the block, the crate and the ground.
    float blockMiddle = 0.0f, blockEdge = 1e9f, crate = 0.0f, ground = 0.0f;
    size_t real = 0, steep = 0;
    for (size_t t = 0; t + 9 <= cap.positions.size(); t += 9) {
        const float* v = &cap.positions[t];
        if (v[0] == v[3] && v[1] == v[4] && v[2] == v[5] && v[0] == v[6] && v[1] == v[7] && v[2] == v[8]) continue;
        ++real;
        for (int k = 0; k < 3; ++k) {
            const float x = v[k * 3], y = v[k * 3 + 1], z = v[k * 3 + 2];
            if (std::abs(x - 2.5f) < 0.2f && std::abs(z - 2.5f) < 0.2f && y > 0.9f) blockMiddle = std::max(blockMiddle, y - 1.0f);
            if (std::abs(x - 1.0f) < 0.01f && z > 1.5f && z < 3.5f && y > 0.9f) blockEdge = std::min(blockEdge, y - 1.0f);
            if (std::abs(x - 6.0f) < 0.3f && std::abs(z - 6.0f) < 0.3f && y > 0.55f) crate = std::max(crate, y - 0.6f);
            if (std::abs(x - 7.5f) < 0.2f && std::abs(z - 1.0f) < 0.2f && y < 0.5f) ground = std::max(ground, y);
        }
        const Vector3 a{v[0], v[1], v[2]}, b{v[3], v[4], v[5]}, c{v[6], v[7], v[8]};
        const Vector3 nrm = Vector3CrossProduct(Vector3Subtract(b, a), Vector3Subtract(c, a));
        if (std::abs(nrm.y) < 0.1f * Vector3Length(nrm)) ++steep; // a skirt or a wall: only along the tile's border
    }
    std::printf("     snow from a grid: %zu triangles of %zu; on a 3 m block %.3f m in the middle, %.3f at its edge; ground %.3f; a 0.6 m crate %.3f\n",
                real, snowTileTriangles(g.n), blockMiddle, blockEdge, ground, crate);
    check(blockMiddle > 0.28f && blockEdge < 0.02f && ground > 0.28f, "snow from a height grid: full in the middle, rounded down to nothing at an edge");
    check(crate == 0.0f, "...none raised on a top narrower than Snow Min Size");
    check(steep <= static_cast<size_t>(8 * g.n), "...no walls or skirts inside the tile (cells always meet)");
}

/// Moving one static thing rebuilds only the snow near it, not the whole level's; things under Snow Min Size get none.
void snowIncremental(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    auto& reg = scene.registry();
    const entt::entity floor = scene.create("Floor");
    reg.get<TransformComponent>(floor).position = {0, -0.5f, 0};
    reg.get<TransformComponent>(floor).scale = {80, 1, 80};
    reg.emplace<MeshRenderer>(floor, MeshRenderer{assets.model("builtin:cube"), WHITE, "", true});
    entt::entity moved = entt::null, small = entt::null;
    for (int i = 0; i < 40; ++i) {
        const entt::entity b = scene.create("Box");
        reg.get<TransformComponent>(b).position = {static_cast<float>(i % 8) * 9.0f - 32.0f, 1.0f, static_cast<float>(i / 8) * 9.0f - 20.0f};
        reg.get<TransformComponent>(b).scale = {2.0f, 2.0f, 2.0f};
        reg.emplace<MeshRenderer>(b, MeshRenderer{assets.model("builtin:cube"), WHITE, "", true});
        if (i == 20) moved = b;
    }
    small = scene.create("Crate");
    reg.get<TransformComponent>(small).position = {30.0f, 0.3f, 30.0f};
    reg.get<TransformComponent>(small).scale = {0.6f, 0.6f, 0.6f};
    reg.emplace<MeshRenderer>(small, MeshRenderer{assets.model("builtin:cube"), WHITE, "", true});
    scene.world().weather.enabled = true, scene.world().weather.rain = 0.0f, scene.world().weather.snowCover = 1.0f, scene.world().weather.snowDepth = 0.2f;
    ProjectSettings settings;
    settings.snowLodDistance = 1000.0f;
    RenderPipeline pipeline(materials);
    pipeline.configure(settings);
    pipeline.weather().setSnowDetail({settings.snowDetail, settings.snowLodDistance, settings.snowBudget, 1e9, settings.snowMinSize});
    const Camera3D cam{{0, 20, -50}, {0, 0, 0}, {0, 1, 0}, 70, CAMERA_PERSPECTIVE};
    const auto settle = [&] {
        for (int f = 0; f < 50; ++f) {
            (void)pipeline.render(scene, 1.0f, cam, 160, 90);
            if (!pipeline.weather().snowPending()) break;
        }
        return pipeline.weather().lastSnowBuild();
    };
    const SnowBuild all = settle();
    // A dynamic body pushed around: not part of the raised snow (nothing rebuilt), however far it goes.
    const entt::entity pushed = scene.create("Pushed");
    reg.get<TransformComponent>(pushed).position = {5.0f, 0.5f, 5.0f};
    reg.emplace<MeshRenderer>(pushed, MeshRenderer{assets.model("builtin:cube"), WHITE, "", true});
    reg.emplace<RigidBody>(pushed);
    const SnowBuild before = settle();
    for (int f = 0; f < 5; ++f) reg.get<TransformComponent>(pushed).position.x += 1.0f, (void)settle();
    const SnowBuild after = pipeline.weather().lastSnowBuild();
    check(after.meshes == before.meshes && after.ms == before.ms, "a dynamic body pushed through the snow rebuilds none of it");
    { // Deformation: a ball pressed into the snow leaves its shape in the trail map, and the track stays as it rolls on
      // (near the camera: the map is 64 m around it).
        const entt::entity ball = scene.create("Ball");
        reg.get<TransformComponent>(ball).position = {-10.0f, 0.4f, -35.0f};
        reg.emplace<RigidBody>(ball);
        auto& col = reg.emplace<Collider>(ball);
        col.shape = ColliderShape::Sphere, col.radius = 0.5f;
        (void)pipeline.render(scene, 1.0f, cam, 160, 90);
        const float under = pipeline.interaction().snowCeilingForTest({-10.0f, 0.0f, -35.0f});
        const float side = pipeline.interaction().snowCeilingForTest({-10.0f + 0.45f, 0.0f, -35.0f});
        const float beside = pipeline.interaction().snowCeilingForTest({-10.0f + 0.7f, 0.0f, -35.0f});
        for (int f = 0; f < 4; ++f) reg.get<TransformComponent>(ball).position.x += 0.5f, (void)pipeline.render(scene, 1.0f, cam, 160, 90);
        const float behind = pipeline.interaction().snowCeilingForTest({-10.0f, 0.0f, -35.0f});
        std::printf("     trail: under a ball %.3f m, near its edge %.3f, beside it %.0g; where it was, after it rolled on %.3f\n", under, side, beside, behind);
        check(std::abs(under - (-0.1f)) < 0.07f && side > under + 0.1f && side < 0.4f && beside > 1e8f, "a body pressing into the snow leaves its collider's shape (the trail map)");
        check(std::abs(behind - under) < 0.01f, "...and the track stays where it was as it rolls on");
        // On along a curve, then gone: what's left is its track, sunk and packed (darker) in the raised snow.
        std::vector<Vector3> path;
        for (int f = 0; f < 16; ++f) {
            auto& t = reg.get<TransformComponent>(ball).position;
            t.x += 0.25f, t.z += 0.12f * std::sin(static_cast<float>(f) * 0.4f);
            path.push_back({t.x, 0.0f, t.z});
            (void)pipeline.render(scene, 1.0f, cam, 160, 90);
        }
        scene.destroy(ball);
        const Camera3D near{{-6.5f, 1.6f, -39.0f}, {-6.5f, 0.0f, -34.5f}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE};
        const int w = 320, h = 180;
        for (int f = 0; f < 3; ++f) (void)pipeline.render(scene, 1.0f, near, w, h);
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, near, w, h));
        if (const char* dir = std::getenv("RENDER_TEST_PNG")) ExportImage(img, TextFormat("%s/snow_track.png", dir));
        const auto lum = [&](Vector3 at) { // the pixel where a world point lands (the image is upside down: GL rows)
            const Vector2 sp = GetWorldToScreenEx(at, near, w, h);
            const int x = std::clamp(static_cast<int>(sp.x), 0, w - 1), y = std::clamp(h - 1 - static_cast<int>(sp.y), 0, h - 1);
            const auto* px = static_cast<const unsigned char*>(img.data) + (static_cast<size_t>(y) * w + x) * 4;
            return (px[0] + px[1] + px[2]) / 3.0f;
        };
        const auto along = [&](float dz, float y) { // the mean along its path, or beside it (towards the camera)
            float sum = 0.0f;
            for (const Vector3& q : path) sum += lum({q.x, y, q.z + dz});
            return sum / static_cast<float>(path.size());
        };
        const float track = along(0.0f, 0.02f), snow = along(-1.5f, 0.2f);
        UnloadImage(img);
        std::printf("     its track: %.0f, untouched snow beside it %.0f\n", track, snow);
        check(track < snow - 15.0f, "...a track you can see: sunk and packed darker than the snow beside it");
        // Its shadow sinks with it: the shadow maps draw the snow with its vertex section too, so the track's floor isn't
        // shaded by the snow that was there before (the Shadows view: white = lit).
        ViewOptions v;
        v.mode = ViewMode::Shadows;
        pipeline.setView(v);
        for (int f = 0; f < 2; ++f) (void)pipeline.render(scene, 1.0f, near, w, h);
        img = LoadImageFromTexture(pipeline.render(scene, 1.0f, near, w, h));
        if (const char* dir = std::getenv("RENDER_TEST_PNG")) ExportImage(img, TextFormat("%s/snow_track_shadows.png", dir));
        const float lit = along(0.0f, 0.02f);
        UnloadImage(img);
        pipeline.setView({});
        std::printf("     the track's floor in the Shadows view: %.0f\n", lit);
        check(lit > 200.0f, "...and the shadows sink with it: its floor isn't shaded by the snow that was there");
        // Puddles: on wet ground the interaction map's water channel is written too, and a body moving across the floor
        // pushes it down; the wave simulation spreads it out as ripples (the snow's tracks stay as they were).
        auto& wt = scene.world().weather;
        const float wasWet = wt.wetness;
        wt.wetness = 1.0f;
        reg.emplace<RigidBody>(floor).type = BodyType::Static;
        reg.emplace<Collider>(floor).halfExtents = {0.5f, 0.5f, 0.5f};
        scene.setSimulating(true);
        (void)scene.ensureBody(floor);
        const entt::entity wader = scene.create("Wader");
        reg.get<TransformComponent>(wader).position = {-8.0f, 0.5f, -30.0f}; // resting on the floor (its top: y 0)
        reg.emplace<RigidBody>(wader).type = BodyType::Kinematic;
        reg.emplace<Collider>(wader).shape = ColliderShape::Sphere;
        reg.get<Collider>(wader).radius = 0.5f;
        float wake = 0.0f;
        size_t sprayed = 0;
        for (int f = 0; f < 6; ++f) {
            reg.get<TransformComponent>(wader).position.x += 0.3f;
            (void)pipeline.render(scene, 1.0f, near, w, h);
            wake = std::min(wake, pipeline.interaction().waterForTest({-8.0f + 0.3f * static_cast<float>(f + 1), 0.0f, -30.0f}));
            sprayed = std::max(sprayed, pipeline.weather().sprayCount());
        }
        {
            const Camera3D close{{-6.2f, 0.9f, -32.2f}, {-6.6f, 0.2f, -30.0f}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE}; // the spray up close
            Image shotImg = LoadImageFromTexture(pipeline.render(scene, 1.0f, close, w, h));
            if (const char* dir = std::getenv("RENDER_TEST_PNG")) ExportImage(shotImg, TextFormat("%s/spray.png", dir));
            UnloadImage(shotImg);
        }
        scene.destroy(wader);
        for (int f = 0; f < 8; ++f) (void)pipeline.render(scene, 1.0f, near, w, h);
        const float spread = pipeline.interaction().waterForTest({-7.0f, 0.0f, -29.0f}); // 1 m off its path: only what spread there
        const bool trackKept = pipeline.interaction().snowCeilingForTest({-7.0f, 0.0f, -35.0f}) < 1e8f;
        std::printf("     puddle water: pushed down %.4f m under a body moving through, %.5f m a metre off its path afterwards; %zu spray particles\n", wake, spread, sprayed);
        check(wake < -0.003f && std::abs(spread) > 1e-5f && trackKept, "a body moving through puddles pushes the water, ripples spread (the interaction map's water channel)");
        check(sprayed > 8 && sprayed < SprayPool::kMax, "...and kicks up spray (snow puffs and splashes: one particle pool)");
        for (int f = 0; f < 30; ++f) (void)pipeline.render(scene, 1.0f, near, w, h);
        check(pipeline.weather().sprayCount() == 0, "...that settles: none left a second after it stopped");
        { // Spray drifts with the wind and swirls (curl noise): light snow follows the air, drops barely
            const auto drift = [](unsigned channel, Vector2 wind) {
                SprayPool pool;
                const InteractionContact c{{0, 0, 0}, {2, 0, 0}, 0.5f, channel};
                SpraySettings st;
                st.wind = wind, st.turbulence = 0.0f, st.amount = 4.0f;
                for (int f = 0; f < 3; ++f) pool.update(std::span(&c, 1), {}, st, 1.0f / 30.0f);
                for (int f = 0; f < 9; ++f) pool.update({}, {}, st, 1.0f / 30.0f);
                float z = 0.0f;
                for (const Instance& in : pool.instances()) z += in.model[14];
                return pool.instances().empty() ? 0.0f : z / static_cast<float>(pool.instances().size());
            };
            const float snowCalm = drift(kInteractSnow, {0, 0}), snowWindy = drift(kInteractSnow, {0, 6});
            const float waterCalm = drift(kInteractWater, {0, 0}), waterWindy = drift(kInteractWater, {0, 6});
            std::printf("     spray in a 6 m/s wind, after 0.4 s: snow carried %.2f m, water %.2f m\n", snowWindy - snowCalm, waterWindy - waterCalm);
            check(snowWindy - snowCalm > 0.3f && waterWindy - waterCalm < (snowWindy - snowCalm) * 0.5f, "spray drifts with the wind: snow far more than water");
        }
        { // A cloud effect (Scene::puff): a cloud puffs for its duration, the puffs billow out and up, grow big, last seconds
            SprayPool pool;
            Scene::Cloud cloud;
            cloud.at = {0, 1, 0}, cloud.effect.radius = 0.5f, cloud.effect.rate = 120.0f, cloud.effect.duration = 1.0f, cloud.effect.color = {110, 100, 90, 220};
            SpraySettings st;
            for (int f = 0; f < 30; ++f) pool.update({}, std::span(&cloud, 1), st, 1.0f / 30.0f);
            const size_t made = pool.count();
            for (int f = 0; f < 45; ++f) pool.update({}, {}, st, 1.0f / 30.0f); // 1.5 s on
            float y = 0, out = 0, size = 0;
            for (const Instance& in : pool.instances()) y += in.model[13], out += std::hypot(in.model[12], in.model[14]), size += in.model[0];
            const float n = static_cast<float>(std::max<size_t>(pool.count(), 1));
            std::printf("     dust: %zu puffs in 1 s, %zu still there 1.5 s later, %.2f m up, %.2f m out, %.2f m across, colour %.2f\n", made, pool.count(), y / n - 1.0f,
                        out / n, size / n, pool.instances().empty() ? 0.0f : pool.instances()[0].tint[0]);
            check(made > 100 && pool.count() > made / 2 && y / n > 1.3f && out / n > 0.8f && size / n > 0.6f,
                  "dust billows: a cloud's puffs rise, spread and grow big, and hang around for seconds");
        }
        { // Splashes off water materials on dry ground: walking on a floor whose material reads the ripples, and wading
          // through a trigger whose material does (its top: the surface)
            wt.wetness = 0.0f;
            MeshRenderer& fm = reg.get<MeshRenderer>(floor);
            const std::string floorWas = fm.material;
            const auto splashes = [&](entt::entity body, Vector3 from, float* surface, unsigned channel = kInteractWater) {
                reg.get<TransformComponent>(body).position = from;
                int n = 0;
                for (int f = 0; f < 6; ++f) {
                    reg.get<TransformComponent>(body).position.x += 0.3f;
                    (void)pipeline.render(scene, 1.0f, near, w, h);
                    for (const InteractionContact& c : pipeline.interaction().contacts())
                        if (c.channel == channel) ++n, *surface = c.point.y;
                }
                return n;
            };
            const entt::entity walker = scene.create("Walker");
            reg.emplace<RigidBody>(walker).type = BodyType::Kinematic;
            reg.emplace<Collider>(walker).shape = ColliderShape::Sphere;
            reg.get<Collider>(walker).radius = 0.5f;
            float y = -1.0f;
            const int dry = splashes(walker, {-8.0f, 0.5f, -31.0f}, &y);
            fm.material = "materials/Pond.material.glsl";
            const int onPond = splashes(walker, {-8.0f, 0.5f, -31.0f}, &y);
            fm.material = floorWas;
            const entt::entity pool = scene.create("Pool");
            reg.get<TransformComponent>(pool).position = {-6.0f, 0.3f, -27.0f};
            reg.get<TransformComponent>(pool).scale = {6.0f, 1.0f, 3.0f};
            reg.emplace<MeshRenderer>(pool, MeshRenderer{assets.model("builtin:cube"), WHITE, "materials/Pond.material.glsl", false});
            reg.emplace<RigidBody>(pool).type = BodyType::Static;
            reg.emplace<Collider>(pool).trigger = true;
            reg.get<Collider>(pool).halfExtents = {0.5f, 0.5f, 0.5f};
            (void)scene.ensureBody(pool);
            float surface = -1.0f;
            const int wading = splashes(walker, {-8.0f, 0.5f, -27.0f}, &surface);
            std::printf("     splashes on dry ground: %d plain floor, %d on a Pond floor, %d wading a Pond trigger (surface %.2f m)\n", dry, onPond, wading, surface);
            check(dry == 0 && onPond > 0 && wading > 0 && std::abs(surface - 0.8f) < 0.01f,
                  "splashes come off water materials (interactionRipple): a floor of it, or a trigger of it waded through at its top");
            // Snow puffs: in the open, not under a roof (no snow lies there)
            const int open = splashes(walker, {-8.0f, 0.5f, -31.0f}, &y, kInteractSnow);
            const entt::entity roof = scene.create("Roof");
            reg.get<TransformComponent>(roof).position = {-7.0f, 4.0f, -31.0f};
            reg.get<TransformComponent>(roof).scale = {6.0f, 0.3f, 4.0f};
            reg.emplace<RigidBody>(roof).type = BodyType::Static;
            reg.emplace<Collider>(roof).halfExtents = {0.5f, 0.5f, 0.5f};
            (void)scene.ensureBody(roof);
            const int covered = splashes(walker, {-8.0f, 0.5f, -31.0f}, &y, kInteractSnow);
            std::printf("     snow contacts: %d in the open, %d under a roof\n", open, covered);
            check(open > 0 && covered == 0, "...and snow puffs only where snow can lie: none under a roof");
            scene.destroy(walker), scene.destroy(pool), scene.destroy(roof);
            wt.wetness = wasWet;
        }
        scene.setSimulating(false);
        reg.remove<RigidBody>(floor), reg.remove<Collider>(floor);
        wt.wetness = wasWet;
        { // A material that reads the ripples (interactionRipple) asks for the water channel by being drawn (dry weather)
            MeshRenderer& fm = reg.get<MeshRenderer>(floor);
            const std::string was = fm.material;
            wt.wetness = 0.0f;
            for (int f = 0; f < 2; ++f) (void)pipeline.render(scene, 1.0f, near, w, h); // (what was drawn a frame ago still asks)
            const bool dry = (pipeline.interaction().frame().channels & kInteractWater) == 0;
            fm.material = "materials/Pond.material.glsl";
            for (int f = 0; f < 2; ++f) (void)pipeline.render(scene, 1.0f, near, w, h);
            const bool pond = (pipeline.interaction().frame().channels & kInteractWater) != 0;
            fm.material = was, wt.wetness = wasWet;
            check(dry && pond, "a material calling interactionRipple gets the water channel written; on dry ground nothing else does");
        }
    }
    reg.get<TransformComponent>(moved).position.x += 0.5f;
    const SnowBuild one = settle();
    std::printf("     snow: %d tiles built at first; moving one box rebuilt %d (%.2f ms preparing, %.2f ms building)\n", all.meshes, one.meshes, one.prepareMs, one.buildMs);
    check(all.meshes > 20 && one.meshes > 0 && one.meshes * 4 < all.meshes, "moving one thing rebuilds only the snow near it");
}

/// The raised snow on the GPU matches the CPU's: from the same grid, exactly (same maths, same hash); its height grid as
/// rendered against the CPU's rasterized one; levels of detail and the budget; and timings.
void snowCapsCompute(AssetManager& assets, MaterialLibrary& materials) {
    if (!gfx::caps().compute) {
        std::printf("     (no compute shaders here: skipped)\n");
        return;
    }
    RenderPipeline probe(materials);
    { // 1. the same grid, built by both, with lumps, drifts and wind
        SnowShape shape;
        shape.depth = 0.25f, shape.lumps = 0.7f, shape.drifts = 1.0f, shape.wind = {4.0f, 1.0f}, shape.minSize = 1.0f;
        const SnowTileGrid g = snowTestGrid(0.25f, snowTileApron(shape, 0.25f));
        const DriftField field = buildDriftField({{{1.0f, 0.0f, 1.0f}, {4.0f, 1.0f, 4.0f}}, {{-4.0f, -0.5f, -4.0f}, {12.0f, 0.0f, 12.0f}}});
        const SnowCap cpu = probe.weather().buildTileForTest(g, shape, field, false), gpu = probe.weather().buildTileForTest(g, shape, field, true);
        float worst = 0.0f, worstN = 0.0f;
        int worstA = 0;
        bool same = cpu.positions.size() == gpu.positions.size() && cpu.colors.size() == gpu.colors.size() && !cpu.positions.empty();
        for (size_t k = 0; same && k < cpu.positions.size(); ++k)
            worst = std::max(worst, std::abs(cpu.positions[k] - gpu.positions[k])), worstN = std::max(worstN, std::abs(cpu.normals[k] - gpu.normals[k]));
        for (size_t k = 0; same && k < cpu.colors.size(); ++k) worstA = std::max(worstA, std::abs(cpu.colors[k] - gpu.colors[k])); // thickness, fade
        std::printf("     one tile from the same grid: CPU vs GPU differ by at most %.5f m, normals %.4f, colours (thickness, fade) %d/255\n", worst, worstN, worstA);
        check(same && worst < 0.002f && worstN < 0.02f && worstA <= 2, "the compute shader builds the same snow from a grid as the CPU (lumps, drifts, normals, fade)");
    }
    struct Built {
        SnowBuild build;
        size_t near = 0, far = 0, budgeted = 0;
        float tops = 0.0f; // the share of grid points where the GPU's render and the CPU's raster agree (2 cm)
    };
    const auto build = [&](int boxes, SnowBuilder builder, bool timing) {
        Scene scene(assets);
        auto& reg = scene.registry();
        const entt::entity floor = scene.create("Floor");
        reg.get<TransformComponent>(floor).position = {0, -0.5f, 0};
        reg.get<TransformComponent>(floor).scale = {60, 1, 60};
        reg.emplace<MeshRenderer>(floor, MeshRenderer{assets.model("builtin:cube"), WHITE, "", true});
        for (int i = 0; i < boxes; ++i) {
            const entt::entity b = scene.create("Box");
            auto& t = reg.get<TransformComponent>(b);
            t.position = {static_cast<float>(i % 20) * 2.5f - 25.0f, 0.5f + static_cast<float>(i % 3), static_cast<float>(i / 20) * 2.5f - 25.0f};
            t.scale = {1.0f + static_cast<float>(i % 4) * 0.5f, 1.0f, 1.0f + static_cast<float>(i % 5) * 0.4f};
            t.rotation = QuaternionFromEuler(0.0f, static_cast<float>(i) * 0.37f, 0.0f);
            reg.emplace<MeshRenderer>(b, MeshRenderer{assets.model(i % 2 ? "builtin:cube" : "builtin:cylinder"), WHITE, "", true});
        }
        scene.world().weather.enabled = true, scene.world().weather.rain = 0.0f;
        scene.world().weather.snowCover = 1.0f, scene.world().weather.snowDepth = 0.2f, scene.world().weather.slant = {3.0f, 1.0f};
        ProjectSettings settings;
        settings.snowCaps = static_cast<int>(builder);
        settings.snowLodDistance = 1000.0f;
        RenderPipeline pipeline(materials);
        pipeline.configure(settings);
        if (timing) pipeline.weather().setSnowDetail({settings.snowDetail, settings.snowLodDistance, settings.snowBudget, 1e9, settings.snowMinSize});
        const auto settle = [&](const Camera3D& cam) {
            for (int f = 0; f < 600; ++f) {
                (void)pipeline.render(scene, 1.0f, cam, 160, 90);
                if (!pipeline.weather().snowPending()) break;
            }
            return pipeline.weather().snowTriangles();
        };
        const Camera3D cam{{0, 3, -10}, {0, 0, 0}, {0, 1, 0}, 70, CAMERA_PERSPECTIVE};
        Built r;
        r.near = settle(cam);
        r.build = pipeline.weather().lastSnowBuild();
        if (timing) return r;
        { // the height grid of a tile with boxes on it, rendered by the GPU and rasterized by the CPU
            const SnowTileGrid a = pipeline.weather().tileTopsForTest(-2, -2, 0, false), b = pipeline.weather().tileTopsForTest(-2, -2, 0, true);
            size_t agree = 0;
            for (size_t k = 0; k < a.top.size() && a.top.size() == b.top.size(); ++k)
                agree += (a.top[k] < -1e8f && b.top[k] < -1e8f) || std::abs(a.top[k] - b.top[k]) < 0.02f;
            r.tops = a.top.empty() ? 0.0f : static_cast<float>(agree) / static_cast<float>(a.top.size());
        }
        settings.snowLodDistance = 4.0f;
        pipeline.configure(settings);
        r.near = settle(cam);
        r.far = settle({{0, 30, -60}, {0, 0, 0}, {0, 1, 0}, 70, CAMERA_PERSPECTIVE});
        settings.snowBudget = 2000;
        pipeline.configure(settings);
        r.budgeted = settle(cam);
        return r;
    };
    const Built c = build(12, SnowBuilder::Cpu, false), g = build(12, SnowBuilder::Gpu, false);
    std::printf("     height grid: the GPU's render and the CPU's raster agree on %.1f%% of a tile's points\n", c.tops * 100.0f);
    std::printf("     levels of detail: %zu triangles up close, %zu from far off, %zu under a 2000 budget\n", c.near, c.far, c.budgeted);
    check(c.build.gpu == false && g.build.gpu == true, "Snow Caps Built On: CPU builds on the CPU, GPU on the GPU");
    check(c.tops > 0.97f, "the GPU's height grid matches the CPU's");
    check(c.far < c.near / 2 && c.near > 0, "snow levels of detail: fewer triangles far off");
    check(c.budgeted <= 2000 && c.budgeted > 0, "snow levels of detail: the triangle budget holds");
    check(g.far < g.near / 2 && g.budgeted <= 2000, "...the same built on the GPU");
    // Timing, on a bigger scene (a second GPU build too: the first pays for the driver's warm-up).
    const SnowBuild bc = build(400, SnowBuilder::Cpu, true).build;
    (void)build(400, SnowBuilder::Gpu, true);
    const SnowBuild bg = build(400, SnowBuilder::Gpu, true).build;
    std::printf("     raised snow over 400 meshes (%d tiles): CPU %.2f ms, GPU %.2f ms (%.2f ms finding what's where, on the CPU, first)\n",
                bc.meshes, bc.ms, bg.ms, bc.prepareMs);
}


/// Shaders up front: after ShaderWarmup, spawning effects compiles nothing; and compiled programs come back from the disk
/// cache, the same program (its locations) without compiling.
void shaderWarmup(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    auto& reg = scene.registry();
    reg.emplace<MeshRenderer>(scene.create("Cube"), assets.model("builtin:cube"), Color{40, 80, 255, 255});
    ShaderWarmup warm;
    warm.gather(scene);
    size_t steps = 0;
    while (!warm.step(materials, 0.0)) ++steps;
    std::printf("     %zu shader variants, %zu compiled, in %zu steps\n", warm.total(), warm.compiled(), steps + 1);
    bool ready = true;
    for (const std::string_view name : particles::presetNames()) ready &= !materials.warm(particles::preset(name)->material, MaterialVariant::Instanced);
    check(warm.total() > 4 && steps + 1 == warm.total() && ready && !materials.warm("", MaterialVariant::Plain),
          "the warmup lists the level's and the built-in effects' shaders and compiles them one a step: spawning one later compiles nothing");

    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "eng_program_cache";
    std::filesystem::remove_all(dir);
    gfx::setProgramCache(dir);
    const shader::Reader read = [&](const std::string& key) { return materials.read(key); };
    const auto vs = shader::preprocess("engine:shaders/shadow.vs", read, shader::native()), fs = shader::preprocess("engine:shaders/shadow.fs", read, shader::native());
    const auto before = gfx::programCacheStats();
    const Shader a = gfx::loadProgram(vs.code.c_str(), fs.code.c_str(), shader::bindings(vs, fs));
    const Shader b = gfx::loadProgram(vs.code.c_str(), fs.code.c_str(), shader::bindings(vs, fs));
    const auto after = gfx::programCacheStats();
    gfx::setProgramCache({});
    const bool same = a.id && b.id && a.id != b.id && a.locs[SHADER_LOC_MATRIX_MVP] == b.locs[SHADER_LOC_MATRIX_MVP] &&
                      a.locs[SHADER_LOC_VERTEX_POSITION] == b.locs[SHADER_LOC_VERTEX_POSITION] && b.locs[SHADER_LOC_MATRIX_MVP] >= 0;
    std::printf("     program cache: %u miss, %u hit\n", after.misses - before.misses, after.hits - before.hits);
    const bool cached = after.misses - before.misses == 1 && after.hits - before.hits == 1;
    check(same && (cached || after.misses == before.misses /* a driver without program binaries: no cache, still works */),
          "a compiled program is kept on disk and the next load takes it from there (the same locations)");
    gfx::unloadProgram(a), gfx::unloadProgram(b);
}

/// Occlusion culling: a cube behind a wall isn't drawn once the wall's depth is back; one beside it is; a camera jump
/// culls nothing until it has seen again.
void occlusionCulling(AssetManager& assets, MaterialLibrary& materials) {
    Scene scene(assets);
    auto& reg = scene.registry();
    const auto box = [&](const char* name, Vector3 at, Vector3 size) {
        const entt::entity e = scene.create(name);
        auto& t = reg.get<TransformComponent>(e);
        t.position = at, t.scale = size;
        reg.emplace<MeshRenderer>(e, assets.model("builtin:cube"), Color{200, 200, 200, 255});
        return e;
    };
    (void)box("Wall", {0, 2, 0}, {12, 6, 0.5f});
    (void)box("Hidden", {0, 1, -6}, {1, 1, 1});
    (void)box("Hidden2", {1.5f, 1, -8}, {1, 1, 1});
    (void)box("Beside", {7.5f, 1, -1}, {1, 1, 1}); // past the wall's end, seen from the camera
    RenderPipeline pipeline(materials);
    pipeline.configure(ProjectSettings{});
    Camera3D cam{{0, 2, 8}, {0, 1.5f, -6}, {0, 1, 0}, 60, CAMERA_PERSPECTIVE};
    uint32_t occluded = 0, calls = 0, first = 0;
    for (int i = 0; i < 8; ++i) {
        (void)pipeline.render(scene, 1.0f, cam, 640, 360);
        gfx::finish();
        const RenderStats& r = pipeline.stats().scene;
        const uint32_t meshes = r.drawCalls - r.instancedDrawCalls + r.instances; // what was drawn, instanced or not
        if (i == 0) first = meshes;
        occluded = r.occluded, calls = meshes;
    }
    std::printf("     occluded %u, meshes drawn %u (first frame %u)\n", occluded, calls, first);
    check(occluded == 2 && calls < first, "occlusion culling: the two cubes behind the wall aren't drawn (the one beside it is)");
    cam.position = {0, 2, 2}; // 6 m nearer in one go
    (void)pipeline.render(scene, 1.0f, cam, 640, 360);
    check(pipeline.stats().scene.occluded == 0, "...and nothing is culled right after the camera jumps (until it has seen from there)");
}

/// Skeletal animation on the GPU (engine/anim): the Demo's dummy, at rest and mid-stride, drawn and shadowed. Its
/// legs and arms move where the mesh is drawn (PIECES variant with four weighted bones), shadows follow them.
void skinning(MaterialLibrary& materials) {
    AssetManager assets(ENGINE_DEMO_ASSETS);
    MaterialLibrary demo(assets);
    (void)materials;
    Scene scene(assets);
    scene.world().sky.enabled = false;
    scene.world().environment.lightDir = {-0.3f, -1.0f, -0.4f};
    auto& reg = scene.registry();
    const entt::entity floor = scene.create("Floor");
    reg.get<TransformComponent>(floor).scale = {20, 0.1f, 20};
    reg.get<TransformComponent>(floor).position = {0, -0.05f, 0};
    reg.emplace<MeshRenderer>(floor, MeshRenderer{assets.model("builtin:cube"), GRAY, "", true});
    const entt::entity hero = scene.create("Dummy");
    reg.emplace<MeshRenderer>(hero, MeshRenderer{assets.model("models/Dummy.glb"), WHITE, "", false});
    const Model* m = assets.get(reg.get<MeshRenderer>(hero).model);
    check(m && m->meshCount > 0 && m->meshes[0].boneIds && m->meshes[0].boneWeights, "a rigged glTF loads with bone ids and weights on its vertices");

    ProjectSettings settings;
    settings.post.enabled = false;
    settings.lighting.method = Illumination::CascadedShadows;
    RenderPipeline pipeline(demo);
    pipeline.configure(settings);
    constexpr int kW = 240, kH = 240;
    const Camera3D side{{4, 1.0f, 0}, {0, 0.9f, 0}, {0, 1, 0}, 40, CAMERA_PERSPECTIVE}; // from its left: legs swing across the picture
    const auto shot = [&](const char* name) {
        Image img = LoadImageFromTexture(pipeline.render(scene, 1.0f, side, kW, kH));
        if (const char* dir = std::getenv("RENDER_TEST_PNG")) {
            Image up = ImageCopy(img);
            ImageFlipVertical(&up); // render targets read back bottom row first
            ExportImage(up, TextFormat("%s/skinning_%s.png", dir, name));
            UnloadImage(up);
        }
        std::vector<int> lum(static_cast<size_t>(kW * kH));
        const auto* px = static_cast<const unsigned char*>(img.data);
        for (size_t i = 0; i < lum.size(); ++i) lum[i] = px[i * 4] + px[i * 4 + 1] + px[i * 4 + 2];
        UnloadImage(img);
        return lum;
    };
    const auto rest = shot("rest");
    Animator& a = reg.emplace<Animator>(hero);
    a.clip = "Walk";
    anim::update(scene, 0.0f);
    anim::update(scene, 0.25f); // mid-stride
    const auto stride = shot("stride");
    const auto drawCalls = pipeline.stats().scene.drawCalls;
    int changed = 0, ahead = 0;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            const size_t i = static_cast<size_t>(y * kW + x);
            if (std::abs(rest[i] - stride[i]) > 60) {
                ++changed;
                if (x < kW / 2 - 20 || x > kW / 2 + 20) ++ahead; // away from the middle: a swung leg or arm
            }
        }
    std::printf("     %d pixels changed mid-stride, %d of them out front or behind; %u draw calls\n", changed, ahead, drawCalls);
    check(changed > 400 && ahead > 150, "the animated pose is what's drawn (limbs swing out from the body)");
    reg.remove<Animator>(hero);
    reg.remove<SkinPose>(hero);
    const auto back = shot("back");
    int diff = 0;
    for (size_t i = 0; i < rest.size(); ++i) diff += std::abs(rest[i] - back[i]) > 60;
    check(diff < 20, "without a pose it draws at rest, as before");
}

// RENDER_TEST_ONLY=volumetricClouds,lods: just those (when working on one).
bool selected(const char* name) {
    const char* only = std::getenv("RENDER_TEST_ONLY");
    if (!only) return true;
    const std::string list = std::string(",") + only + ",";
    return list.find(std::string(",") + name + ",") != std::string::npos;
}
#define RUN(f, ...) \
    if (selected(#f)) f(__VA_ARGS__)

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SetTraceLogLevel(LOG_WARNING);
    InitWindow(64, 64, "render tests");
    {
        AssetManager assets(defaultAssetRoot());
        MaterialLibrary materials(assets);
        RUN(skyCapture, materials);
        RUN(nightAndMoon, materials);
        RUN(staticGeometry, assets, materials);
        RUN(courtyardGI, assets, materials);
        RUN(giLevelBlend, assets, materials);
        RUN(contactShadows, assets, materials);
        RUN(sharedGI, assets, materials);
        RUN(perPlayerVisibility, assets, materials);
        RUN(planarReflections, assets, materials);
        RUN(blobShadows, assets, materials);
        RUN(retroPrecision, assets, materials);
        RUN(farShadows, assets, materials);
        RUN(lods, materials);
        RUN(instancing, assets, materials);
        RUN(viewModes, assets, materials);
        RUN(sprites, assets, materials);
        RUN(particleDraws, assets, materials);
        RUN(shaderWarmup, assets, materials);
        RUN(occlusionCulling, assets, materials);
        RUN(skinning, materials);
        RUN(particlesDemo, assets, materials);
        RUN(lightsAndDither, assets, materials);
        RUN(spotsAndDepthOfField, assets, materials);
        RUN(screenEffects, assets, materials);
        RUN(debugOverlay, assets, materials);
        RUN(volumetricClouds, assets, materials);
        RUN(cloudLighting, assets, materials);
        RUN(weatherAndFog, assets, materials);
        RUN(cullingStretched, assets, materials);
        if (selected("cloudOvercast")) { // an overcast of volumetric clouds shuts out the sun (and the sunset) where the shadow map doesn't reach
            CloudSettings c;
            const float off = cloudOvercast(c);
            c.enabled = true, c.layerCount = 1, c.layers[0].coverage = 1.0f;
            const float full = cloudOvercast(c);
            c.layers[0].coverage = 0.3f;
            check(off == 0.0f && full > 0.9f && cloudOvercast(c) < 0.05f, "cloud cover's overall shade: none off, nearly all overcast, little when broken");
        }
        RUN(snowTile);
        RUN(snowIncremental, assets, materials);
        RUN(snowCapsCompute, assets, materials);
    }
    CloseWindow();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
