// File > Package Game: the window that checks the build tools, lets you pick them (each platform's
// defaults preselected), and packages the open project with Packager.
#include <algorithm>
#include <chrono>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <engine/core/Platform.hpp>

#include "EditorLayer.hpp"
#include <engine/plugin/Plugins.hpp>

using namespace eng;
using editor::Packager;

namespace {

constexpr ImVec4 kGood{0.45f, 0.9f, 0.5f, 1}, kBad{1.0f, 0.45f, 0.4f, 1}, kDim{0.6f, 0.6f, 0.6f, 1};

void status(const editor::ToolCheck& t, const char* missingHelp) {
    ImGui::SameLine();
    if (t.found) ImGui::TextColored(kGood, "found: %s", t.version.c_str());
    else ImGui::TextColored(kBad, "%s", t.version.empty() ? "not found" : t.version.c_str());
    if (!t.found && missingHelp) ImGui::SetItemTooltip("%s", missingHelp);
}

} // namespace

editor::PackageSettings EditorLayer::packageSettings() const {
    const Workspace::Prefs& p = workspace_->prefs();
    editor::PackageSettings s{p.packageCMake, p.packageGenerator, p.packageCompiler, p.packageShipping, fromUtf8(p.packageOutput), fromUtf8(p.packageEngineSource), {}};
    // What the game needs: the plugins this project turned on (or that are on by default) that have
    // runtime code, and what they depend on. Editor-only plugins (Web Edit) stay out, and so do plugins
    // only they pull in (Http, unless the game turns it on itself: a phone-controller party game).
    const auto& m = eng::plugins::manager();
    std::vector<std::string> todo;
    for (const auto& d : m.plugins()) {
        const auto choice = project_.plugins.find(d.name);
        const bool wanted = choice != project_.plugins.end() ? choice->second : d.enabledByDefault;
        const bool runtime = std::ranges::any_of(d.modules, [](const auto& mod) { return mod.type == eng::plugins::ModuleType::Runtime; });
        if (wanted && runtime && m.enabled(d.name)) todo.push_back(d.name);
    }
    while (!todo.empty()) {
        const std::string name = std::move(todo.back());
        todo.pop_back();
        if (std::ranges::contains(s.plugins, name)) continue;
        s.plugins.push_back(name);
        if (const auto* d = m.find(name)) todo.insert(todo.end(), d->dependencies.begin(), d->dependencies.end());
    }
    return s;
}

void EditorLayer::checkPackageTools() {
    tools_.reset();
    toolsCheck_ = std::async(std::launch::async, [s = packageSettings()] { return editor::detectTools(s); });
}

void EditorLayer::drawPackageWindow() {
    if (!packageOpen_) return;
    packager_.update();
    if (toolsCheck_.valid() && toolsCheck_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) tools_ = toolsCheck_.get();
    if (!tools_ && !toolsCheck_.valid()) checkPackageTools();

    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 50, ImGui::GetFontSize() * 38}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Package Game", &packageOpen_, ImGuiWindowFlags_NoDocking)) return ImGui::End();
    Workspace::Prefs& p = workspace_->prefs();
    const bool busy = packager_.busy();
    bool recheck = false;

    ImGui::TextWrapped("Builds %s into a folder that runs on any %s machine, without the editor: the game, its assets and the "
                       "engine's content. Its C++ (code/) is compiled in, so this needs CMake and a C++ compiler.",
                       project_.name.c_str(),
#if defined(_WIN32)
                       "Windows"
#elif defined(__APPLE__)
                       "Mac"
#else
                       "Linux"
#endif
    );
    ImGui::BeginDisabled(busy);

    ImGui::SeparatorText("Build tools");
    if (!tools_) ImGui::TextDisabled("Checking what's installed...");
    const editor::Toolchain tools = tools_.value_or(editor::Toolchain{});
    // CMake
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16);
    if (ImGui::InputTextWithHint("CMake", "found automatically", &p.packageCMake)) {}
    if (ImGui::IsItemDeactivatedAfterEdit()) recheck = true;
    ImGui::SetItemTooltip("Leave empty to use cmake from PATH (or the one that built this editor); or the full path to cmake%s",
#ifdef _WIN32
                          ".exe (Visual Studio has one in Common7\\IDE\\CommonExtensions\\Microsoft\\CMake\\CMake\\bin)"
#else
                          ""
#endif
    );
    if (tools_) status(tools.cmake, "Install CMake 3.25 or newer from cmake.org (or your package manager), or set its path here");
    if (tools_ && !tools.cmake.found) {
        ImGui::TextColored(kBad, "  CMake 3.25 or newer is needed.");
        ImGui::SameLine();
        if (ImGui::SmallButton("Get CMake")) OpenURL("https://cmake.org/download/");
        ImGui::SameLine();
        ImGui::TextDisabled("then Check Again (or set its path above)");
    }

    // Generator
    const auto gens = editor::generators();
    const editor::GeneratorInfo* gen = &gens.front();
    for (const auto& g : gens)
        if (p.packageGenerator == g.name) gen = &g;
#if !defined(_WIN32)
    if (p.packageGenerator.empty() && tools_ && !tools.ninja.found) gen = &gens[1];
#endif
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16);
    if (ImGui::BeginCombo("Build System", gen->label)) {
        for (size_t i = 0; i < gens.size(); ++i) {
            const auto& g = gens[i];
            std::string label = std::string(g.label) + (i == 0 ? "  (default)" : "");
            if (ImGui::Selectable(label.c_str(), &g == gen)) p.packageGenerator = g.name;
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("What CMake writes the build for (cmake -G)");
    if (tools_ && std::string_view(gen->name) == "Ninja") status(tools.ninja, "Install Ninja (ninja-build), or pick Makefiles");
    if (*gen->note) ImGui::TextColored(kDim, "  %s", gen->note);

    // Compiler
    const auto comps = editor::compilers();
    const editor::CompilerInfo* comp = &comps.front();
    for (const auto& c : comps)
        if (p.packageCompiler == c.label) comp = &c;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16);
    if (ImGui::BeginCombo("Compiler", comp->label)) {
        for (size_t i = 0; i < comps.size(); ++i) {
            std::string label = std::string(comps[i].label) + (i == 0 ? "  (default)" : "");
            if (ImGui::Selectable(label.c_str(), &comps[i] == comp)) p.packageCompiler = comps[i].label;
        }
        ImGui::EndCombo();
    }
    if (tools_)
        for (const auto& [label, check] : tools.compilers)
            if (label == comp->label) {
                status(check, "Install it, or pick another compiler");
                if (!check.found) {
#if defined(_WIN32)
                    ImGui::TextDisabled("  Install Visual Studio (Community is free) with \"Desktop development with C++\"");
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Get Visual Studio")) OpenURL("https://visualstudio.microsoft.com/downloads/");
#elif defined(__APPLE__)
                    ImGui::TextDisabled("  Run in a terminal: xcode-select --install");
#else
                    ImGui::TextDisabled("  Install it: sudo apt install build-essential (or clang), dnf install gcc-c++, pacman -S base-devel");
#endif
                }
            }

    // Engine source
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16);
    ImGui::InputTextWithHint("Engine Source", "this editor's own source", &p.packageEngineSource);
    if (ImGui::IsItemDeactivatedAfterEdit()) recheck = true;
    ImGui::SetItemTooltip("The engine's source folder (with CMakeLists.txt). Empty: %s", ENGINE_SOURCE_DIR);
    if (tools_) {
        ImGui::SameLine();
        if (tools.engineSource) ImGui::TextColored(kGood, "found");
        else ImGui::TextColored(kBad, "no engine source there");
    }
    if (ImGui::Button("Check Again")) recheck = true;
    ImGui::SameLine();
    if (ImGui::Button("Defaults")) {
        p.packageCMake.clear(), p.packageGenerator.clear(), p.packageCompiler.clear(), p.packageEngineSource.clear();
        recheck = true;
    }
    ImGui::SetItemTooltip("This platform's defaults: CMake from PATH, %s, %s", gens.front().label, comps.front().label);

    ImGui::SeparatorText("Package");
    int config = p.packageShipping ? 0 : 1;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16);
    if (ImGui::Combo("Configuration", &config, "Shipping\0Development\0")) p.packageShipping = config == 0;
    ImGui::SetItemTooltip("Shipping: optimized, no dev tools, the build to give players.\n"
                          "Development: optimized, with debug drawing and the Shift+F2 overlay, for playtests.");
    const editor::PackagePlan plan = editor::planPackage(project_.root, packageSettings(), tools);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 24);
    ImGui::InputTextWithHint("Output Folder", utf8(plan.output).c_str(), &p.packageOutput);
    ImGui::SetItemTooltip("Where the game folder goes. Empty: <project>/Packaged/<platform>");
    ImGui::EndDisabled();

    if (actions_->dirty()) {
        ImGui::TextColored({1, 0.8f, 0.35f, 1}, "The open scene has unsaved changes: the package uses what's saved.");
        ImGui::SameLine();
        if (ImGui::SmallButton("Save Now")) save();
    }
    const bool ready = tools_ && tools.cmake.found && tools.engineSource;
    if (busy) {
        if (ImGui::Button("Cancel", {ImGui::GetFontSize() * 9, 0})) packager_.cancel();
    } else {
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button("Package", {ImGui::GetFontSize() * 9, 0})) {
            packager_.start(plan, project_.name);
            TraceLog(LOG_INFO, "PACKAGE: %s (%s, %s, %s)", project_.name.c_str(), p.packageShipping ? "Shipping" : "Development", gen->label, comp->label);
        }
        ImGui::EndDisabled();
        if (!ready && tools_) ImGui::SetItemTooltip("Needs CMake and the engine's source (above)");
    }
    using S = Packager::State;
    const S st = packager_.state();
    if (st != S::Idle) ImGui::SameLine();
    const char* what = st == S::Configuring ? "Configuring (the first time also builds the engine: several minutes)"
                       : st == S::Building  ? "Building"
                       : st == S::Copying   ? "Copying"
                       : st == S::Done      ? "Done"
                       : st == S::Failed    ? "Failed"
                       : st == S::Cancelled ? "Cancelled"
                                            : "";
    if (st != S::Idle) {
        const float f = packager_.progress();
        char overlay[96];
        std::snprintf(overlay, sizeof overlay, "%s  %.0f s", what, packager_.seconds());
        ImGui::ProgressBar(busy && f < 0 ? -1.0f * static_cast<float>(ImGui::GetTime()) : (st == S::Done ? 1.0f : std::max(f, 0.0f)),
                           {-FLT_MIN, 0}, overlay);
    }
    if (st == S::Done) {
        if (ImGui::Button("Open Folder")) OpenURL(("file://" + utf8(packager_.result())).c_str());
        ImGui::SameLine();
        ImGui::TextColored(kGood, "%s", utf8(packager_.result()).c_str());
    }

    // The build's output, errors in red; follows new lines while at the bottom.
    if (ImGui::BeginChild("##packageLog", {0, 0}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
        const auto& log = packager_.log();
        ImGuiListClipper clip;
        clip.Begin(static_cast<int>(log.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
                const std::string& l = log[static_cast<size_t>(i)];
                const bool bad = l.find("error") != std::string::npos || l.find("Error") != std::string::npos || l.starts_with("Packaging failed");
                if (bad) ImGui::PushStyleColor(ImGuiCol_Text, kBad);
                ImGui::TextUnformatted(l.c_str());
                if (bad) ImGui::PopStyleColor();
            }
        if (log.size() != packageLogSeen_ && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f) ImGui::SetScrollHereY(1.0f);
        packageLogSeen_ = log.size();
    }
    ImGui::EndChild();
    ImGui::End();
    if (recheck) checkPackageTools();
}
