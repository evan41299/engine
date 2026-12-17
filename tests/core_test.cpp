// Headless tests for engine core pieces with no GPU: the profiler (with a fake GPU timer) and the
// project file's rendering settings, and file names that must work on every OS.
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <string>
#include <cstdarg>
#include <filesystem>
#include <fstream>
#include <thread>
#include <unordered_map>

#include <raylib.h>

#include <engine/core/FileNames.hpp>
#include <engine/core/Profiler.hpp>
#include <engine/core/Watchdog.hpp>
#include <engine/project/Project.hpp>

using namespace eng;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += ok ? 0 : 1;
}

void spin(double ms) { // busy-wait: sleeps are too coarse to measure zones with
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double, std::milli>(ms);
    while (std::chrono::steady_clock::now() < end) {}
}

// A GPU whose answers arrive `lag` frames late, with a clock advancing 1 ms per timestamp.
struct FakeGpu {
    static inline unsigned next = 1;
    static inline std::unordered_map<unsigned, uint64_t> stamps;
    static inline std::unordered_map<unsigned, int> age;
    static inline uint64_t clock = 0;
    static inline int lag = 2;
    static void tick() {
        for (auto& [q, a] : age) ++a;
    }
    static constexpr GpuTimerBackend backend{
        [] {},
        [](int n, unsigned* q) {
            for (int i = 0; i < n; ++i) q[i] = next++;
        },
        [](unsigned q) {
            clock += 1'000'000;
            stamps[q] = clock;
            age[q] = 0;
        },
        [](unsigned q) { return age.contains(q) && age[q] >= lag; },
        [](unsigned q) { return stamps[q]; }};
};

void profiler() {
    Profiler& p = Profiler::get();
    p.setGpuBackend(&FakeGpu::backend);
    const Profiler::Id outer = p.intern("Outer"), inner = p.intern("Inner"), gpuZone = p.intern("GpuWork");
    check(p.intern("Outer") == outer && p.name(inner) == "Inner", "names intern to stable ids");

    for (int f = 0; f < 10; ++f) {
        p.beginFrame();
        p.push(outer);
        spin(1.0);
        p.push(inner);
        spin(2.0);
        p.pop();
        p.pop();
        p.gpuPush(gpuZone); // two timestamps: 1 ms apart on the fake clock
        p.gpuPop();
        p.count(p.intern("Things"), 7);
        p.endFrame();
        FakeGpu::tick();
    }
    check(p.frames() == 10, "frames are recorded");
    const auto& last = p.frame(p.frames() - 1);
    check(last.cpu.size() == 2 && last.cpu[0].depth == 0 && last.cpu[1].depth == 1, "zones nest by depth");
    check(last.cpu[1].ms >= 1.9f && last.cpu[0].ms >= last.cpu[1].ms + 0.9f, "zone times are measured");

    const auto stats = p.stats(0, p.frames(), false);
    const auto find = [&](Profiler::Id id) { return *std::ranges::find(stats, id, &Profiler::Stats::name); };
    const auto o = find(outer), i = find(inner);
    check(std::abs(o.selfMs - (o.totalMs - i.totalMs)) < 0.05f, "self time = total minus children");
    check(i.selfMs > o.selfMs && stats.front().name == inner, "sorted by self time");
    check(o.calls == 1.0f && o.maxMs >= o.totalMs, "calls and max per frame");

    // GPU answers came back for all but the last `lag` frames, and none were invented.
    int resolved = 0;
    for (size_t k = 0; k < p.frames(); ++k) resolved += p.frame(k).gpuMs >= 0.0f;
    check(resolved >= 7 && resolved <= 9, "GPU results arrive a few frames late");
    check(std::abs(p.frame(0).gpuMs - 1.0f) < 1e-3f && p.frame(0).gpu[0].ms == p.frame(0).gpuMs, "GPU zone time from timestamps");
    check(p.frame(p.frames() - 1).gpuMs < 0.0f, "the newest frame's GPU time is still pending");
    check(last.counters.size() == 1 && last.counters[0].second == 7.0, "counters");

    // Paused: no new frames, but pending GPU answers still land.
    p.setPaused(true);
    for (int f = 0; f < 4; ++f) {
        p.beginFrame();
        p.push(outer);
        p.pop();
        p.endFrame();
        FakeGpu::tick();
    }
    check(p.frames() == 10, "paused: nothing recorded");
    check(p.frame(p.frames() - 1).gpuMs >= 0.0f, "paused: the last frames' GPU times still arrive");
    p.setPaused(false);

    // Unbalanced scopes are closed at the frame's end; the ring keeps the newest kHistory frames.
    p.beginFrame();
    p.push(outer);
    p.endFrame();
    check(p.frame(p.frames() - 1).cpu[0].ms >= 0.0f, "open zones close at frame end");
    for (size_t f = 0; f < Profiler::kHistory + 5; ++f) {
        p.beginFrame();
        p.endFrame();
    }
    check(p.frames() == Profiler::kHistory && p.frame(p.frames() - 1).index > p.frame(0).index, "history ring wraps");
    p.setGpuBackend(nullptr);
}

void projectSettings() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "engine_core_test_project";
    fs::remove_all(dir);
    auto p = Project::create(dir, "T");
    check(p.has_value(), "project created");
    if (!p) return;
    p->settings.resolution = {0.5f, 240, true};
    p->settings.antiAliasing = AntiAliasing::Msaa4x;
    PostSettings& post = p->settings.post;
    post.hdr = false;
    post.bloom.intensity = 0.7f;
    post.tonemap.params["curve"] = material::ParamValue{{1.0f}, 1, false, {}};
    PostEffect retro = PostEffect::of("engine:post/Retro.post.glsl");
    retro.enabled = false;
    retro.params["colorBits"] = material::ParamValue{{4.0f}, 1, false, {}};
    retro.params["palette"] = material::ParamValue{{}, 0, false, "textures/pal.png"};
    post.effects = {retro, PostEffect::of("engine:post/CRT.post.glsl")};
    for (const char* c : {"space", "pad_a", "pad_rt"}) p->input.bind("Jump", *parseControl(c));
    p->input.bind("forward", *parseControl("pad_ly-"));
    ReflectionSettings& refl = p->settings.lighting.reflections;
    refl.enabled = true;
    refl.apply(ReflectionSettings::Quality::High);
    refl.maxPlanes = 5;
    refl.quality = ReflectionSettings::Quality::Custom;
    p->settings.lighting.method = Illumination::BlobShadows;
    p->settings.lighting.blobs.direction = 0.6f;
    p->settings.lighting.blobs.maxCasters = 12;
    check(p->save(), "project saved");

    const auto q = Project::load(dir);
    check(q.has_value(), "project loaded");
    if (!q) return;
    const ProjectSettings& s = q->settings;
    check(q->input == p->input, "input bindings round-trip");
    check(s.resolution.scale == 0.5f && s.resolution.height == 240 && s.resolution.pixelated, "resolution round-trips");
    check(s.antiAliasing == AntiAliasing::Msaa4x && ProjectSettings{}.antiAliasing == AntiAliasing::Off, "anti-aliasing round-trips, off by default");
    check(!s.post.hdr && s.post.bloom.intensity == 0.7f && s.post.tonemap.params.at("curve").v[0] == 1.0f, "tonemap and bloom round-trip");
    check(s.post.effects.size() == 2 && s.post.effects[0].shader == retro.shader && !s.post.effects[0].enabled &&
              s.post.effects[0].params.at("colorBits").v[0] == 4.0f && s.post.effects[0].params.at("palette").texture == "textures/pal.png" &&
              s.post.effects[1].enabled,
          "effect chain round-trips in order with its parameters");
    check(s.lighting.method == Illumination::BlobShadows && s.lighting.blobs.direction == 0.6f && s.lighting.blobs.maxCasters == 12,
          "blob shadow mode and settings round-trip");
    const ReflectionSettings& r = s.lighting.reflections;
    check(r.enabled && r.quality == ReflectionSettings::Quality::Custom && r.maxPlanes == 5 && r.resolution == 0.75f && r.fullDistance == 15.0f,
          "planar reflection settings round-trip (a preset with edits on top)");
    check(!ProjectSettings{}.lighting.reflections.enabled && !safeSettings(s).lighting.reflections.enabled && !safeSettings(s).depthPrepass && !safeSettings(s).post.enabled,
          "reflections: off by default; safe mode also skips them and the depth prepass");
    check(Resolution{1.0f, 240, false}.size(1920, 1080) == std::array<int, 2>{427, 240}, "fixed height keeps the aspect");
    check(Resolution{0.5f, 0, false}.size(1280, 720) == std::array<int, 2>{640, 360}, "scale");
    fs::remove_all(dir);
}

std::string g_logged; // what the watchdog wrote (raylib's TraceLog callback)
void captureLog(int, const char* fmt, va_list args) {
    char line[512];
    std::vsnprintf(line, sizeof line, fmt, args);
    g_logged += line;
    g_logged += '\n';
}

void watchdog() {
    Profiler& p = Profiler::get();
    p.beginFrame();
    const auto outer = p.intern("Render View"), inner = p.intern("GI Wait");
    p.push(outer);
    p.push(inner);
    check(p.liveStack() == "Render View > GI Wait", "the profiler knows which zones the main thread is in");
    {
        SetTraceLogCallback(captureLog);
        Watchdog dog(0.3); // a "frame" that never ends: we sit inside the zones
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
        check(g_logged.find("main thread in: Render View > GI Wait") != std::string::npos, "the watchdog logs where a stuck main thread is");
        p.pop();
        p.pop();
        p.endFrame();
        p.beginFrame();
        std::this_thread::sleep_for(std::chrono::milliseconds(400));
        check(g_logged.find("frames resumed") != std::string::npos, "...and when frames resume");
    }
    SetTraceLogCallback(nullptr);
    p.endFrame();
    check(p.liveStack() == "(between zones)", "no open zones between frames");
}

void portableNames() {
    namespace fs = std::filesystem;
    using files::nameProblem;
    for (const char* ok : {"wood.png", "My Scene.scene.json", "conveyor.swag", "console.txt", "com10.png", "lpt0", ".gitkeep"})
        check(nameProblem(ok).empty(), ok);
    for (const char* bad : {"", ".", "..", "boss:phase2.png", "a/b", "a\\b", "what?.txt", "trailing.", "trailing ", "CON",
                            "nul.txt", "Com1.png", "lpt9.json", "tab\tname"})
        check(!nameProblem(bad).empty(), (std::string("rejects '") + bad + "'").c_str());
    check(!nameProblem(std::string(256, 'a')).empty(), "rejects 256-byte names");

    const fs::path dir = fs::temp_directory_path() / "eng_names_test";
    fs::remove_all(dir);
    fs::create_directories(dir / "Textures" / "Props");
    std::ofstream(dir / "Textures" / "Props" / "Wood.png") << "x";
    check(files::onDiskSpelling(dir, "Textures/Props/Wood.png") == "Textures/Props/Wood.png", "exact spelling kept");
    check(files::onDiskSpelling(dir, "textures/props/WOOD.png") == "Textures/Props/Wood.png", "case-only mismatch resolved");
    check(files::onDiskSpelling(dir, "textures/missing.png").empty(), "missing file stays missing");

    files::CaseFix fix;
    std::string onDisk;
    const fs::path resolved = fix.resolve(dir, "textures/props/wood.png", &onDisk);
    check(onDisk == "Textures/Props/Wood.png" && fs::exists(resolved), "CaseFix loads the disk spelling and reports it");
    onDisk.clear();
    (void)fix.resolve(dir, "textures/props/wood.png", &onDisk);
    check(onDisk.empty(), "CaseFix reports a misspelling once");

    // Long, but short enough to create under Windows' temp folder: the audit's limit is lowered instead.
    const std::string longName = std::string(60, 'n') + ".png";
    std::ofstream(dir / "Textures" / longName) << "x";
#ifndef _WIN32 // Windows can't create these: that's the point
    std::ofstream(dir / "Textures" / "props") << "x";
    std::ofstream(dir / "boss:phase2.png") << "x";
#endif
    const auto issues = files::audit(dir, 64);
    const auto flagged = [&](std::string_view what) {
        return std::ranges::any_of(issues, [&](const files::Issue& i) { return i.path.find(what) != std::string::npos; });
    };
    check(flagged(longName), "audit flags long paths");
#ifndef _WIN32
    check(flagged("boss:phase2.png"), "audit flags Windows-only bad names");
    check(issues.size() == 3 && flagged("Textures/"), "audit flags case-only clashes once");
#endif
    fs::remove_all(dir);
}

} // namespace

int main() {
    profiler();
    projectSettings();
    portableNames();
    watchdog();
    std::printf("%s (%d failed)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
