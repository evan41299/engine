#include "../ui/NumberFields.hpp"
#include "panels/ProfilerPanel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <imgui.h>

using eng::Profiler;

namespace {

constexpr int kWindows[] = {30, 60, 120, 300};
constexpr const char* kWindowNames[] = {"30 frames", "60 frames", "120 frames", "300 frames"};
constexpr std::string_view kWait = "Present & Wait"; // the loop's idle time (Application.cpp)

ImU32 zoneColor(std::string_view name, float alpha = 1.0f) {
    const size_t h = std::hash<std::string_view>{}(name);
    if (name == kWait) return ImColor(0.35f, 0.35f, 0.4f, alpha); // idle reads as grey
    return ImColor::HSV(static_cast<float>(h % 360) / 360.0f, 0.45f, 0.85f, alpha);
}

std::string msText(float ms) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.2f ms", static_cast<double>(ms));
    return buf;
}

float waitMs(const Profiler& p, const Profiler::Frame& f) {
    for (const auto& z : f.cpu)
        if (z.depth == 0 && p.name(z.name) == kWait) return z.ms;
    return 0.0f;
}

} // namespace

const Profiler::Frame* ProfilerPanel::shown(Profiler& p) const {
    if (p.frames() == 0) return nullptr;
    if (selected_)
        for (size_t i = p.frames(); i-- > 0;)
            if (p.frame(i).index == selected_) return &p.frame(i);
    // Latest frame whose GPU answer has arrived (a few frames back), else the latest.
    for (size_t i = p.frames(), k = 0; i-- > 0 && k < 6; ++k)
        if (p.frame(i).gpuMs >= 0.0f || !p.gpuSupported()) return &p.frame(i);
    return &p.frame(p.frames() - 1);
}

void ProfilerPanel::toolbar(Profiler& p) {
    if (ImGui::Button(p.paused() ? "Resume" : "Pause")) {
        p.setPaused(!p.paused());
        if (!p.paused()) selected_ = 0;
    }
    ImGui::SetItemTooltip("Freeze the history to inspect it (clicking a frame in the graph also pauses)");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110);
    ImGui::Combo("Average", &window_, kWindowNames, static_cast<int>(std::size(kWindowNames)));
    ImGui::SetItemTooltip("Frames the table and counters average over");

    // Averages over the window: frame time, work (frame minus waiting), GPU.
    const size_t n = std::min<size_t>(p.frames(), static_cast<size_t>(kWindows[window_]));
    float cpu = 0, work = 0, gpu = 0;
    int gpuFrames = 0;
    for (size_t i = p.frames() - n; i < p.frames(); ++i) {
        const auto& f = p.frame(i);
        cpu += f.cpuMs;
        work += f.cpuMs - waitMs(p, f);
        if (f.gpuMs >= 0) gpu += f.gpuMs, ++gpuFrames;
    }
    if (n == 0) return;
    const float k = 1.0f / static_cast<float>(n);
    ImGui::SameLine();
    ImGui::Text("  Frame %.2f ms (%.0f fps)   CPU work %.2f ms", cpu * k, cpu > 0 ? 1000.0f / (cpu * k) : 0.0f, work * k);
    ImGui::SetItemTooltip("Frame = start to start, including waiting for vsync / the FPS cap.\nCPU work = the frame without that wait.");
    ImGui::SameLine();
    if (!p.gpuSupported()) ImGui::TextDisabled("   GPU: no timer queries on this GL");
    else ImGui::Text("   GPU %.2f ms", gpuFrames ? gpu / static_cast<float>(gpuFrames) : 0.0f);
}

void ProfilerPanel::graph(Profiler& p) {
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float w = std::max(ImGui::GetContentRegionAvail().x, 50.0f), h = 90.0f;
    ImGui::InvisibleButton("##graph", {w, h});
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, {p0.x + w, p0.y + h}, ImGui::GetColorU32(ImGuiCol_FrameBg));

    const size_t n = p.frames();
    // Scale to the 90th percentile, not the max: one loading hitch shouldn't flatten everything
    // else (hitches are clipped at the top). At least 30 fps in view.
    std::vector<float> times(n);
    for (size_t i = 0; i < n; ++i) times[i] = p.frame(i).cpuMs;
    float top = 34.0f;
    if (n > 0) {
        std::ranges::nth_element(times, times.begin() + static_cast<std::ptrdiff_t>(n * 9 / 10));
        top = std::max(top, times[n * 9 / 10] * 1.4f);
    }
    const auto y = [&](float ms) { return p0.y + h - std::min(ms / top, 1.0f) * h; };
    for (const float ref : {1000.0f / 60.0f, 1000.0f / 30.0f}) { // budget lines
        dl->AddLine({p0.x, y(ref)}, {p0.x + w, y(ref)}, IM_COL32(255, 255, 255, 50));
        if (ref < 20 && y(1000.0f / 30.0f) > y(ref) - ImGui::GetTextLineHeight()) continue; // too close to the 30 fps label
        dl->AddText({p0.x + 3, y(ref) - ImGui::GetTextLineHeight()}, IM_COL32(255, 255, 255, 110), ref < 20 ? "60 fps" : "30 fps");
    }
    const float bw = w / static_cast<float>(Profiler::kHistory);
    const float mouseX = ImGui::GetIO().MousePos.x;
    for (size_t i = 0; i < n; ++i) {
        const auto& f = p.frame(i);
        const float x0 = p0.x + w - static_cast<float>(n - i) * bw, x1 = x0 + std::max(bw - 1.0f, 1.0f);
        const float work = f.cpuMs - waitMs(p, f);
        const bool sel = f.index == selected_, hot = hovered && mouseX >= x0 && mouseX < x0 + bw;
        dl->AddRectFilled({x0, y(f.cpuMs)}, {x1, y(work)}, IM_COL32(110, 110, 125, sel || hot ? 200 : 120)); // waiting
        dl->AddRectFilled({x0, y(work)}, {x1, p0.y + h}, sel ? IM_COL32(255, 220, 90, 255) : hot ? IM_COL32(255, 170, 80, 255) : IM_COL32(230, 140, 60, 230));
        if (f.gpuMs >= 0) dl->AddRectFilled({x0, y(f.gpuMs) - 1}, {x1, y(f.gpuMs) + 1}, IM_COL32(110, 200, 255, 255));
        if (hot) {
            ImGui::SetTooltip("Frame %llu\nFrame %.2f ms (work %.2f, waiting %.2f)\nGPU %s", static_cast<unsigned long long>(f.index),
                              static_cast<double>(f.cpuMs), static_cast<double>(work), static_cast<double>(f.cpuMs - work),
                              f.gpuMs >= 0 ? msText(f.gpuMs).c_str() : "(pending)");
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) selected_ = f.index, p.setPaused(true);
        }
    }
    ImGui::TextDisabled("Orange: CPU work   Grey: waiting (vsync / FPS cap)   Blue: GPU   Click a frame to inspect it");
}

void ProfilerPanel::timeline(Profiler& p, const Profiler::Frame& f) {
    ImGui::Text("Frame %llu", static_cast<unsigned long long>(f.index));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140);
    ui::SliderFloat("Zoom", &zoom_, 1.0f, 20.0f, "%.1fx", ImGuiSliderFlags_Logarithmic);
    const float rowH = ImGui::GetTextLineHeight() + 4;
    int cpuRows = 1, gpuRows = 0;
    for (const auto& z : f.cpu) cpuRows = std::max(cpuRows, z.depth + 1);
    for (const auto& z : f.gpu) gpuRows = std::max(gpuRows, z.depth + 1);
    const float labelW = 40.0f, h = rowH * static_cast<float>(cpuRows + gpuRows) + (gpuRows ? 6.0f : 0.0f);

    ImGui::BeginChild("##timeline", {0, h + ImGui::GetStyle().ScrollbarSize + 4}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    const float avail = ImGui::GetContentRegionAvail().x - labelW;
    const float total = std::max(f.cpuMs, 0.01f), w = avail * zoom_, scale = w / total;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy({labelW + w, h});
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool hoverChild = ImGui::IsWindowHovered();
    const auto row = [&](const std::vector<Profiler::Zone>& zones, float top, const char* label) {
        dl->AddText({p0.x + 2, top + 2}, ImGui::GetColorU32(ImGuiCol_TextDisabled), label);
        for (const auto& z : zones) {
            const float x0 = p0.x + labelW + z.start * scale, x1 = std::max(x0 + 1.0f, x0 + z.ms * scale);
            const float y0 = top + static_cast<float>(z.depth) * rowH, y1 = y0 + rowH - 1;
            const std::string_view name = p.name(z.name);
            dl->AddRectFilled({x0, y0}, {x1, y1}, zoneColor(name));
            if (x1 - x0 > 30) {
                dl->PushClipRect({x0, y0}, {x1, y1}, true);
                const std::string text = std::string(name) + " " + msText(z.ms);
                dl->AddText({x0 + 3, y0 + 2}, IM_COL32(20, 20, 24, 255), text.c_str());
                dl->PopClipRect();
            }
            if (hoverChild && mouse.x >= x0 && mouse.x < x1 && mouse.y >= y0 && mouse.y < y1)
                ImGui::SetTooltip("%.*s\n%.3f ms (%.1f%% of the frame)\nstarts at %.3f ms", static_cast<int>(name.size()), name.data(),
                                  static_cast<double>(z.ms), static_cast<double>(z.ms / total * 100.0f), static_cast<double>(z.start));
        }
    };
    row(f.cpu, p0.y, "CPU");
    if (gpuRows) {
        const float top = p0.y + rowH * static_cast<float>(cpuRows) + 6;
        dl->AddLine({p0.x, top - 3}, {p0.x + labelW + w, top - 3}, ImGui::GetColorU32(ImGuiCol_Separator));
        row(f.gpu, top, "GPU");
    }
    ImGui::EndChild();
    if (p.gpuSupported() && f.gpuMs < 0) ImGui::TextDisabled("GPU times for this frame haven't arrived yet");
}

void ProfilerPanel::table(Profiler& p, size_t first, size_t n, bool gpu) {
    std::vector<Profiler::Stats> stats = p.stats(first, n, gpu);
    if (stats.empty()) {
        ImGui::TextDisabled(gpu ? "No GPU zones yet" : "No zones yet");
        return;
    }
    float frame = 0;
    for (size_t i = first; i < first + n; ++i) frame += gpu ? std::max(p.frame(i).gpuMs, 0.0f) : p.frame(i).cpuMs;
    frame /= static_cast<float>(std::max<size_t>(n, 1));

    constexpr ImGuiTableFlags flags = ImGuiTableFlags_Sortable | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                                      ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable(gpu ? "##gpu" : "##cpu", 5, flags, {0, std::max(ImGui::GetContentRegionAvail().y - 4, 120.0f)})) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Zone", ImGuiTableColumnFlags_NoSort, 3.0f);
    ImGui::TableSetupColumn("Self ms", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending, 2.0f);
    ImGui::TableSetupColumn("Total ms", ImGuiTableColumnFlags_PreferSortDescending, 1.0f);
    ImGui::TableSetupColumn("Max ms", ImGuiTableColumnFlags_PreferSortDescending, 1.0f);
    ImGui::TableSetupColumn("Calls", ImGuiTableColumnFlags_PreferSortDescending, 0.8f);
    ImGui::TableHeadersRow();
    if (const ImGuiTableSortSpecs* sort = ImGui::TableGetSortSpecs(); sort && sort->SpecsCount > 0) {
        const auto& s = sort->Specs[0];
        const auto key = [&](const Profiler::Stats& x) {
            switch (s.ColumnIndex) {
            case 2: return x.totalMs;
            case 3: return x.maxMs;
            case 4: return x.calls;
            default: return x.selfMs;
            }
        };
        std::ranges::stable_sort(stats, [&](const auto& a, const auto& b) {
            return s.SortDirection == ImGuiSortDirection_Ascending ? key(a) < key(b) : key(a) > key(b);
        });
    }
    for (const auto& s : stats) {
        const std::string_view name = p.name(s.name);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::ColorButton("##c", ImColor(zoneColor(name)), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder,
                           {ImGui::GetTextLineHeight() * 0.6f, ImGui::GetTextLineHeight()});
        ImGui::SameLine();
        ImGui::TextUnformatted(name.data(), name.data() + name.size());
        ImGui::TableNextColumn();
        // Self time with a bar showing its share of the frame.
        const ImVec2 c0 = ImGui::GetCursorScreenPos();
        const float cw = ImGui::GetContentRegionAvail().x, share = frame > 0 ? std::clamp(s.selfMs / frame, 0.0f, 1.0f) : 0.0f;
        ImGui::GetWindowDrawList()->AddRectFilled(c0, {c0.x + cw * share, c0.y + ImGui::GetTextLineHeight()}, zoneColor(name, 0.35f));
        ImGui::Text("%.3f  (%.0f%%)", static_cast<double>(s.selfMs), static_cast<double>(share * 100.0f));
        ImGui::TableNextColumn();
        ImGui::Text("%.3f", static_cast<double>(s.totalMs));
        ImGui::TableNextColumn();
        ImGui::Text("%.3f", static_cast<double>(s.maxMs));
        ImGui::TableNextColumn();
        ImGui::Text("%.1f", static_cast<double>(s.calls));
    }
    ImGui::EndTable();
}

void ProfilerPanel::counters(Profiler& p, size_t first, size_t n) {
    std::vector<std::pair<Profiler::Id, double>> sums;
    for (size_t i = first; i < first + n; ++i)
        for (const auto& [id, v] : p.frame(i).counters) {
            const auto it = std::ranges::find(sums, id, &std::pair<Profiler::Id, double>::first);
            if (it == sums.end()) sums.emplace_back(id, v);
            else it->second += v;
        }
    if (sums.empty()) return ImGui::TextDisabled("No counters yet");
    std::ranges::sort(sums, {}, [&](const auto& x) { return p.name(x.first); });
    if (!ImGui::BeginTable("##counters", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) return;
    for (const auto& [id, sum] : sums) {
        const std::string_view name = p.name(id);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(name.data(), name.data() + name.size());
        ImGui::TableNextColumn();
        ImGui::Text("%.1f / frame", sum / static_cast<double>(std::max<size_t>(n, 1)));
    }
    ImGui::EndTable();
}

void ProfilerPanel::benchView() {
    ImGui::BeginDisabled(!bench.status.empty());
    if (ImGui::Button("Test")) bench.start();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled("%s", bench.status.empty() ? "Turns each rendering feature off in turn (this view only, a couple of seconds each) and times the frame. Keep the camera still."
                                                   : bench.status.c_str());
    if (bench.rows.empty()) return;
    const BenchRow& base = bench.rows.front();
    // The baseline is timed first and again last: their average is what each feature is compared with,
    // and how far apart they are is how much to trust a small difference.
    const bool done = bench.status.empty() && bench.rows.size() > 2 && bench.rows.back().name.starts_with("Everything on");
    const float first = std::max(base.work, base.gpu), last = done ? std::max(bench.rows.back().work, bench.rows.back().gpu) : first;
    const float baseCost = (first + last) * 0.5f, noise = std::fabs(first - last);
    std::vector<const BenchRow*> sorted;
    for (size_t i = 1; i < bench.rows.size() - (done ? 1 : 0); ++i) sorted.push_back(&bench.rows[i]);
    if (done) {
        ImGui::Text("Everything on: %.2f ms at the start, %.2f ms at the end", first, last);
        if (noise > baseCost * 0.08f)
            ImGui::TextColored({1, 0.75f, 0.3f, 1}, "They differ by %.1f ms: something else changed meanwhile (GI settling, the camera, another app). Savings under ~%.1f ms are noise; test again.", noise, noise);
    }
    std::ranges::sort(sorted, {}, [&](const BenchRow* r) { return std::max(r->work, r->gpu) - baseCost; });
    if (!ImGui::BeginTable("##bench", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp)) return;
    ImGui::TableSetupColumn("Without");
    ImGui::TableSetupColumn("Saves");
    ImGui::TableSetupColumn("CPU work");
    ImGui::TableSetupColumn("GPU");
    ImGui::TableSetupColumn("Frame");
    ImGui::TableHeadersRow();
    const auto row = [&](const BenchRow& r, bool isBase) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(r.name.c_str());
        ImGui::TableNextColumn();
        if (isBase) ImGui::TextDisabled("-");
        else {
            const float saved = baseCost - std::max(r.work, r.gpu);
            const float frac = baseCost > 0 ? std::clamp(saved / baseCost, 0.0f, 1.0f) : 0.0f;
            const std::string text = (saved >= 0 ? "" : "+") + msText(std::fabs(saved)) + (saved >= 0.05f ? "  (" + std::to_string(static_cast<int>(frac * 100.0f + 0.5f)) + "%)" : "");
            ImGui::ProgressBar(frac, {-FLT_MIN, 0}, text.c_str());
        }
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(msText(r.work).c_str());
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(r.gpu >= 0 ? msText(r.gpu).c_str() : "-");
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(msText(r.frame).c_str());
    };
    row(base, true);
    for (const BenchRow* r : sorted) row(*r, false);
    ImGui::EndTable();
    ImGui::TextDisabled("Saves: how much faster the slower of CPU and GPU got without it, against the average of the two baselines.");
}

void ProfilerPanel::draw(bool* open) {
    if (!*open) return;
    if (!ImGui::Begin("Profiler", open)) return ImGui::End();
    Profiler& p = Profiler::get();
    toolbar(p);
    graph(p);
    if (const Profiler::Frame* f = shown(p)) {
        if (ImGui::CollapsingHeader("Frame Timeline", ImGuiTreeNodeFlags_DefaultOpen)) timeline(p, *f);
        // Table/counters average the window ending at the inspected frame.
        size_t end = p.frames();
        for (size_t i = p.frames(); i-- > 0;)
            if (p.frame(i).index == f->index) {
                end = i + 1;
                break;
            }
        const size_t n = std::min<size_t>(end, static_cast<size_t>(kWindows[window_])), first = end - n;
        if (ImGui::BeginTabBar("##views")) {
            if (ImGui::BeginTabItem("CPU")) table(p, first, n, false), ImGui::EndTabItem();
            if (p.gpuSupported() && ImGui::BeginTabItem("GPU")) table(p, first, n, true), ImGui::EndTabItem();
            if (ImGui::BeginTabItem("Counters")) counters(p, first, n), ImGui::EndTabItem();
            if (bench.start && ImGui::BeginTabItem("What's slow?")) benchView(), ImGui::EndTabItem();
            ImGui::EndTabBar();
        }
    } else {
        ImGui::TextDisabled("Recording...");
    }
    ImGui::End();
}
