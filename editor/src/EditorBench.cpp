// Profiler > What's slow?: the viewport's rendering features turned off one at a time (the Show menu's
// switches, and a few project settings on a copy), each timed over a second and a half after it
// settles, then everything put back. What a feature costs is how much the slower of the CPU and the
// GPU speeds up without it.
#include <algorithm>
#include <format>

#include <engine/core/Application.hpp>
#include <engine/core/Console.hpp>
#include <engine/core/Profiler.hpp>
#include <engine/render/RenderPipeline.hpp>

#include "EditorLayer.hpp"
#include "Workspace.hpp"

namespace {
constexpr int kSettle = 40, kMeasure = 90; // frames
}

void EditorLayer::benchApply(const BenchCase& c) {
    Workspace::Prefs& p = workspace_->prefs();
    p = bench_.prefs;
    eng::ProjectSettings s = app_->safeMode() ? eng::safeSettings(project_.settings) : project_.settings;
    if (c.change) c.change(p, s);
    pipeline_->configure(s); // a copy: project.json isn't touched
}

void EditorLayer::startBench() {
    if (bench_.running) return;
    using P = Workspace::Prefs;
    using S = eng::ProjectSettings;
    const auto off = [](bool P::* flag) { return [flag](P& p, S&) { p.*flag = false; }; };
    bench_ = {};
    bench_.prefs = workspace_->prefs();
    bench_.cases = {{"Everything on", {}},
                    {"Post processing", off(&P::showPostProcessing)},
                    {"Shadows", off(&P::showShadows)},
                    {"Contact shadows", off(&P::showContactShadows)},
                    {"Reflections", off(&P::showReflections)},
                    {"Sky", off(&P::showSky)},
                    {"Fog", off(&P::showFog)},
                    {"Weather", off(&P::showWeather)},
                    {"Raised snow", off(&P::showSnowCaps)},
                    {"Editor overlays (G)", off(&P::showGizmos)},
                    {"Movable meshes", off(&P::showMovableMeshes)},
                    {"Static meshes", off(&P::showStaticMeshes)},
                    {"Half resolution", [](P&, S& s) { s.resolution.scale *= 0.5f, s.resolution.height /= 2; }},
                    {"Depth prepass", [](P&, S& s) { s.depthPrepass = false; }}};
    const auto& gi = project_.settings.lighting.gi;
    if (gi.enabled && gi.probes.quality != SwagGI::Quality::Low && gi.probes.quality != SwagGI::Quality::Medium)
        bench_.cases.push_back({"GI at Medium quality", [](P&, S& s) { s.lighting.gi.probes = SwagGI::GISettings::preset(SwagGI::Quality::Medium); }});
    bench_.cases.push_back({"Global illumination", off(&P::showGI)}); // last but one: turning it back on re-lights probes
    bench_.cases.push_back({"Everything on (again)", {}}); // the baseline twice: what drifted meanwhile (GI settling, the OS) is the noise
    // Workspace prefs from the Show menu: the first rows are "without X"; the baseline row says what it is.
    bench_.running = true;
    profiler_.bench.rows.clear();
    benchApply(bench_.cases.front());
}

void EditorLayer::benchTick() {
    if (!bench_.running) return;
    auto& pr = eng::Profiler::get();
    if (pr.paused()) pr.setPaused(false);
    const BenchCase& c = bench_.cases[bench_.at];
    profiler_.bench.status = std::format("Testing without {} ({}/{})...", c.name, bench_.at + 1, bench_.cases.size());
    if (bench_.at == 0) profiler_.bench.status = std::format("Timing everything on (1/{})...", bench_.cases.size());
    ++bench_.frames;
    if (bench_.frames == kSettle && pr.frames()) bench_.from = pr.frame(pr.frames() - 1).index;
    if (bench_.frames < kSettle + kMeasure) return;

    ProfilerPanel::BenchRow row{c.name};
    int n = 0, g = 0;
    float gpu = 0;
    for (size_t i = 0; i < pr.frames(); ++i) {
        const auto& f = pr.frame(i);
        if (f.index <= bench_.from) continue;
        float wait = 0;
        for (const auto& z : f.cpu)
            if (z.depth == 0 && pr.name(z.name) == "Present & Wait") wait = z.ms;
        row.work += f.cpuMs - wait, row.frame += f.cpuMs, ++n;
        if (f.gpuMs >= 0) gpu += f.gpuMs, ++g;
    }
    if (n) row.work /= static_cast<float>(n), row.frame /= static_cast<float>(n);
    row.gpu = g ? gpu / static_cast<float>(g) : -1.0f;
    profiler_.bench.rows.push_back(row);

    if (++bench_.at < bench_.cases.size()) {
        bench_.frames = 0;
        return benchApply(bench_.cases[bench_.at]);
    }
    // Done: everything back as it was, and the answer in the console too.
    workspace_->prefs() = bench_.prefs;
    applyProjectSettings();
    bench_.running = false;
    profiler_.bench.status.clear();
    const auto& rows = profiler_.bench.rows;
    const float base = (std::max(rows[0].work, rows[0].gpu) + std::max(rows.back().work, rows.back().gpu)) * 0.5f;
    std::vector<const ProfilerPanel::BenchRow*> sorted;
    for (size_t i = 1; i + 1 < rows.size(); ++i) sorted.push_back(&rows[i]);
    std::ranges::sort(sorted, {}, [&](const auto* r) { return std::max(r->work, r->gpu); });
    const auto say = [](const std::string& line) { eng::console().print(line), TraceLog(LOG_INFO, "BENCH: %s", line.c_str()); };
    say(std::format("What's slow (everything on: CPU {:.2f} ms, GPU {:.2f} ms):", rows[0].work, rows[0].gpu));
    for (const auto* r : sorted) say(std::format("  without {:<22} saves {:6.2f} ms (CPU {:.2f}, GPU {:.2f})", r->name, base - std::max(r->work, r->gpu), r->work, r->gpu));
}
