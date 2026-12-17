#include "panels/Panels.hpp"
#include <engine/core/Platform.hpp>

#include <algorithm>
#include <cstdio>
#include <utility>

#include <imgui.h>
#include <raylib.h>

#include <engine/core/Log.hpp>
#include <engine/script/ScriptSystem.hpp>

namespace panels {

namespace {

constexpr ImVec4 kError{1.0f, 0.45f, 0.4f, 1}, kWarning{1.0f, 0.8f, 0.35f, 1}, kInfo{0.55f, 0.75f, 1.0f, 1},
    kPlain{0.9f, 0.9f, 0.9f, 1}, kDim{0.55f, 0.55f, 0.55f, 1};

/// Scrolling region that follows new lines while the user is already at the bottom.
template <class Draw>
void followingChild(const char* id, size_t count, size_t& lastCount, Draw&& draw) {
    ImGui::BeginChild(id, {0, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    draw();
    if (count != lastCount && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f) ImGui::SetScrollHereY(1.0f);
    lastCount = count;
    ImGui::EndChild();
}

void scriptsTab(EditorContext& ctx, bool jumpToError) {
    static bool errorsOnly = false;
    static size_t lastCount = 0;
    if (ImGui::SmallButton("Clear")) ctx.scripts.clearMessages();
    ImGui::SameLine();
    ImGui::Checkbox("Errors only", &errorsOnly);
    ImGui::Separator();

    const auto messages = ctx.scripts.messages();
    const eng::ScriptMessage* clicked = nullptr;
    followingChild("##scripts", messages.size(), lastCount, [&] {
        int index = 0;
        for (const eng::ScriptMessage& m : messages) {
            using K = eng::ScriptMessage::Kind;
            if (errorsOnly && m.kind != K::Error) continue;
            ImGui::PushStyleColor(ImGuiCol_Text, m.kind == K::Error     ? kError
                                                 : m.kind == K::Warning ? kWarning
                                                 : m.kind == K::Info    ? kInfo
                                                                        : kPlain);
            char label[1024];
            if (m.file.empty()) std::snprintf(label, sizeof label, "%s##%d", m.text.c_str(), index);
            else if (m.line > 0) std::snprintf(label, sizeof label, "%s:%d  %s##%d", m.file.c_str(), m.line, m.text.c_str(), index);
            else std::snprintf(label, sizeof label, "%s  %s##%d", m.file.c_str(), m.text.c_str(), index);
            // Lines that point into a script open it there.
            if (ImGui::Selectable(label, false, ImGuiSelectableFlags_AllowDoubleClick) && !m.file.empty()) clicked = &m;
            if (jumpToError && m.kind == K::Error) { // from the menu bar's error count: show the first one
                ImGui::SetScrollHereY(0.25f);
                jumpToError = false;
            }
            if (!m.file.empty()) ImGui::SetItemTooltip("Click to open %s at line %d", m.file.c_str(), m.line);
            ImGui::PopStyleColor();
            ++index;
        }
    });
    if (clicked) ctx.openCode(ctx.scripts.scriptRoot() / clicked->file.substr(clicked->file.starts_with('/') ? 1 : 0), clicked->line);
}

void logTab(EditorContext& ctx, bool jumpToError) {
    static bool warningsUp = false;
    static size_t lastCount = 0;
    static uint64_t seen = ~0ull;
    static std::vector<eng::log::Entry> cache;
    if (const uint64_t rev = eng::log::revision(); rev != seen) { // copy only when something changed
        cache = eng::log::recent();
        seen = rev;
    }

    if (ImGui::SmallButton("Open Log File")) OpenURL(("file://" + eng::log::file().string()).c_str());
    ImGui::SetItemTooltip("%s\n(the previous run, e.g. one that crashed, is next to it as .prev.log)",
                          eng::utf8(eng::log::file()).c_str());
    ImGui::SameLine();
    ImGui::Checkbox("Warnings and errors only", &warningsUp);
    ImGui::Separator();

    // The errors still in the (bounded) list that came before the first unseen one.
    const uint64_t total = eng::log::count(eng::log::Level::Error);
    const auto inList = static_cast<uint64_t>(std::ranges::count_if(cache, [](const auto& e) { return e.level == eng::log::Level::Error; }));
    const uint64_t unseen = total - std::min(ctx.console.logErrorsSeen, total);
    const uint64_t firstNew = inList - std::min(unseen, inList);
    uint64_t errorIndex = 0;
    followingChild("##log", cache.size(), lastCount, [&] {
        using L = eng::log::Level;
        for (const auto& e : cache) {
            if (warningsUp && e.level < L::Warning) continue;
            ImGui::PushStyleColor(ImGuiCol_Text, e.level == L::Error     ? kError
                                                 : e.level == L::Warning ? kWarning
                                                 : e.level == L::Debug   ? kDim
                                                                         : kPlain);
            ImGui::TextUnformatted(e.text.c_str());
            ImGui::PopStyleColor();
            if (jumpToError && e.level == L::Error && ++errorIndex > firstNew) { // the first error not seen yet
                ImGui::SetScrollHereY(0.25f);
                jumpToError = false;
            }
        }
    });
    ctx.console.logErrorsSeen = eng::log::count(eng::log::Level::Error); // on screen: they're seen now
}

} // namespace

void console(EditorContext& ctx, bool* open) {
    if (!*open) return;
    const uint32_t errors = ctx.scripts.errorCount();
    char title[64];
    if (errors) std::snprintf(title, sizeof title, "Console (%u error%s)###Console", errors, errors == 1 ? "" : "s");
    else std::snprintf(title, sizeof title, "Console###Console");

    if (!ImGui::Begin(title, open)) return ImGui::End();
    const auto show = std::exchange(ctx.console.show, EditorContext::ConsoleState::None);
    using Tab = EditorContext::ConsoleState;
    if (ImGui::BeginTabBar("##consoleTabs")) {
        if (ImGui::BeginTabItem("Scripts", nullptr, show == Tab::Scripts ? ImGuiTabItemFlags_SetSelected : 0)) {
            scriptsTab(ctx, show == Tab::Scripts);
            ImGui::EndTabItem();
        }
        const uint64_t newErrors = eng::log::count(eng::log::Level::Error) - std::min(ctx.console.logErrorsSeen, eng::log::count(eng::log::Level::Error));
        char logLabel[48];
        if (newErrors) std::snprintf(logLabel, sizeof logLabel, "Log (%llu new error%s)###Log", static_cast<unsigned long long>(newErrors), newErrors == 1 ? "" : "s");
        else std::snprintf(logLabel, sizeof logLabel, "Log###Log");
        if (ImGui::BeginTabItem(logLabel, nullptr, show == Tab::Log ? ImGuiTabItemFlags_SetSelected : 0)) {
            logTab(ctx, show == Tab::Log);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

void consoleAlerts(EditorContext& ctx, bool* consoleOpen) {
    const auto alert = [&](const char* id, ImVec4 color, const char* text, const char* tip, EditorContext::ConsoleState::Tab tab) {
        ImGui::PushID(id);
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::PushStyleColor(ImGuiCol_Button, {0, 0, 0, 0});
        if (ImGui::SmallButton(text)) {
            *consoleOpen = true;
            ctx.console.show = tab;
            ImGui::SetWindowFocus("###Console");
        }
        ImGui::PopStyleColor(2);
        ImGui::SetItemTooltip("%s", tip);
        ImGui::PopID();
    };
    char text[64];
    if (const uint32_t errors = ctx.scripts.errorCount()) {
        std::snprintf(text, sizeof text, "%u script error%s", errors, errors == 1 ? "" : "s");
        alert("scripts", kError, text, "Open the Console's Scripts tab at the first error (click an error there to open the script at its line)",
              EditorContext::ConsoleState::Scripts);
    }
    const uint64_t total = eng::log::count(eng::log::Level::Error);
    if (const uint64_t fresh = total - std::min(ctx.console.logErrorsSeen, total)) {
        std::snprintf(text, sizeof text, "%llu log error%s", static_cast<unsigned long long>(fresh), fresh == 1 ? "" : "s");
        alert("log", kWarning, text, "New errors in the engine log since you last looked: open the Console's Log tab at the first one",
              EditorContext::ConsoleState::Log);
    }
}

} // namespace panels
