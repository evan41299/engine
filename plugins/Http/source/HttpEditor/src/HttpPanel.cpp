// The Http plugin's editor module: Window > Web Server (on / off, port, who can connect, the token,
// the link and its QR code, what's mounted with each mount's own settings, who's in, recent activity),
// and the server pumped every frame in the editor (not only while playing).
#include <algorithm>

#include <imgui.h>
#include <qrcodegen.hpp>
#include <raylib.h>

#include <engine/core/Console.hpp>
#include <engine/plugin/Plugins.hpp>

#include "EditorExtensions.hpp"
#include "panels/Panels.hpp"
#include "http/Server.hpp"

namespace {

using eng::http::server;
using eng::http::Server;

struct State {
    int port = 8079;
    bool lan = true;
    std::string error;
    std::string qrFor = "/"; // which mount's link the QR code opens
};

State& state() {
    static State s;
    return s;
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

void panel(EditorContext&, bool* open) {
    ImGui::SetNextWindowSize({480, 640}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Web Server", open)) return ImGui::End();
    State& st = state();
    auto& s = server();
    const bool on = s.running();

    bool want = on;
    if (ImGui::Checkbox("Server", &want)) {
        st.error.clear();
        if (!want) s.stop();
        else if (s.start(st.port, st.lan, &st.error)) eng::console().print("Web server: " + s.url());
    }
    ImGui::SetItemTooltip("A web server for the local network: plugins put pages on it (the Web Edit, phone controllers)");
    ImGui::SameLine();
    ImGui::TextColored(on ? ImVec4(0.4f, 0.9f, 0.5f, 1) : ImVec4(0.6f, 0.6f, 0.6f, 1), on ? "running" : "off");

    ImGui::BeginDisabled(on);
    ImGui::SetNextItemWidth(110);
    ImGui::InputInt("Port", &st.port, 0);
    st.port = std::clamp(st.port, 1024, 65535);
    ImGui::Checkbox("Other devices on the network can connect", &st.lan);
    ImGui::SetItemTooltip("Off: only this computer (localhost). On: anyone on your network with the link");
    ImGui::BeginDisabled(!Server::httpsAvailable());
    bool https = s.https();
    if (ImGui::Checkbox("HTTPS", &https)) s.setHttps(https);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(Server::httpsAvailable() ? "Encrypted, with a certificate made for this computer. Phones need it for their sensors (the VCam's gyroscope); "
                                                     "they warn once that it isn't private: open the details and continue"
                                                   : "This build has no HTTPS (ENGINE_HTTP_TLS off)");
    ImGui::EndDisabled();
    if (s.anyNeedsHttps() && !s.https() && Server::httpsAvailable()) {
        ImGui::TextColored({1, 0.75f, 0.3f, 1}, "A page here needs HTTPS (phone sensors)");
        ImGui::SameLine();
        if (ImGui::SmallButton(on ? "Restart with HTTPS" : "Turn on HTTPS")) {
            s.setHttps(true);
            if (on) {
                st.error.clear();
                if (s.start(st.port, st.lan, &st.error)) eng::console().print("Web server: " + s.url());
            }
        }
    }
    bool token = s.requireToken();
    if (ImGui::Checkbox("Require the link's token", &token)) s.setRequireToken(token);
    ImGui::SetItemTooltip("On: only people with the link (it carries a secret) get in. Off: anyone who can reach this port, by just the address");
    if (!token && st.lan) ImGui::TextColored({1, 0.75f, 0.3f, 1}, "Anyone on your network can use what's on it");
    if (!st.error.empty()) ImGui::TextColored({1, 0.45f, 0.4f, 1}, "%s", st.error.c_str());

    if (ImGui::CollapsingHeader("Limits")) {
        eng::http::Limits l = s.limits();
        bool changed = false;
        const auto row = [&](const char* label, int& v, int lo, int hi, const char* fmt, const char* tip) {
            ImGui::SetNextItemWidth(160);
            changed |= ImGui::SliderInt(label, &v, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetItemTooltip("%s", tip);
        };
        row("Threads", l.threads, 1, 32, "%d", "Always running. Each request, and each phone keeping its connection open, holds one: 2 is plenty for a couple of people");
        row("Up to", l.maxThreads, l.threads, 256, "%d threads", "Under load more start, and stop again after a while idle (a party game with many phones: raise this)");
        row("Keep connections", l.keepAliveSeconds, 0, 30, "%d s", "How long an idle connection stays open for its next request (0: a new one each time)");
        row("Largest request", l.maxBodyMB, 1, 1024, "%d MB", "Bigger requests (uploads) are refused");
        if (changed) s.setLimits(l);
        if (on) ImGui::TextDisabled("Takes effect when the server restarts");
    }

    const auto mounts = s.mounts();
    if (on) {
        ImGui::SeparatorText("Link");
        link("This PC", s.url("/", false));
        static std::string ip;
        static double asked = -10.0;
        if (ImGui::GetTime() - asked > 5.0) ip = eng::http::lanAddress(), asked = ImGui::GetTime(); // (the network may change)
        const bool network = s.lan() && !ip.empty();
        if (network) link("Network", s.url("/", true));
        if (token) {
            if (ImGui::SmallButton("New link")) s.newToken();
            ImGui::SetItemTooltip("A new token: pages opened with the old link stop working");
        }
        if (network) {
            if (std::ranges::none_of(mounts, [&](const auto& m) { return m.prefix == st.qrFor; })) st.qrFor = mounts.size() == 1 ? mounts[0].prefix : "/";
            ImGui::Spacing();
            qr(s.url(st.qrFor, true), 4.0f);
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::TextDisabled("Point a phone's camera at it\n(same Wi-Fi network). It opens:");
            if (ImGui::RadioButton("Home (everything on it)", st.qrFor == "/")) st.qrFor = "/";
            for (const auto& m : mounts)
                if (!m.title.empty() && ImGui::RadioButton(m.title.c_str(), st.qrFor == m.prefix)) st.qrFor = m.prefix;
            ImGui::EndGroup();
        }
    }

    ImGui::SeparatorText("On it");
    if (mounts.empty()) ImGui::TextDisabled("Nothing: turn on a plugin that uses it (Web Edit) in Window > Plugins");
    for (const auto& m : mounts) {
        if (m.title.empty()) continue; // a redirect or helper
        ImGui::PushID(m.prefix.c_str());
        if (ImGui::CollapsingHeader((m.title + "   " + m.prefix + "/").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::TextDisabled("%s", m.description.c_str());
            if (on) link("Link", s.url(m.prefix, s.lan()));
            if (m.panel) m.panel();
        }
        ImGui::PopID();
    }

    if (on) {
        ImGui::SeparatorText("Here now");
        const auto people = s.people();
        if (people.empty()) ImGui::TextDisabled("Nobody");
        for (const auto& p : people) ImGui::BulletText("%s  %s  %s", p.name.c_str(), p.where.c_str(), p.address.c_str());
        ImGui::SeparatorText("Recent");
        const auto recent = s.recent();
        for (auto it = recent.rbegin(); it != recent.rend() && it - recent.rbegin() < 8; ++it) ImGui::TextUnformatted(it->c_str());
    }
    ImGui::End();
}

class HttpEditorModule final : public eng::plugins::Module {
public:
    void startup() override {
        editor::extensions::addPanel({"Web Server", panel});
        editor::extensions::addTicker({"Http", [](EditorContext&) { server().pump([](const std::string& n) { eng::console().print("Web server: " + n); }); }});
    }
    void shutdown() override {
        editor::extensions::removeTicker("Http");
        editor::extensions::removePanel("Web Server");
    }
};

} // namespace

ENGINE_MODULE(HttpEditor, HttpEditorModule);
