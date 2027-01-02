#include "CommandPalette.hpp"

#include <algorithm>
#include <cctype>

#include <imgui.h>
#include <imgui_stdlib.h>

namespace editor {

namespace {

char lower(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }
bool wordStart(std::string_view s, size_t i) {
    if (i == 0) return true;
    const char p = s[i - 1], c = s[i];
    return p == ' ' || p == '/' || p == '_' || p == '-' || p == '.' || p == ':' || (std::islower(static_cast<unsigned char>(p)) && std::isupper(static_cast<unsigned char>(c)));
}

constexpr const char* kKindNames[] = {"Action", "Entity", "Asset", "Settings"};

} // namespace

int fuzzyScore(std::string_view text, std::string_view query) {
    if (query.empty()) return 0;
    int score = 0, run = 0;
    size_t q = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        while (q < query.size() && query[q] == ' ') ++q, run = 0; // spaces in the query separate words: no character to match
        if (q == query.size()) break;
        if (lower(text[i]) != lower(query[q])) {
            run = 0;
            continue;
        }
        score += 1 + (wordStart(text, i) ? 8 : 0) + run * 4 + (i == 0 ? 6 : 0);
        ++run;
        ++q;
    }
    while (q < query.size() && query[q] == ' ') ++q;
    if (q < query.size()) return -1;
    return std::max(score * 4 - static_cast<int>(text.size()), 1);
}

std::vector<const PaletteItem*> CommandPalette::filter(const std::vector<PaletteItem>& items, std::string_view query, size_t limit) {
    int only = -1; // a prefix narrows the kind
    if (!query.empty()) {
        const char p = query.front();
        only = p == '>' ? PaletteItem::Action : p == '@' ? PaletteItem::Entity : p == '/' ? PaletteItem::Asset : p == '#' ? PaletteItem::Setting : -1;
        if (only >= 0) query.remove_prefix(1);
    }
    while (!query.empty() && query.front() == ' ') query.remove_prefix(1);
    std::vector<std::pair<int, const PaletteItem*>> scored;
    for (const PaletteItem& it : items) {
        if (only >= 0 && it.kind != only) continue;
        const int s = fuzzyScore(it.label, query);
        if (s >= 0) scored.emplace_back(s + (it.enabled ? 0 : -1000), &it);
    }
    // Best first; ties keep the listing order (actions before entities before assets).
    std::ranges::stable_sort(scored, [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<const PaletteItem*> out;
    for (const auto& [s, it] : scored) {
        if (out.size() == limit) break;
        out.push_back(it);
    }
    return out;
}

void CommandPalette::draw(const std::function<void(std::vector<PaletteItem>&)>& collect) {
    if (opening_) {
        opening_ = false;
        open_ = true;
        query_.clear();
        cursor_ = 0;
        items_.clear();
        collect(items_);
        ImGui::OpenPopup("##palette");
    }
    if (!open_) return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float width = std::min(vp->WorkSize.x * 0.6f, ImGui::GetFontSize() * 44.0f);
    ImGui::SetNextWindowPos({vp->WorkPos.x + (vp->WorkSize.x - width) * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.12f});
    ImGui::SetNextWindowSize({width, 0});
    if (!ImGui::BeginPopup("##palette", ImGuiWindowFlags_NoMove)) {
        open_ = false;
        return;
    }
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-FLT_MIN);
    const char* hint = prefix_ == "/" ? "Open an asset in its editor: type to search" : "Search actions, entities, assets, settings   (> actions  @ entities  / assets  # settings)";
    if (ImGui::InputTextWithHint("##query", hint, &query_)) cursor_ = 0;
    ImGui::SetItemDefaultFocus();

    const auto shown = filter(items_, prefix_ + query_); // opened narrowed (Ctrl+P: assets), the narrowing isn't in the box
    const int count = static_cast<int>(shown.size());
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) cursor_ = count ? (cursor_ + 1) % count : 0;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) cursor_ = count ? (cursor_ + count - 1) % count : 0;
    cursor_ = std::clamp(cursor_, 0, std::max(count - 1, 0));
    const PaletteItem* run = nullptr;
    if ((ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) && count && shown[static_cast<size_t>(cursor_)]->enabled)
        run = shown[static_cast<size_t>(cursor_)];

    const float rows = std::min(static_cast<float>(std::max(count, 1)), 14.0f);
    if (ImGui::BeginChild("##results", {0, rows * ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().WindowPadding.y})) {
        for (int i = 0; i < count; ++i) {
            const PaletteItem& it = *shown[static_cast<size_t>(i)];
            ImGui::PushID(i);
            ImGui::BeginDisabled(!it.enabled);
            if (ImGui::Selectable("##row", i == cursor_, ImGuiSelectableFlags_AllowOverlap) && it.enabled) run = &it;
            if (i == cursor_ && (ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_UpArrow))) ImGui::SetScrollHereY();
            ImGui::SameLine(ImGui::GetStyle().ItemSpacing.x);
            ImGui::TextDisabled("%-8s", kKindNames[it.kind]);
            ImGui::SameLine();
            ImGui::TextUnformatted(it.label.c_str());
            if (!it.detail.empty()) {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", it.detail.c_str());
            }
            if (!it.shortcut.empty()) {
                ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(it.shortcut.c_str()).x);
                ImGui::TextDisabled("%s", it.shortcut.c_str());
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        if (!count) ImGui::TextDisabled("Nothing matches");
    }
    ImGui::EndChild();
    if (run || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (run) {
        open_ = false;
        const auto fn = run->run; // items_ may be rebuilt by what it does
        if (fn) fn();
    }
}

} // namespace editor
