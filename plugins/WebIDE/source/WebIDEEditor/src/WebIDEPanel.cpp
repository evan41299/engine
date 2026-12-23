// The WebIDE plugin's editor module: the Web IDE window (server on / off, port, who can connect, the
// link with its token, who's in and what they saved), and the main-thread answers for the page: errors
// (Swag diagnose / shader compile, as the built-in code editor does), completion, hover, parameter hints.
#include <algorithm>
#include <string_view>

#include <imgui.h>
#include <raylib.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/core/Console.hpp>
#include <engine/core/Platform.hpp>
#include <engine/plugin/Plugins.hpp>
#include <engine/render/MaterialLibrary.hpp>
#include <engine/render/MaterialParams.hpp>
#include <engine/render/ShaderBuild.hpp>
#include <engine/script/ScriptSystem.hpp>

#include <qrcodegen.hpp>

#include "EditorExtensions.hpp"
#include "WebIDEServer.hpp"
#include "code/SwagAssist.hpp"
#include "panels/Panels.hpp"

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

struct State {
    std::unique_ptr<webide::Server> server;
    bool requireToken = true; // the link carries a secret; off: anyone who reaches the port
    int port = 8079;
    bool lan = true;          // other devices on the network may connect
    bool engineFiles = false; // the engine's content/ is editable too (else read-only)
    std::string error;
    code::SwagAssist assist;  // the last document asked about
    std::string assisted;     // its file + text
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

void start(EditorContext& ctx) {
    State& st = state();
    std::vector<webide::Root> roots;
    const fs::path assets = ctx.materials ? ctx.materials->assets().root() : ctx.scripts.scriptRoot().parent_path();
    roots.push_back({"project", assets, false});
    roots.push_back({"engine", eng::engineContentDir(), !st.engineFiles});
    st.server = std::make_unique<webide::Server>(std::move(roots), eng::plugins::enginePluginDir() / "WebIDE" / "content" / "web",
                                                 [&ctx](const std::string& action, const fs::path& file, const json& req) { return assist(ctx, action, file, req); });
    st.error.clear();
    st.server->setRequireToken(st.requireToken);
    if (!st.server->start(st.port, st.lan, &st.error)) st.server.reset();
    else eng::console().print("Web IDE: http://" + (st.lan && !webide::lanAddress().empty() ? webide::lanAddress() : std::string("localhost")) + ":" + std::to_string(st.port));
}

/// `text` as a QR code (dark modules on a white quiet zone): phones open the link from their camera.
void qr(const std::string& text, float module) {
    const qrcodegen::QrCode code = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
    const int n = code.getSize(), quiet = 4;
    const float side = static_cast<float>(n + quiet * 2) * module;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList& dl = *ImGui::GetWindowDrawList();
    dl.AddRectFilled(at, {at.x + side, at.y + side}, IM_COL32_WHITE);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
            if (code.getModule(x, y)) {
                const ImVec2 p{at.x + static_cast<float>(x + quiet) * module, at.y + static_cast<float>(y + quiet) * module};
                dl.AddRectFilled(p, {p.x + module, p.y + module}, IM_COL32_BLACK);
            }
    ImGui::Dummy({side, side});
}

void link(const char* label, const std::string& url) {
    ImGui::PushID(label);
    ImGui::TextDisabled("%s", label);
    ImGui::SameLine();
    ImGui::TextUnformatted(url.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Copy")) ImGui::SetClipboardText(url.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton("Open")) OpenURL(url.c_str());
    ImGui::PopID();
}

void panel(EditorContext& ctx, bool* open) {
    ImGui::SetNextWindowSize({480, 620}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Web IDE", open)) return ImGui::End();
    State& st = state();
    const bool on = st.server && st.server->running();

    bool want = on;
    if (ImGui::Checkbox("Server", &want)) {
        if (want) start(ctx);
        else st.server.reset();
    }
    ImGui::SetItemTooltip("Serve a web IDE for this project's Swag scripts and shaders: others open the link below in a browser");
    ImGui::SameLine();
    ImGui::TextColored(on ? ImVec4(0.4f, 0.9f, 0.5f, 1) : ImVec4(0.6f, 0.6f, 0.6f, 1), on ? "running" : "off");

    ImGui::BeginDisabled(on);
    ImGui::SetNextItemWidth(110);
    ImGui::InputInt("Port", &st.port, 0);
    st.port = std::clamp(st.port, 1024, 65535);
    ImGui::Checkbox("Other devices on the network can connect", &st.lan);
    ImGui::SetItemTooltip("Off: only this computer (localhost). On: anyone on your network with the link (it carries a secret token)");
    ImGui::Checkbox("Allow editing the engine's content", &st.engineFiles);
    ImGui::SetItemTooltip("The engine's own shaders and Swag libraries (content/): read-only unless this is on");
    ImGui::EndDisabled();
    if (ImGui::Checkbox("Require the link's token", &st.requireToken) && st.server) st.server->setRequireToken(st.requireToken);
    ImGui::SetItemTooltip("On: only people with the link (it carries a secret) get in. Off: anyone who can reach this port, by just the address");
    if (!st.requireToken && st.lan) ImGui::TextColored({1, 0.75f, 0.3f, 1}, "Anyone on your network can open and save files");
    if (!st.error.empty()) ImGui::TextColored({1, 0.45f, 0.4f, 1}, "%s", st.error.c_str());

    if (on) {
        ImGui::SeparatorText("Link");
        const std::string tail = ":" + std::to_string(st.server->port()) + "/" + (st.requireToken ? "?t=" + st.server->token() : "");
        link("This PC", "http://localhost" + tail);
        static std::string ip;
        static double asked = -10.0;
        if (ImGui::GetTime() - asked > 5.0) ip = webide::lanAddress(), asked = ImGui::GetTime(); // (the network may change)
        const bool network = st.lan && !ip.empty();
        if (network) link("Network", "http://" + ip + tail);
        if (st.requireToken) {
            if (ImGui::SmallButton("New link")) st.server->newToken();
            ImGui::SetItemTooltip("A new token: pages opened with the old link stop working");
        }
        if (network) {
            ImGui::Spacing();
            qr("http://" + ip + tail, 4.0f);
            ImGui::SameLine();
            ImGui::TextDisabled("Point a phone's camera at it\n(same Wi-Fi network)");
        }

        ImGui::SeparatorText("Here now");
        const auto people = st.server->people();
        if (people.empty()) ImGui::TextDisabled("Nobody has it open");
        for (const auto& p : people) ImGui::BulletText("%s  %s  %s", p.name.c_str(), p.file.empty() ? "" : p.file.c_str(), p.address.c_str());

        ImGui::SeparatorText("Recent");
        const auto recent = st.server->recent();
        for (auto it = recent.rbegin(); it != recent.rend() && it - recent.rbegin() < 8; ++it) ImGui::TextUnformatted(it->c_str());
    }
    ImGui::End();
}

class WebIDEEditorModule final : public eng::plugins::Module {
public:
    void startup() override {
        editor::extensions::addPanel({"Web IDE", panel});
        editor::extensions::addTicker({"Web IDE", [](EditorContext&) {
                                           if (auto& s = state().server) s->pump([](const std::string& n) { eng::console().print("Web IDE: " + n); });
                                       }});
    }
    void shutdown() override {
        state().server.reset();
        editor::extensions::removeTicker("Web IDE");
        editor::extensions::removePanel("Web IDE");
    }
};

} // namespace

ENGINE_MODULE(WebIDEEditor, WebIDEEditorModule);
