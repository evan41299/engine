#include "panels/Panels.hpp"
#include <engine/core/Platform.hpp>

#include <cstdio>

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

void scriptsTab(EditorContext& ctx) {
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
            if (!m.file.empty()) ImGui::SetItemTooltip("Click to open %s at line %d", m.file.c_str(), m.line);
            ImGui::PopStyleColor();
            ++index;
        }
    });
    if (clicked) ctx.openCode(ctx.scripts.scriptRoot() / clicked->file.substr(clicked->file.starts_with('/') ? 1 : 0), clicked->line);
}

void logTab() {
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
        }
    });
}

} // namespace

void console(EditorContext& ctx, bool* open) {
    if (!*open) return;
    const uint32_t errors = ctx.scripts.errorCount();
    char title[64];
    std::snprintf(title, sizeof title, errors ? "Console (%u errors)###Console" : "Console###Console", errors);

    if (!ImGui::Begin(title, open)) return ImGui::End();
    if (ImGui::BeginTabBar("##consoleTabs")) {
        if (ImGui::BeginTabItem("Scripts")) {
            scriptsTab(ctx);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Log")) {
            logTab();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
}

} // namespace panels
