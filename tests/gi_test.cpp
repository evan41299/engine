// Global illumination on the job system (GIWorker): headless, no window.
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <thread>

#include <engine/core/Jobs.hpp>
#include <engine/render/GIWorker.hpp>
#include <swaggi/settings.h>

using namespace eng;
using SwagGI::Vec3;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

float lum(SwagGI::RGB c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }

/// Light arriving from every direction: irradiance averaged over the six axis normals.
float around(const SwagGI::ProbeGrid& g, Vec3 p) {
    float sum = 0;
    for (const Vec3 n : {Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}, Vec3{0, 0, 1}, Vec3{0, 0, -1}}) sum += lum(g.sampleIrradiance(p, n));
    return sum / 6;
}

/// A solid box as a closed mesh, every face wound counter-clockwise seen from outside.
GIMesh box(Vec3 mn, Vec3 mx, SwagGI::Material m = {}) {
    GIMesh g;
    g.material = m;
    for (int i = 0; i < 8; ++i) g.vertices.push_back({i & 1 ? mx.x : mn.x, i & 2 ? mx.y : mn.y, i & 4 ? mx.z : mn.z});
    const Vec3 c = (mn + mx) * 0.5f;
    constexpr unsigned faces[6][4] = {{0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 6, 7, 5}};
    for (const auto& f : faces)
        for (const auto& t : {std::array<unsigned, 3>{f[0], f[1], f[2]}, std::array<unsigned, 3>{f[0], f[2], f[3]}}) {
            const Vec3 a = g.vertices[t[0]], b = g.vertices[t[1]], d = g.vertices[t[2]];
            const bool outward = (b - a).cross(d - a).dot(a - c) > 0;
            g.indices.insert(g.indices.end(), {t[0], outward ? t[1] : t[2], outward ? t[2] : t[1]});
        }
    return g;
}

/// A covered walkway: floor, a roof on pillars-free walls on three sides, open to the south (+z)
/// where the sun comes in low; a closed dark room beside it (x > 6) for emitters.
std::vector<GIMesh> courtyard() {
    return {box({-12, -1, -12}, {12, 0, 12}),   // ground slab
            box({-6, 3, -6}, {6, 3.5f, 0}),     // walkway roof (open south of z = 0)
            box({-6.5f, 0, -6.5f}, {6, 3.5f, -6}), // back wall
            box({-6.5f, 0, -6}, {-6, 3.5f, 0}),  // west wall
            // dark room x 6..11, z -6..0: closed on every side
            box({6, 0, -6.5f}, {11.5f, 3.5f, -6}), box({6, 0, 0}, {11.5f, 3.5f, 0.5f}),
            box({6, 0, -6}, {6.5f, 3.5f, 0}), box({11, 0, -6}, {11.5f, 3.5f, 0}), box({6, 3, -6}, {11.5f, 3.5f, 0.5f})};
}

SwagGI::GIConfig config() {
    SwagGI::GIConfig c;
    c.probeCountX = 12, c.probeCountY = 6, c.probeCountZ = 12, c.probeSpacing = 1.0f, c.clipmapLevels = 2;
    c.raysPerProbe = 64, c.maxDirtyPerFrame = 200, c.rayMaxDist = 30;
    return c;
}

SwagGI::Light sun() {
    SwagGI::Light l;
    l.type = SwagGI::Light::Type::Directional;
    l.dir = Vec3{0.2f, -0.5f, -1.0f}.norm(); // low, from the south: lights the open court, not under the roof
    l.color = {3, 2.8f, 2.5f};
    return l;
}

void settle(GIWorker& w, Vec3 focus, int maxFrames = 60) {
    for (int i = 0; i < maxFrames; ++i) {
        w.start(1.0f / 60.0f, focus);
        w.finish();
        if (w.stats().dirty == 0) return;
    }
}

void serialMatchesJobs() {
    Jobs jobs;
    jobs.start(3);
    GIWorker serial(config()), threaded(config());
    threaded.setJobs(&jobs);
    for (GIWorker* w : {&serial, &threaded}) {
        w->setStatic(courtyard());
        w->setLights({sun()});
        w->setSky([](Vec3 d) { return d.y > 0 ? SwagGI::RGB{0.3f, 0.45f, 0.8f} : SwagGI::RGB{0, 0, 0}; });
    }
    uint32_t maxThreads = 0;
    bool same = true;
    for (int frame = 0; frame < 12; ++frame) {
        const Vec3 focus{std::sin(frame * 0.4f) * 3, 1.5f, 0}; // moving: scrolls the clipmap too
        serial.start(1 / 60.0f, focus);
        threaded.start(1 / 60.0f, focus);
        serial.finish();
        threaded.finish();
        maxThreads = std::max(maxThreads, threaded.stats().threads);
        same &= serial.packed().atlas == threaded.packed().atlas && serial.packed().version == threaded.packed().version;
    }
    check(same, "quilt update matches the serial one bit for bit (12 frames, scrolling)");
    check(maxThreads > 1, "probes resolve on more than one thread");
    std::printf("     %d probes, %d rays, resolve %.2f ms, %u threads, %zu triangles\n", threaded.stats().probes, threaded.stats().rays,
                threaded.stats().resolveMs, maxThreads, threaded.stats().triangles);
}

void staysOffTheMainThread() {
    Jobs jobs;
    jobs.start(2);
    GIWorker w(config());
    w.setJobs(&jobs);
    w.setStatic(courtyard());
    w.setLights({sun()});
    const auto t0 = std::chrono::steady_clock::now();
    w.start(1 / 60.0f, {0, 1.5f, 0}); // a full first update: every probe dirty
    const double startMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    // Meanwhile the main thread waits for its own work, helping with whatever is queued (as a physics step does).
    for (int i = 0; i < 50; ++i) {
        quilt::TaskGroup g;
        jobs.scheduler().dispatch(quilt::Priority::HIGH, [](quilt::TaskContext&) { std::this_thread::sleep_for(std::chrono::microseconds(200)); }, &g);
        jobs.scheduler().wait(g);
    }
    w.finish();
    std::printf("     start() %.3f ms, update %.1f ms\n", startMs, w.stats().totalMs);
    check(startMs < 1.0 && w.stats().totalMs > 5 * startMs, "start() returns at once; the update runs in the background");
    check(w.stats().onWorker, "the update job runs on a worker even when the main thread helps while waiting");
}

/// Project Settings > Worker Threads restarts the job threads while GI may be updating in the
/// background: the restart has to let that update finish first, and GI keeps working after it
/// (with more threads, fewer, or none).
void workerCountChangesMidUpdate() {
    Jobs jobs;
    jobs.start(3);
    GIWorker w(config()), serial(config()); // `serial` never has threads: what w must still match
    w.setJobs(&jobs);
    for (GIWorker* g : {&w, &serial}) {
        g->setStatic(courtyard());
        g->setLights({sun()});
    }
    int frame = 0;
    const auto step = [&](bool restartMidway, uint32_t n) {
        const Vec3 focus{std::sin(static_cast<float>(frame++) * 0.4f) * 3, 1.5f, 0};
        w.start(1 / 60.0f, focus); // an update in flight...
        serial.start(1 / 60.0f, focus);
        if (restartMidway) jobs.start(n); // ...when the count changes
        w.finish();
        serial.finish();
    };
    for (const uint32_t n : {1u, 0u, 4u, 2u, 0u, 3u}) {
        step(true, n);
        step(false, n); // and the next update runs on the new threads (or none)
    }
    check(w.packed().atlas == serial.packed().atlas && w.packed().version == serial.packed().version,
          "changing the worker count during a GI update is safe, and GI carries on exactly (6 changes, down to none and back)");
}

void sunBouncesUnderTheRoof() {
    GIWorker w(config());
    w.setStatic(courtyard());
    w.setLights({sun()});
    settle(w, {0, 1.5f, -2});
    const Vec3 under{0, 2.0f, -4}, up{0, 1, 0}, wall{1, 0, 0};
    const float covered = lum(w.grid().sampleIrradiance(under, up)) + lum(w.grid().sampleIrradiance(under, wall));
    check(covered > 0.01f, "sunlight bounces in under the roof (no sky: bounce only)");
    w.setLights({});
    for (int i = 0; i < 30; ++i) settle(w, {0, 1.5f, -2}, 1);
    check(lum(w.grid().sampleIrradiance(under, up)) < 0.1f * covered, "no light: dark again after re-lighting");
}

SwagGI::Light glowLight(Vec3 at) {
    SwagGI::Light l;
    l.type = SwagGI::Light::Type::Point;
    l.pos = at;
    l.color = {2.0f, 1.0f, 0.4f}; // an orb of radiance (8, 4, 1.6) and radius 0.3: L * pi * r^2
    l.range = 6;
    return l;
}

void emittersLightAndFollow() {
    GIWorker w(config());
    w.setStatic(courtyard());
    const Vec3 focus{8.75f, 1.5f, -3}, west{7.3f, 1.2f, -3}, east{10.2f, 1.2f, -3};
    settle(w, focus);
    const float dark = around(w.grid(), west);
    w.setEmitterLights({glowLight({7.3f, 0.5f, -3})}, 6);
    settle(w, focus);
    const float litWest = around(w.grid(), west), litEast = around(w.grid(), east);
    std::printf("     dark room %.4f, light west: west %.3f east %.3f\n", dark, litWest, litEast);
    check(dark < 1e-3f && litWest > 0.02f && litWest > litEast, "a moving light's bounce lights a dark room, brightest next to it");
    w.setEmitterLights({glowLight({10.2f, 0.5f, -3})}, 6); // moves to the east wall
    settle(w, focus);
    const float movedWest = around(w.grid(), west), movedEast = around(w.grid(), east);
    std::printf("     after the move: west %.3f east %.3f\n", movedWest, movedEast);
    check(movedEast > movedWest && movedEast > 0.5f * litWest, "its bounce follows it when it moves");
    w.setEmitterLights({}, 6);
    settle(w, focus);
    check(around(w.grid(), east) < 0.1f * movedEast, "removed: the room goes dark");
}

void movingEmittersDontStarve() {
    GIWorker w(config());
    w.setStatic(courtyard());
    w.setLights({sun()});
    int unresolved = 0;
    for (int frame = 0; frame < 120; ++frame) { // three lights racing around, moving every frame
        std::vector<SwagGI::Light> lights;
        for (int k = 0; k < 3; ++k) {
            const float a = frame * 0.3f + k * 2.1f;
            lights.push_back(glowLight({std::cos(a) * 4, 1.5f, std::sin(a) * 4}));
        }
        w.setEmitterLights(lights, 8);
        w.start(1 / 60.0f, {0, 1.5f, 0});
        w.finish();
    }
    for (const auto& level : w.grid().clipmap.levels)
        for (const auto& p : level.probes) unresolved += p.resolved ? 0 : 1;
    std::printf("     never-lit probes after 120 frames: %d of %d\n", unresolved, w.grid().cfg.totalProbes() * w.grid().cfg.clipmapLevels);
    check(unresolved == 0, "lights moving every frame don't keep the rest of the grid from lighting");
}

void unlitProbesAreInvalid() {
    SwagGI::GIConfig c = config();
    c.maxDirtyPerFrame = 20; // the first update lights only 20 probes
    GIWorker w(c);
    w.setStatic(courtyard());
    w.setLights({sun()});
    w.start(1 / 60.0f, {0, 1.5f, 0});
    w.finish();
    const auto& g = w.grid();
    const SwagGI::AtlasInfo info = SwagGI::atlasInfo(g);
    int mismatches = 0, validInAtlas = 0;
    for (size_t l = 0; l < g.clipmap.levels.size(); ++l) {
        const auto& level = g.clipmap.levels[l];
        for (int sz = 0; sz < level.dimZ; ++sz)
            for (int sy = 0; sy < level.dimY; ++sy)
                for (int sx = 0; sx < level.dimX; ++sx) {
                    const auto& p = level.at(sx, sy, sz);
                    const size_t row = l * static_cast<size_t>(level.dimY * level.dimZ) + static_cast<size_t>(sz * level.dimY + sy);
                    const bool valid = w.packed().atlas[(row * static_cast<size_t>(info.width) + static_cast<size_t>(sx * 13)) * 4 + 3] > 0.5f;
                    validInAtlas += valid ? 1 : 0;
                    mismatches += valid != (p.valid && p.resolved) ? 1 : 0;
                }
    }
    check(mismatches == 0 && validInAtlas > 0 && validInAtlas <= 20, "probes not lit yet go to the GPU as invalid (no dark edges while scrolling)");
}

/// Frame-to-frame change of the GI at points away from three moving glowing objects, as analytic point
/// lights and, for comparison, as small bright boxes in the ray scene (the old way).
void flicker() {
    std::vector<Vec3> points;
    for (int i = 0; i < 40; ++i) points.push_back({-5.0f + (i % 8) * 1.4f, 0.8f + (i / 8) * 0.4f, -5.5f + (i % 5) * 1.2f});
    const auto run = [&](bool asBoxes) {
        GIWorker w(config());
        w.setStatic(courtyard());
        w.setLights({sun()});
        w.setSky([](Vec3 d) { return d.y > 0 ? SwagGI::RGB{0.3f, 0.45f, 0.8f} : SwagGI::RGB{0.05f, 0.05f, 0.05f}; });
        const auto place = [&](int frame) {
            std::vector<SwagGI::Light> lights;
            std::vector<GIMesh> scene = courtyard();
            for (int k = 0; k < 3; ++k) {
                const float a = frame * 0.02f + k * 2.1f; // ~5 cm a frame
                const Vec3 c{std::cos(a) * 3.5f, 1.5f, -3 + std::sin(a) * 2};
                SwagGI::Material glow;
                glow.emissive = {8, 4, 1.6f}, glow.emissiveStr = 1;
                GIMesh orb = box(c - Vec3{0.3f, 0.3f, 0.3f}, c + Vec3{0.3f, 0.3f, 0.3f}, glow);
                orb.occludes = false;
                scene.push_back(std::move(orb));
                lights.push_back(glowLight(c));
            }
            if (asBoxes) {
                w.setStatic(std::move(scene));
            } else {
                w.setEmitterLights(lights, 6);
            }
            return lights;
        };
        for (int f = 0; f < 40; ++f) {
            place(0);
            w.start(1.0f, {0, 1.5f, -2});
            w.finish();
        }
        std::vector<float> before(points.size());
        std::vector<float> changes;
        for (int frame = 1; frame <= 90; ++frame) {
            const auto lights = place(frame);
            w.start(1.0f / 60.0f, {0, 1.5f, -2});
            w.finish();
            for (size_t i = 0; i < points.size(); ++i) {
                const float e = around(w.grid(), points[i]);
                bool nearLight = false;
                for (const auto& l : lights) nearLight |= (l.pos - points[i]).lenSq() < 4.0f; // 2 m
                if (frame > 1 && !nearLight && before[i] > 1e-3f) changes.push_back(std::abs(e - before[i]) / before[i]);
                before[i] = e;
            }
        }
        std::ranges::sort(changes);
        return std::pair{changes[changes.size() * 99 / 100], changes.back()};
    };
    const auto [boxP99, boxMax] = run(true);
    const auto [lightP99, lightMax] = run(false);
    std::printf("     frame-to-frame GI change away from the glow: boxes p99 %.1f%% max %.1f%%, point lights p99 %.1f%% max %.1f%%\n",
                boxP99 * 100, boxMax * 100, lightP99 * 100, lightMax * 100);
    check(lightP99 < 0.25f * boxP99 && lightMax < 0.15f, "moving glow as point lights: GI steady from frame to frame (no flicker)");
}

/// The atlas the GPU gets, frame to frame, while glowing lights move: probes re-light in steps; with
/// smoothing the values ease toward each step instead of jumping.
void smoothing() {
    const auto run = [&](float seconds) {
        GIWorker w(config());
        w.setSmoothing(seconds);
        w.setStatic(courtyard());
        w.setSky([](Vec3 d) { return d.y > 0 ? SwagGI::RGB{0.3f, 0.45f, 0.8f} : SwagGI::RGB{0.05f, 0.05f, 0.05f}; });
        std::vector<float> prev;
        float worst = 0;
        for (int frame = 0; frame < 150; ++frame) {
            std::vector<SwagGI::Light> lights;
            for (int k = 0; k < 3; ++k) {
                const float a = frame * 0.03f + k * 2.1f; // ~10 cm a frame: re-lights every ~5 frames
                lights.push_back(glowLight({std::cos(a) * 3.5f, 1.5f, -3 + std::sin(a) * 2}));
            }
            w.setEmitterLights(lights, 6);
            w.start(1.0f / 60.0f, {0, 1.5f, -2});
            w.finish();
            const auto& atlas = w.packed().atlas;
            if (frame > 60 && prev.size() == atlas.size()) // settled: count only changes from re-lighting
                for (size_t t = 0; t < atlas.size(); t += 13 * 4) // coefficient 0 of each probe (rgb), valid both frames
                    if (atlas[t + 3] > 0.5f && prev[t + 3] > 0.5f)
                        for (size_t c = 0; c < 3; ++c) worst = std::max(worst, std::abs(atlas[t + c] - prev[t + c]) / std::max(prev[t + c], 0.02f));
            prev = atlas;
        }
        return worst;
    };
    const float raw = run(0.0f), smoothed = run(0.15f);
    std::printf("     biggest frame-to-frame probe change on the GPU with moving lights: %.1f%% raw, %.1f%% smoothed (0.15 s)\n", raw * 100, smoothed * 100);
    check(smoothed < 0.3f * raw, "smoothing turns probe re-light steps into fades (no flicker from moving glow)");
}

/// Glowing lights that never stop moving: how far the bounced light runs behind them, against light that had all the
/// time it wanted. (Probes settling their bounces must not hold up re-lights for lights that moved.)
void movingLightKeepsUp() {
    SwagGI::GIConfig c = SwagGI::GISettings::preset(SwagGI::Quality::Medium).gi;
    const auto lightAt = [](int frame) { return glowLight({std::cos(static_cast<float>(frame) * 0.01f) * 4, 1.5f, -3 + std::sin(static_cast<float>(frame) * 0.01f) * 2}); }; // ~2 m/s
    GIWorker live(c), still(c);
    for (GIWorker* w : {&live, &still}) w->setStatic(courtyard()), w->setSmoothing(0);
    live.setEmitterLights({lightAt(0)}, 6);
    settle(live, {0, 1.5f, -2}, 400);
    double error = 0, sum = 0, ms = 0;
    int longest = 0, since = 0;
    SwagGI::Vec3 last{};
    for (int frame = 1; frame <= 240; ++frame) {
        live.setEmitterLights({lightAt(frame)}, 6);
        live.start(1 / 60.0f, {0, 1.5f, -2}), live.finish();
        ms += live.stats().totalMs;
        const SwagGI::Vec3 lit = live.litEmitters().empty() ? last : live.litEmitters()[0].pos;
        since = (lit - last).lenSq() > 0 ? 0 : since + 1, last = lit, longest = std::max(longest, since);
        if (frame % 60) continue;
        still.setEmitterLights({lightAt(frame)}, 6);
        settle(still, {0, 1.5f, -2}, 400);
        for (int i = 0; i < 40; ++i) {
            const Vec3 p{-5.0f + (i % 8) * 1.4f, 0.8f + (i / 8) * 0.4f, -5.5f + (i % 5) * 1.2f};
            const float a = around(live.grid(), p), b = around(still.grid(), p);
            error += std::abs(a - b), sum += b;
        }
    }
    std::printf("     a light moving 2 m/s: bounced light off by %.0f%% from settled, longest wait for a re-light %d updates, %.2f ms an update\n", 100 * error / sum, longest, ms / 240);
    check(error < 0.25 * sum && longest <= 30, "bounced light keeps up with a light that never stops moving");
}

/// `gi_tests --bench`: Medium quality on a courtyard-sized box scene (~2k triangles): filling the grid from nothing,
/// then how long a light change takes to reach every probe.
void bench() {
    std::vector<GIMesh> scene = courtyard();
    for (int x = -5; x <= 5; ++x) // pillars and crates: ~1.6k more triangles
        for (int z = -5; z <= 5; ++z) scene.push_back(box({x * 2.0f, 0, z * 2.0f}, {x * 2.0f + 0.4f, 1.0f + (x + z + 10) % 3, z * 2.0f + 0.4f}));
    SwagGI::GISettings medium = SwagGI::GISettings::preset(SwagGI::Quality::Medium);
    for (const uint32_t workers : {0u, 1u, 2u}) {
        Jobs jobs;
        jobs.start(workers);
        GIWorker w(medium.gi);
        w.setJobs(&jobs);
        w.setStatic(scene);
        w.setLights({sun()});
        w.setSky([](Vec3 d) { return d.y > 0 ? SwagGI::RGB{0.3f, 0.45f, 0.8f} : SwagGI::RGB{0.05f, 0.05f, 0.05f}; });
        int fill = 0;
        do { w.start(1.0f / 60.0f, {0, 1.5f, 0}), w.finish(), ++fill; } while (fill < 2000 && w.stats().dirty > 0);
        const auto& g = w.grid();
        double total = 0, resolve = 0;
        int rays = 0, updates = 0;
        constexpr int kChanges = 10;
        for (int i = 1; i <= kChanges; ++i) { // the sun moves: how long until every probe has seen it once
            SwagGI::Light l = sun();
            l.dir = SwagGI::Vec3{0.2f + 0.05f * static_cast<float>(i), -0.5f, -1.0f}.norm();
            w.setLights({l});
            const uint32_t from = g.tick;
            bool all = false;
            while (!all) {
                w.start(1.0f, {0, 1.5f, 0}); // dt 1 s: the re-light throttle never holds it back
                w.finish();
                ++updates, total += w.stats().totalMs, resolve += w.stats().resolveMs, rays += w.stats().rays;
                all = true;
                for (const auto& level : g.clipmap.levels) for (const auto& p : level.probes) all &= p.lastTick > from;
            }
        }
        std::printf("bench %u workers: %zu probes lit from nothing in %d updates; sun moved: %.1f updates, %.1f ms in all (resolve %.1f), %d rays, %zu triangles\n",
                    workers, g.clipmap.levels.size() * g.clipmap.levels[0].probes.size(), fill, static_cast<double>(updates) / kChanges, total / kChanges,
                    resolve / kChanges, rays / kChanges, w.stats().triangles);
    }
}

void halfFloats() {
    const auto back = [](uint16_t h) { // half -> float, for checking
        const uint32_t s = (h & 0x8000u) << 16, e = (h >> 10) & 0x1Fu, m = h & 0x3FFu;
        if (e == 0) return std::bit_cast<float>(s) + (s ? -1.0f : 1.0f) * static_cast<float>(m) * std::ldexp(1.0f, -24);
        if (e == 31) return std::bit_cast<float>(s | 0x7F800000u | (m << 13));
        return std::bit_cast<float>(s | ((e + 112u) << 23) | (m << 13));
    };
    bool ok = toHalf(0.0f) == 0 && toHalf(1.0f) == 0x3C00 && toHalf(-2.0f) == 0xC000 && toHalf(65504.0f) == 0x7BFF && toHalf(1e9f) == 0x7BFF &&
              toHalf(1e4f) == 0x70E2 && toHalf(5.9604645e-8f) == 0x0001 && back(toHalf(0.1f)) == 0.0999755859375f;
    float worst = 0;
    for (float f = 1e-4f; f < 6e4f; f *= 1.0137f) worst = std::max(worst, std::abs(back(toHalf(f)) - f) / f);
    check(ok && worst <= 1.0f / 2048.0f + 1e-7f, "half floats: exact cases, and within half an ulp everywhere in range");
}

} // namespace

/// Something static moved: only the probes near where it was and where it is re-light (not all of
/// them), and with adaptive budgets each update stays short.
void localChanges() {
    GIWorker w(config());
    std::vector<GIMesh> scene = courtyard();
    scene.push_back(box({-2, 0, 2}, {-1, 1, 3}));
    w.setStatic(scene);
    w.setLights({sun()});
    settle(w, {0, 1.5f, 0}, 200);
    const int total = [&] { int n = 0; for (const auto& l : w.grid().clipmap.levels) n += static_cast<int>(l.probes.size()); return n; }();
    std::vector<std::shared_ptr<const GIMesh>> moved;
    for (size_t i = 0; i + 1 < scene.size(); ++i) moved.push_back(std::make_shared<const GIMesh>(scene[i]));
    moved.push_back(std::make_shared<const GIMesh>(box({-1, 0, 2}, {0, 1, 3})));
    w.setStatic(std::move(moved), {{{-2, 0, 2}, {-1, 1, 3}}, {{-1, 0, 2}, {0, 1, 3}}});
    w.start(1.0f / 60.0f, {0, 1.5f, 0});
    w.finish();
    const int dirty = w.stats().dirty + w.stats().probes;
    std::printf("     moved a crate: %d of %d probes re-lit\n", dirty, total);
    check(dirty > 0 && dirty < total / 2 && w.stats().triangles == 12u * (scene.size()), "a moved static box re-lights the probes near it, not all");
}

int main(int argc, char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1 && std::string_view(argv[1]) == "--bench") {
        bench();
        return 0;
    }
    halfFloats();
    serialMatchesJobs();
    staysOffTheMainThread();
    workerCountChangesMidUpdate();
    sunBouncesUnderTheRoof();
    emittersLightAndFollow();
    movingEmittersDontStarve();
    unlitProbesAreInvalid();
    flicker();
    smoothing();
    localChanges();
    movingLightKeepsUp();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
