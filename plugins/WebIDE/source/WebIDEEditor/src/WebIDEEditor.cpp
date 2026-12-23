// The WebIDE plugin's editor module: the /ide mount on the Http plugin's server (Window > Web Server
// turns it on), with its setting there (the engine's content editable or not), and the main-thread
// answers for the page: errors (Swag diagnose / shader compile, as the built-in code editor does),
// completion, hover and parameter hints (SwagAssist).
#include <imgui.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/core/Platform.hpp>
#include <engine/plugin/Plugins.hpp>
#include <engine/render/MaterialLibrary.hpp>
#include <engine/render/MaterialParams.hpp>
#include <engine/render/ShaderBuild.hpp>
#include <engine/script/ScriptSystem.hpp>

#include "EditorExtensions.hpp"
#include "WebIDEFiles.hpp"
#include "code/SwagAssist.hpp"
#include "panels/Panels.hpp"

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

struct State {
    std::shared_ptr<webide::Files> files; // made on the first frame (the project's folders come from the editor)
    code::SwagAssist assist;              // the last document asked about
    std::string assisted;                 // its file + text
};

State& state() {
    static State s;
    return s;
}

/// The script's in-game path: under the project's scripts, or one of the engine's Swag libraries.
std::string gamePathOf(EditorContext& ctx, const fs::path& file) {
    std::error_code ec;
    fs::path rel = fs::relative(file, ctx.scripts.scriptRoot(), ec);
    if (rel.empty() || *rel.begin() == "..") rel = fs::relative(file, eng::engineContentDir() / "swag", ec);
    return eng::utf8Generic(rel);
}

json problems(EditorContext& ctx, const fs::path& file, const std::string& text) {
    json out = json::array();
    const auto add = [&](int line, bool error, const std::string& message) { out.push_back({{"line", line}, {"error", error}, {"text", message}}); };
    if (file.extension() == ".swag") {
        std::error_code ec;
        const fs::path rel = fs::relative(file, ctx.scripts.scriptRoot(), ec);
        if (rel.empty() || *rel.begin() == "..") return out; // an engine library: checked through the scripts that use it
        for (const auto& m : ctx.scripts.diagnose(eng::utf8Generic(rel), text))
            if (m.kind == eng::ScriptMessage::Kind::Error || m.kind == eng::ScriptMessage::Kind::Warning) add(m.line, m.kind == eng::ScriptMessage::Kind::Error, m.text);
        return out;
    }
    if (!ctx.materials) return out;
    // A shader: compiled for real from the page's text (a material hot-swaps on success; an include
    // recompiles what uses it), as the built-in code editor does.
    const std::string key = ctx.materials->assets().keyOf(file);
    if (key.empty()) return out;
    std::vector<eng::shader::Diagnostic> diags;
    if (eng::material::isMaterial(key) || eng::material::isPost(key)) diags = ctx.materials->compile(key, text);
    else if (diags = ctx.materials->compileDependents(key, text); diags.empty()) diags = eng::shader::lint(key, text);
    for (const auto& d : diags) add(d.file == key ? d.line : 0, d.error, d.file == key || d.file.empty() ? d.message : d.file + ":" + std::to_string(d.line) + ": " + d.message);
    return out;
}

json assist(EditorContext& ctx, const std::string& action, const fs::path& file, const json& req) {
    const std::string text = req.value("text", std::string{});
    if (action == "check") return {{"problems", problems(ctx, file, text)}};
    if (file.extension() != ".swag") return json::object(); // completion and hints: Swag only (shaders: the page's own words)
    State& st = state();
    const auto line = req.value("line", size_t{0}), column = req.value("column", size_t{0});
    if (std::string key = eng::utf8(file) + '\n' + text; key != st.assisted) {
        st.assist.update(ctx.scripts, gamePathOf(ctx, file), text);
        st.assisted = std::move(key);
    }
    if (action == "complete") {
        json items = json::array();
        for (const auto& c : st.assist.complete(line, column, req.value("prefix", std::string{}))) items.push_back({{"insert", c.insert}, {"label", c.label}});
        return {{"items", items}};
    }
    if (action == "hover") {
        const auto info = st.assist.describe(line, column);
        return info ? json{{"title", info->title}, {"doc", info->doc}} : json::object();
    }
    if (action == "signature") {
        const auto call = st.assist.callAt(line, column);
        if (!call) return json::object();
        json params = json::array();
        for (const auto& [name, type] : call->params) params.push_back({{"name", name}, {"type", type}});
        return {{"name", call->name}, {"params", params}, {"returns", call->returns}, {"doc", call->doc}, {"arg", call->arg}};
    }
    return {{"error", "Unknown action " + action}};
}

/// The Web IDE's part of Window > Web Server.
void settings() {
    State& st = state();
    if (!st.files) return;
    bool engine = !st.files->readOnly("engine");
    if (ImGui::Checkbox("Allow editing the engine's content", &engine)) st.files->setReadOnly("engine", !engine);
    ImGui::SetItemTooltip("The engine's own shaders and Swag libraries (content/): read-only unless this is on");

    // How often the pages ask for things: slower is lighter on the editor (polls stat the open tabs; checks run on the main thread).
    webide::Tuning& t = st.files->tuning;
    const auto slider = [](const char* label, std::atomic<int>& v, int lo, int hi, const char* fmt, const char* tip) {
        int x = v.load();
        ImGui::SetNextItemWidth(160);
        if (ImGui::SliderInt(label, &x, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp)) v = x;
        ImGui::SetItemTooltip("%s", tip);
    };
    slider("Check for saves every", t.pollMs, 500, 15000, "%d ms", "Each page asks whether open files were saved by someone else, and says it's still here (hidden pages: 4x less)");
    slider("Check problems after typing", t.checkMs, 0, 5000, "%d ms", "How long after typing stops the editor checks the file for errors (on the main thread). 0: only when saved");
    slider("Look for new files every", t.rescanS, 2, 120, "%d s", "Walking the project's folders for scripts and shaders; files made from the page show at once");
}

void mountOnce(EditorContext& ctx) {
    State& st = state();
    if (st.files) return;
    const fs::path assets = ctx.materials ? ctx.materials->assets().root() : ctx.scripts.scriptRoot().parent_path();
    st.files = std::make_shared<webide::Files>(std::vector<webide::Root>{{"project", assets, false}, {"engine", eng::engineContentDir(), true}});
    eng::http::Mount m = webide::mount(st.files, eng::plugins::enginePluginDir() / "WebIDE" / "content" / "web",
                                       [&ctx](const std::string& action, const fs::path& file, const json& req) { return assist(ctx, action, file, req); });
    m.panel = settings;
    eng::http::server().mount(std::move(m));
}

class WebIDEEditorModule final : public eng::plugins::Module {
public:
    void startup() override { editor::extensions::addTicker({"Web IDE", mountOnce}); }
    void shutdown() override {
        eng::http::server().unmount("/ide");
        editor::extensions::removeTicker("Web IDE");
        state().files.reset();
    }
};

} // namespace

ENGINE_MODULE(WebIDEEditor, WebIDEEditorModule);
