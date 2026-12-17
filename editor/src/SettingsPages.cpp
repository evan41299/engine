#include "SettingsPages.hpp"

#include <algorithm>
#include <cstring>

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include "AssetCatalog.hpp"

namespace editor {

bool settingsPages(const char* id, std::span<const SettingsPage> pages, std::string& selected, std::string& search) {
    if (pages.empty()) return false;
    ImGui::PushID(id);
    const auto matches = [&](const SettingsPage& p) {
        return searchMatches(std::string(p.group) + ' ' + p.name + ' ' + p.keywords, search);
    };
    const auto byName = [&](std::string_view name) { return std::ranges::find_if(pages, [&](const SettingsPage& p) { return p.name == name; }); };
    auto current = byName(selected);
    if (current == pages.end() || !matches(*current)) {
        const auto first = std::ranges::find_if(pages, matches);
        current = first != pages.end() ? first : (current == pages.end() ? pages.begin() : current);
        if (first != pages.end()) selected = current->name;
    }

    bool done = false;
    constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_NoSavedSettings;
    if (ImGui::BeginTable("##layout", 2, kFlags, ImGui::GetContentRegionAvail())) {
        const float listWidth = std::min(ImGui::GetFontSize() * 11.0f, ImGui::GetContentRegionAvail().x * 0.4f); // narrow docks: the page keeps most
        ImGui::TableSetupColumn("##categories", ImGuiTableColumnFlags_WidthFixed, listWidth);
        ImGui::TableSetupColumn("##page", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextRow();

        ImGui::TableSetColumnIndex(0);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##search", "Search settings", &search);
        if (ImGui::BeginChild("##list")) {
            const char* group = nullptr;
            bool any = false;
            for (const SettingsPage& p : pages) {
                if (!matches(p)) continue;
                any = true;
                if (!group || std::strcmp(group, p.group) != 0) {
                    group = p.group;
                    if (ImGui::GetCursorPosY() > ImGui::GetStyle().WindowPadding.y) ImGui::Spacing();
                    ImGui::TextDisabled("%s", group);
                }
                ImGui::Indent(ImGui::GetStyle().IndentSpacing * 0.5f);
                if (ImGui::Selectable(p.name, &p == &*current)) selected = p.name, current = byName(selected);
                ImGui::Unindent(ImGui::GetStyle().IndentSpacing * 0.5f);
            }
            if (!any) ImGui::TextDisabled("Nothing matches");
        }
        ImGui::EndChild();

        ImGui::TableSetColumnIndex(1);
        if (ImGui::BeginChild("##content", {0, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_None)) {
            ImGui::PushID(current->name);
            ImGui::TextDisabled("%s", current->group);
            ImGui::SameLine(0, 0);
            ImGui::TextDisabled(" > ");
            ImGui::SameLine(0, 0);
            ImGui::TextUnformatted(current->name);
            ImGui::Separator();
            ImGui::Spacing();
            done = current->draw();
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::EndTable();
    }
    ImGui::PopID();
    return done;
}

} // namespace editor
