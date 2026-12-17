#include "AssetPicker.hpp"
#include "AssetCatalog.hpp"

#include <algorithm>
#include <vector>

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <rlImGui.h>

#include <engine/assets/AssetManager.hpp>

namespace editor {

namespace {

bool gSessionEngine = false;
bool* gShowEngine = &gSessionEngine;

struct PickerState {
    std::string popup;   // which picker is open (one at a time)
    std::string search;
    int highlight = 0;
    bool scrollTo = false;
    std::vector<AssetEntry> catalog; // rescanned each time a picker opens: cheap next to reading a list, always current
};
PickerState gPicker;

/// One row: a thumbnail for images (else the kind's label), the name, and its folder dimmed.
bool row(const std::string& label, std::string_view folder, AssetKind kind, const std::string& key, eng::AssetManager& assets, bool highlighted,
         bool current) {
    const float h = ImGui::GetFrameHeight() * 1.4f;
    ImGui::PushID(key.c_str());
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::Selectable("##row", highlighted || current, ImGuiSelectableFlags_AllowOverlap, {0, h});
    const bool hovered = ImGui::IsItemHovered();
    ImGui::SetCursorScreenPos(start);
    if (kind == AssetKind::Picture) {
        if (const Texture2D* t = assets.get(assets.texture(key)); t && t->id) rlImGuiImageSize(t, static_cast<int>(h), static_cast<int>(h));
        else ImGui::Dummy({h, h});
    } else {
        ImGui::Dummy({h, h});
        const char* tag = key.starts_with("builtin:") ? "BUILT-IN" : labelOf(kind);
        ImGui::GetWindowDrawList()->AddText({start.x + 2, start.y + (h - ImGui::GetTextLineHeight()) * 0.5f}, ImGui::GetColorU32(ImGuiCol_TextDisabled), tag);
    }
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::TextUnformatted(label.c_str());
    if (!folder.empty()) ImGui::TextDisabled("%.*s", static_cast<int>(folder.size()), folder.data());
    ImGui::EndGroup();
    if (hovered && kind == AssetKind::Picture) {
        if (const Texture2D* t = assets.get(assets.texture(key)); t && t->id && ImGui::BeginTooltip()) {
            rlImGuiImageSize(t, 160, 160);
            ImGui::TextDisabled("%s  %dx%d", key.c_str(), t->width, t->height);
            ImGui::EndTooltip();
        }
    } else if (hovered) {
        ImGui::SetItemTooltip("%s", key.c_str());
    }
    ImGui::PopID();
    return clicked;
}

} // namespace

void bindEngineContentToggle(bool* showEngineContent) { gShowEngine = showEngineContent ? showEngineContent : &gSessionEngine; }

std::string acceptAssetDrop(const AssetQuery& q) {
    std::string result;
    if (!ImGui::BeginDragDropTarget()) return result;
    if (const ImGuiPayload* p = ImGui::GetDragDropPayload(); p && p->IsDataType(kAssetPayload)) {
        const std::string key = static_cast<const char*>(p->Data);
        const bool kindOk = std::ranges::find(q.kinds, kindOf(key, false)) != q.kinds.end();
        const bool placeOk = (q.under.empty() || key.starts_with(q.under)) && (q.engineContent || !key.starts_with("engine:"));
        if (kindOk && placeOk && ImGui::AcceptDragDropPayload(kAssetPayload)) result = key;
    }
    ImGui::EndDragDropTarget();
    return result;
}

bool assetPickerPopup(const char* popupId, std::string& key, const AssetQuery& q, eng::AssetManager& assets) {
    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 26, ImGui::GetFontSize() * 28}, ImGuiCond_Appearing);
    if (!ImGui::BeginPopup(popupId)) return false;
    PickerState& s = gPicker;
    const std::string id = std::to_string(ImGui::GetID(popupId));
    if (ImGui::IsWindowAppearing() || s.popup != id) {
        s.popup = id;
        s.search.clear();
        s.highlight = 0;
        s.scrollTo = true;
        s.catalog = scanAssets(assets.root(), eng::engineContentDir());
    }

    // Choices: none, extras (built-ins), then matching files.
    struct Choice {
        std::string key, label, folder;
        AssetKind kind;
    };
    std::vector<Choice> choices;
    if (q.none && searchMatches(q.none, s.search)) choices.push_back({"", q.none, "", AssetKind::Other});
    for (std::string_view extra : q.extras)
        if (searchMatches(extra, s.search)) choices.push_back({std::string(extra), std::string(extra), "", kindOf(extra, false)});
    const bool engine = q.engineContent && (*gShowEngine || q.engineAlways);
    for (const AssetEntry& e : s.catalog) {
        if (!fitsSlot(e, q.kinds, q.under, engine) || !searchMatches(e.key, s.search)) continue;
        const size_t slash = e.key.find_last_of('/');
        choices.push_back({e.key, e.name, slash == std::string::npos ? std::string() : e.key.substr(0, slash), e.kind});
    }

    // Search box (focused on open) and the engine content toggle.
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    const bool toggle = q.engineContent && !q.engineAlways;
    const float toggleWidth = toggle ? ImGui::CalcTextSize("Engine content").x + ImGui::GetFrameHeight() * 1.6f : 0.0f;
    ImGui::SetNextItemWidth(-toggleWidth);
    if (ImGui::InputTextWithHint("##search", "Search (several words narrow it down)", &s.search)) s.highlight = 0, s.scrollTo = true;
    if (toggle) {
        ImGui::SameLine();
        if (ImGui::Checkbox("Engine content", gShowEngine)) s.highlight = 0;
        ImGui::SetItemTooltip("Also list the engine's own content (engine:...): default textures, materials, shaders");
    }
    const int n = static_cast<int>(choices.size());
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) s.highlight = std::min(s.highlight + 1, n - 1), s.scrollTo = true;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) s.highlight = std::max(s.highlight - 1, 0), s.scrollTo = true;
    s.highlight = std::clamp(s.highlight, 0, std::max(n - 1, 0));
    const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
    ImGui::TextDisabled("%d match%s", n, n == 1 ? "" : "es");

    bool picked = false;
    std::string pick;
    if (ImGui::BeginChild("##choices", {0, 0}, ImGuiChildFlags_Borders)) {
        ImGuiListClipper clipper;
        clipper.Begin(n);
        if (s.scrollTo && n > 0) clipper.IncludeItemByIndex(s.highlight);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const Choice& c = choices[static_cast<size_t>(i)];
                if (row(c.label, c.folder, c.kind, c.key.empty() ? std::string("##none") : c.key, assets, i == s.highlight, c.key == key)) {
                    pick = c.key;
                    picked = true;
                }
                if (i == s.highlight && s.scrollTo) {
                    ImGui::SetScrollHereY(0.5f);
                    s.scrollTo = false;
                }
            }
        if (n == 0) ImGui::TextDisabled(s.search.empty() ? "Nothing of this kind yet" : "No matches");
    }
    ImGui::EndChild();
    if (enter && n > 0) pick = choices[static_cast<size_t>(s.highlight)].key, picked = true;

    bool changed = false;
    if (picked) {
        changed = pick != key;
        key = pick;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    return changed;
}

bool assetField(const char* label, std::string& key, const AssetQuery& q, eng::AssetManager& assets, std::string_view shown) {
    ImGui::PushID(label);
    const std::string text = !shown.empty() ? std::string(shown) : !key.empty() ? key : q.none ? std::string(q.none) : std::string("(none)");
    // The field: a button that looks like a combo, so it reads as "pick something".
    const float width = ImGui::CalcItemWidth();
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, {0.0f, 0.5f});
    ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgActive));
    if (ImGui::Button((text + "##field").c_str(), {width, 0})) ImGui::OpenPopup("##picker");
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar();
    bool changed = false;
    if (std::string dropped = acceptAssetDrop(q); !dropped.empty()) {
        changed = dropped != key;
        key = std::move(dropped);
    }
    ImGui::SetItemTooltip("%s\nClick to search, or drop one from the Content Browser", key.empty() ? text.c_str() : key.c_str());
    changed |= assetPickerPopup("##picker", key, q, assets);
    if (const std::string_view visible = std::string_view(label).substr(0, std::string_view(label).find("##")); !visible.empty()) {
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::TextUnformatted(visible.data(), visible.data() + visible.size());
    }
    ImGui::PopID();
    return changed;
}

} // namespace editor
