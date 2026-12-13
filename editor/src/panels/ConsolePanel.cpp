#include "panels/Panels.hpp"

#include <imgui.h>

#include <engine/script/ScriptSystem.hpp>

namespace panels {

void console(EditorContext& ctx, bool* open) {
    if (!*open) return;
    static bool errorsOnly = false;
    static size_t lastCount = 0;

    const auto messages = ctx.scripts.messages();
    const uint32_t errors = ctx.scripts.errorCount();
    char title[64];
    std::snprintf(title, sizeof title, errors ? "Console (%u errors)###Console" : "Console###Console", errors);

    if (!ImGui::Begin(title, open)) return ImGui::End();
    if (ImGui::SmallButton("Clear")) ctx.scripts.clearMessages();
    ImGui::SameLine();
    ImGui::Checkbox("Errors only", &errorsOnly);
    ImGui::Separator();

    ImGui::BeginChild("##log", {0, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    for (const eng::ScriptMessage& m : messages) {
        using K = eng::ScriptMessage::Kind;
        if (errorsOnly && m.kind != K::Error) continue;
        const ImVec4 color = m.kind == K::Error     ? ImVec4{1.0f, 0.45f, 0.4f, 1}
                             : m.kind == K::Warning ? ImVec4{1.0f, 0.8f, 0.35f, 1}
                             : m.kind == K::Info    ? ImVec4{0.55f, 0.75f, 1.0f, 1}
                                                    : ImVec4{0.9f, 0.9f, 0.9f, 1};
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        if (m.file.empty()) ImGui::TextUnformatted(m.text.c_str());
        else if (m.line > 0) ImGui::Text("%s:%d  %s", m.file.c_str(), m.line, m.text.c_str());
        else ImGui::Text("%s  %s", m.file.c_str(), m.text.c_str());
        ImGui::PopStyleColor();
    }
    // Follow new output while the user is already at the bottom.
    if (messages.size() != lastCount && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f) ImGui::SetScrollHereY(1.0f);
    lastCount = messages.size();
    ImGui::EndChild();
    ImGui::End();
}

} // namespace panels
