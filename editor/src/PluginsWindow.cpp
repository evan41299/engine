#include "PluginsWindow.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <string>

#include <imgui.h>

#include <engine/core/Platform.hpp>
#include <engine/plugin/Plugins.hpp>
#include <engine/project/Project.hpp>

namespace fs = std::filesystem;
using namespace eng;

namespace {

bool validName(std::string_view n) {
    return !n.empty() && n.size() <= 48 && std::isalpha(static_cast<unsigned char>(n[0])) &&
           std::ranges::all_of(n, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; });
}

std::string fill(std::string text, std::string_view name) {
    for (size_t at; (at = text.find("@NAME@")) != std::string::npos;) text.replace(at, 6, name);
    return text;
}

constexpr const char* kRuntimeModule = R"(// @NAME@: a plugin's runtime module. It's compiled into the editor and, while the plugin is on, into
// packaged games. Turn the plugin on and off in Window > Plugins; rebuild after changing C++.
//
// What a module can do in startup() (and undo in shutdown()):
//   eng::game::registry().addSystem(...)          gameplay systems (see "How to write game C++")
//   eng::scene_subsystems::add(...)               per-level systems with saved settings, drawing,
//                                                 physics and ground hooks (engine/scene/SceneSubsystem.hpp)
// Components use ENGINE_COMPONENT like game code: available whenever this module is compiled in.
// Its assets go in the plugin's content/ folder: keys "plugin:@NAME@/<path>".
#include <engine/game/Registry.hpp>
#include <engine/plugin/Plugins.hpp>
#include <engine/scene/Components.hpp>

#include <raymath.h>

namespace {

// An example component: Add Component > Game (C++) > @NAME@Spin.
struct @NAME@Spin {
    static constexpr const char* kName = "@NAME@Spin";
    float degreesPerSecond = 90.0f;
    void fields(eng::Fields& f) { f("degreesPerSecond", degreesPerSecond, {.min = -720, .max = 720, .tip = "Turn rate around Y"}); }
};
ENGINE_COMPONENT(@NAME@Spin);

void spin(eng::game::Context& ctx) {
    for (auto [e, s, t] : ctx.registry().view<@NAME@Spin, eng::TransformComponent>().each())
        t.rotation = QuaternionMultiply(QuaternionFromAxisAngle({0, 1, 0}, s.degreesPerSecond * DEG2RAD * ctx.dt), t.rotation);
}

struct @NAME@Module final : eng::plugins::Module {
    void startup() override { eng::game::registry().addSystem({"@NAME@.Spin", eng::game::Phase::Tick, spin}); }
    void shutdown() override { eng::game::registry().removeSystem("@NAME@.Spin"); }
};

} // namespace

ENGINE_MODULE(@NAME@, @NAME@Module);
)";

constexpr const char* kEditorModule = R"(// @NAME@Editor: the plugin's editor module (only in the editor). It adds a panel (Window > @NAME@);
// editor::extensions also takes World Settings sections (EditorExtensions.hpp).
#include <imgui.h>

#include <engine/plugin/Plugins.hpp>
#include <engine/scene/Scene.hpp>

#include "EditorExtensions.hpp"
#include "panels/Panels.hpp"

namespace {

void draw(EditorContext& ctx, bool* open) {
    if (ImGui::Begin("@NAME@", open)) {
        ImGui::TextUnformatted("Hello from the @NAME@ plugin.");
        ImGui::Text("%zu entities in this level", ctx.scene.registry().view<eng::Tag>().size());
    }
    ImGui::End();
}

struct @NAME@EditorModule final : eng::plugins::Module {
    void startup() override { editor::extensions::addPanel({"@NAME@", draw}); }
    void shutdown() override { editor::extensions::removePanel("@NAME@"); }
};

} // namespace

ENGINE_MODULE(@NAME@Editor, @NAME@EditorModule);
)";

} // namespace

bool createPluginSkeleton(const Project& project, const char* name, const char* description, bool editorModule, std::string* error) {
    const auto fail = [&](std::string text) {
        if (error) *error = std::move(text);
        return false;
    };
    if (!validName(name)) return fail("Use letters and digits only, starting with a letter (it names C++ code too)");
    if (plugins::manager().find(name)) return fail(std::string("There's already a plugin called ") + name);
    const fs::path dir = project.root / "plugins" / name;
    std::error_code ec;
    if (fs::exists(dir, ec)) return fail(utf8(dir) + " already exists");

    plugins::Descriptor d;
    d.name = name, d.description = description, d.category = "Project", d.enabledByDefault = true, d.dir = dir, d.fromProject = true;
    d.modules.push_back({name, plugins::ModuleType::Runtime});
    if (editorModule) d.modules.push_back({std::string(name) + "Editor", plugins::ModuleType::Editor});
    if (!plugins::writeDescriptor(d, error)) return false;
    const auto write = [&](const fs::path& file, const char* text) {
        fs::create_directories(file.parent_path(), ec);
        std::ofstream(file, std::ios::binary) << fill(text, name);
    };
    write(dir / "source" / name / "src" / (std::string(name) + "Module.cpp"), kRuntimeModule);
    if (editorModule) write(dir / "source" / (std::string(name) + "Editor") / "src" / (std::string(name) + "EditorModule.cpp"), kEditorModule);
    fs::create_directories(dir / "content", ec);
    std::ofstream(dir / "content" / ".gitkeep");
    return true;
}

bool pluginsWindow(Project& project, bool* open) {
    if (!*open) return false;
    ImGui::SetNextWindowSize({760, 520}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Plugins", open)) {
        ImGui::End();
        return false;
    }
    plugins::Manager& m = plugins::manager();
    bool changed = false;

    static char filter[64] = "";
    ImGui::SetNextItemWidth(260);
    ImGui::InputTextWithHint("##filter", "Search plugins", filter, sizeof filter);
    ImGui::SameLine();
    if (ImGui::Button("New Plugin...")) ImGui::OpenPopup("New Plugin");
    ImGui::SameLine();
    ImGui::TextDisabled("Per project (project.json). New C++ needs a rebuild.");

    // By category, engine plugins and the project's alike.
    std::map<std::string, std::vector<const plugins::Descriptor*>> byCategory;
    for (const plugins::Descriptor& d : m.plugins()) {
        std::string hay = d.name + " " + d.description, needle = filter;
        std::ranges::transform(hay, hay.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::ranges::transform(needle, needle.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (hay.find(needle) != std::string::npos) byCategory[d.category].push_back(&d);
    }
    if (ImGui::BeginChild("list", {0, -ImGui::GetFrameHeightWithSpacing() * 2.5f}, ImGuiChildFlags_Borders)) {
        if (m.plugins().empty()) ImGui::TextDisabled("No plugins found (engine plugins/ or this project's plugins/)");
        for (const auto& [category, list] : byCategory) {
            ImGui::SeparatorText(category.c_str());
            for (const plugins::Descriptor* d : list) {
                ImGui::PushID(d->name.c_str());
                const auto choice = project.plugins.find(d->name);
                bool on = choice != project.plugins.end() ? choice->second : d->enabledByDefault;
                if (ImGui::Checkbox("##on", &on)) {
                    project.plugins[d->name] = on;
                    changed = true;
                }
                ImGui::SetItemTooltip("On for this project (saved in project.json)");
                ImGui::SameLine();
                ImGui::TextUnformatted(d->name.c_str());
                ImGui::SameLine();
                ImGui::TextDisabled("%s  %s", d->version.c_str(), d->fromProject ? "Project" : "Engine");
                ImGui::SameLine(ImGui::GetContentRegionMax().x - 210);
                const auto missing = m.missingModules(d->name, true);
                if (!missing.empty())
                    ImGui::TextColored({1.0f, 0.7f, 0.3f, 1.0f}, "Not built in: rebuild");
                else if (m.running(d->name))
                    ImGui::TextColored({0.4f, 0.9f, 0.5f, 1.0f}, on ? "Running" : "Running (needed)");
                else
                    ImGui::TextDisabled(m.enabled(d->name) ? "On" : "Off");
                if (!missing.empty())
                    ImGui::SetItemTooltip("This editor doesn't have its module %s yet. Rebuild (CMake finds new plugins when it\n"
                                          "configures); it's compiled in from then on.",
                                          missing.front().c_str());
                ImGui::Indent();
                if (!d->description.empty()) ImGui::TextWrapped("%s", d->description.c_str());
                if (!d->dependencies.empty()) {
                    std::string deps;
                    for (const std::string& dep : d->dependencies) deps += (deps.empty() ? "" : ", ") + dep;
                    ImGui::TextDisabled("Needs: %s", deps.c_str());
                }
                ImGui::TextDisabled("%s", utf8(d->dir).c_str());
                ImGui::Unindent();
                ImGui::PopID();
            }
        }
    }
    ImGui::EndChild();
    for (const std::string& p : m.problems()) ImGui::TextColored({1.0f, 0.5f, 0.4f, 1.0f}, "%s", p.c_str());

    // ---- New Plugin ----
    static char name[49] = "", description[128] = "";
    static bool editorModule = true;
    static std::string error;
    if (ImGui::BeginPopupModal("New Plugin", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("A plugin in this project's plugins/ folder, with a C++ module to start from.");
        ImGui::InputText("Name", name, sizeof name);
        ImGui::InputText("Description", description, sizeof description);
        ImGui::Checkbox("Editor module too (a panel)", &editorModule);
        if (!error.empty()) ImGui::TextColored({1.0f, 0.5f, 0.4f, 1.0f}, "%s", error.c_str());
        if (ImGui::Button("Create", {120, 0})) {
            if (createPluginSkeleton(project, name, description, editorModule, &error)) {
                error.clear();
                project.plugins[name] = true;
                changed = true;
                name[0] = description[0] = '\0';
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", {120, 0})) error.clear(), ImGui::CloseCurrentPopup();
        ImGui::TextDisabled("Then rebuild the editor: CMake picks the new plugin up and compiles it in.");
        ImGui::EndPopup();
    }
    ImGui::End();

    if (changed) {
        std::string saveError;
        if (!project.save(&saveError)) ImGui::DebugLog("Plugins: %s\n", saveError.c_str());
    }
    return changed;
}
