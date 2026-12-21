#include "quickmenu/QuickMenuSettings.hpp"

#include <algorithm>
#include <cstdio>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/scene/Particles.hpp>
#include <engine/script/ScriptSystem.hpp>

#include "AssetPicker.hpp"
#include "quickmenu/RadialMenu.hpp"
#include "ui/NumberFields.hpp"

namespace quickmenu {

using namespace eng;

namespace {

constexpr const char* kIcons[] = {"cube", "wall",   "floor", "ramp", "stairs", "cylinder", "pillar", "sphere", "cone",
                                  "prefab", "sun", "sunset", "moon", "drop",   "rotate",   "grid",   "vfx",    "light", "action"};
constexpr const char* kKinds[] = {"shape", "prefab", "vfx", "light", "action"};
constexpr const char* kKindLabels[] = {"Shape", "Prefab", "VFX", "Light", "Action (Swag)"};

int indexOf(const auto& list, const std::string& value) {
    for (int i = 0; i < static_cast<int>(std::size(list)); ++i)
        if (value == list[i]) return i;
    return -1;
}

/// The icon picker: a button showing it, a popup of all of them.
bool iconPicker(std::string& icon) {
    bool changed = false;
    const float h = ImGui::GetFrameHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (ImGui::Button("##icon", {h, h})) ImGui::OpenPopup("icons");
    drawIcon(*ImGui::GetWindowDrawList(), icon, {at.x + h / 2.0f, at.y + h / 2.0f}, h * 0.6f, ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::SetItemTooltip("Icon: %s", icon.c_str());
    if (ImGui::BeginPopup("icons")) {
        int n = 0;
        for (const char* name : kIcons) {
            if (n++ % 6) ImGui::SameLine();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::PushID(name);
            if (ImGui::Selectable("##i", icon == name, 0, {h * 1.2f, h * 1.2f})) icon = name, changed = true, ImGui::CloseCurrentPopup();
            drawIcon(*ImGui::GetWindowDrawList(), name, {p.x + h * 0.6f, p.y + h * 0.6f}, h * 0.7f, ImGui::GetColorU32(ImGuiCol_Text));
            ImGui::SetItemTooltip("%s", name);
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    return changed;
}

/// One item's row: icon, label, kind, then its kind's picker (or the Swag); up/down/remove/test.
/// Returns true when an edit finished; sets `remove` / `move` (-1 up, +1 down).
bool itemEditor(QuickMenuItem& item, const SettingsContext& ctx, bool& remove, int& move) {
    bool done = false;
    if (iconPicker(item.icon)) done = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
    ImGui::InputTextWithHint("##label", "Label", &item.label);
    done |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SameLine();
    int kind = indexOf(kKinds, item.kind);
    if (kind < 0) kind = 4; // anything else: an action
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
    if (ImGui::Combo("##kind", &kind, kKindLabels, IM_ARRAYSIZE(kKindLabels))) {
        item.kind = kKinds[kind];
        if (item.kind == "shape" && !parsePlace(item.command)) item.command = R"(editor.place("builtin:cube"))", item.icon = "cube";
        if (item.kind == "prefab") item.icon = "prefab";
        if (item.kind == "vfx" && !parsePlaceVfx(item.command)) item.command = placeVfxCommand("Fire"), item.icon = "vfx";
        if (item.kind == "light" && !parsePlaceLight(item.command)) item.command = placeLightCommand("Warm"), item.icon = "light";
        done = true;
    }
    ImGui::SameLine();
    if (ImGui::ArrowButton("##up", ImGuiDir_Up)) move = -1;
    ImGui::SameLine();
    if (ImGui::ArrowButton("##down", ImGuiDir_Down)) move = 1;
    ImGui::SameLine();
    if (ImGui::SmallButton("Test")) ctx.test(item.command, item.label);
    ImGui::SetItemTooltip("Run it now (in the open level)");
    ImGui::SameLine();
    if (ImGui::SmallButton("Remove")) remove = true;

    ImGui::Indent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x);
    if (item.kind == "shape") {
        PlaceCommand p = parsePlace(item.command).value_or(PlaceCommand{"builtin:cube"});
        bool changed = false;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
        if (ImGui::BeginCombo("##shape", p.asset.substr(8).c_str())) {
            for (const std::string_view model : AssetManager::kBuiltinModels)
                if (ImGui::Selectable(std::string(model.substr(8)).c_str(), p.asset == model)) p.asset = model, changed = true;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
        changed |= ui::DragFloat3("Size (m)", &p.scale.x, 0.05f, 0.01f, 1000.0f, "%.2f");
        if (changed) item.command = placeCommand(p);
        done |= ImGui::IsItemDeactivatedAfterEdit() || (changed && !ImGui::IsItemActive());
    } else if (item.kind == "prefab") {
        PlaceCommand p = parsePlace(item.command).value_or(PlaceCommand{});
        static constexpr AssetKind kPrefabs[]{AssetKind::Prefab, AssetKind::Model3D};
        if (editor::assetField("Prefab", p.asset, {.kinds = kPrefabs, .engineContent = false}, ctx.assets)) {
            item.command = placeCommand(p);
            if (item.label.empty() || item.label == "New Item") item.label = std::filesystem::path(p.asset).stem().stem().string();
            done = true;
        }
    } else if (item.kind == "light") {
        const std::string preset = parsePlaceLight(item.command).value_or("Warm");
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
        if (ImGui::BeginCombo("##light", preset.c_str())) {
            for (const LightPreset& p : lightPresets())
                if (ImGui::Selectable(std::string(p.name).c_str(), preset == p.name)) {
                    if (item.label.empty() || item.label == "New Item" || lightPreset(item.label)) item.label = p.name;
                    item.command = placeLightCommand(p.name), done = true;
                }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("A point light preset (Torch has a flame too). Its color, intensity and range are on its Light component after");
    } else if (item.kind == "vfx") {
        std::string effect = parsePlaceVfx(item.command).value_or("");
        const auto presets = particles::presetNames();
        const bool builtIn = particles::preset(effect).has_value();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9);
        if (ImGui::BeginCombo("##effect", builtIn ? effect.c_str() : "Prefab...")) {
            for (const std::string_view name : presets)
                if (ImGui::Selectable(std::string(name).c_str(), effect == name)) {
                    if (item.label.empty() || item.label == "New Item" || particles::preset(item.label)) item.label = name;
                    item.command = placeVfxCommand(name), done = true;
                }
            if (ImGui::Selectable("Prefab...", !builtIn)) item.command = placeVfxCommand(""), done = true;
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("A built-in effect, or a prefab with ParticleEmitters (save one in assets/vfx and it shows up here by itself)");
        if (!builtIn) {
            ImGui::SameLine();
            static constexpr AssetKind kPrefabs[]{AssetKind::Prefab};
            if (editor::assetField("Prefab", effect, {.kinds = kPrefabs, .engineContent = false}, ctx.assets)) {
                item.command = placeVfxCommand(effect);
                if (item.label.empty() || item.label == "New Item") item.label = std::filesystem::path(effect).stem().stem().string();
                done = true;
            }
        }
    } else {
        ImGui::InputTextMultiline("##command", &item.command, {-1, ImGui::GetTextLineHeight() * 3.2f});
        done |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::TextDisabled("Swag with world, editor (place, selection, snap, grid...), math. e.g. world.timeOfDay = 18");
    }
    for (const ScriptMessage& m : ctx.check(item.command))
            ImGui::TextColored(m.kind == ScriptMessage::Kind::Error ? ImVec4{1.0f, 0.45f, 0.4f, 1.0f} : ImVec4{1.0f, 0.8f, 0.4f, 1.0f}, "%s", m.text.c_str());
    ImGui::Unindent(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x);
    return done;
}

} // namespace

bool drawSettings(QuickMenu& menu, const SettingsContext& ctx) {
    static int selected = 0;
    bool done = false;
    ImGui::TextWrapped("Hold Space over the viewport to open the quick menu; move toward a section, then an item, and let go. "
                       "A quick tap of Space does the last one again. Every item runs a little Swag in the editor.");
    ImGui::Spacing();

    // Sections, left.
    const float listW = ImGui::GetFontSize() * 11;
    ImGui::BeginChild("sections", {listW, 0}, ImGuiChildFlags_Borders);
    for (int i = 0; i < static_cast<int>(menu.sections.size()); ++i) {
        QuickMenuSection& s = menu.sections[static_cast<size_t>(i)];
        ImGui::PushID(i);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float h = ImGui::GetTextLineHeight();
        ImGui::GetWindowDrawList()->AddRectFilled({p.x, p.y + 2}, {p.x + 4, p.y + h - 1}, IM_COL32(s.color.r, s.color.g, s.color.b, 255));
        ImGui::SetCursorScreenPos({p.x + 10, p.y});
        const std::string label = s.name + (s.hidden ? "  (hidden)" : "") + "  " + std::to_string(s.items.size());
        if (ImGui::Selectable(label.c_str(), selected == i)) selected = i;
        ImGui::PopID();
    }
    ImGui::Separator();
    if (menu.sections.size() < QuickMenu::kMaxSections && ImGui::Button("Add Section", {-1, 0})) {
        menu.sections.push_back({"New Section", {150, 150, 160, 255}, false, "", {}});
        selected = static_cast<int>(menu.sections.size()) - 1;
        done = true;
    }
    if (ImGui::Button("Reset to Defaults", {-1, 0})) menu = QuickMenu::defaults(), selected = 0, done = true;
    ImGui::SetItemTooltip("The engine's sections: Shapes, Prefabs, World, Lights and VFX");
    ImGui::EndChild();
    ImGui::SameLine();

    // The selected section, right.
    ImGui::BeginChild("section", {0, 0});
    if (selected >= static_cast<int>(menu.sections.size())) selected = static_cast<int>(menu.sections.size()) - 1;
    if (selected < 0) {
        ImGui::TextDisabled("No sections: Add Section, or Reset to Defaults");
        ImGui::EndChild();
        return done;
    }
    QuickMenuSection& s = menu.sections[static_cast<size_t>(selected)];
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12);
    ImGui::InputText("Name", &s.name);
    done |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SameLine();
    float c[3] = {s.color.r / 255.0f, s.color.g / 255.0f, s.color.b / 255.0f};
    if (ImGui::ColorEdit3("##color", c, ImGuiColorEditFlags_NoInputs)) s.color = ColorFromNormalized({c[0], c[1], c[2], 1.0f});
    done |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SameLine();
    done |= ImGui::Checkbox("Hidden", &s.hidden);
    ImGui::SetItemTooltip("Kept here, left out of the wheel");
    ImGui::SameLine();
    if (ImGui::ArrowButton("##sup", ImGuiDir_Up) && selected > 0) std::swap(menu.sections[static_cast<size_t>(selected)], menu.sections[static_cast<size_t>(selected - 1)]), --selected, done = true;
    ImGui::SameLine();
    if (ImGui::ArrowButton("##sdown", ImGuiDir_Down) && selected + 1 < static_cast<int>(menu.sections.size()))
        std::swap(menu.sections[static_cast<size_t>(selected)], menu.sections[static_cast<size_t>(selected + 1)]), ++selected, done = true;
    ImGui::SameLine();
    if (ImGui::SmallButton("Delete Section")) {
        menu.sections.erase(menu.sections.begin() + selected);
        ImGui::EndChild();
        return true;
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12);
    ImGui::InputTextWithHint("Prefab Folder", "e.g. prefabs/blockout", &s.folder);
    done |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SetItemTooltip("Every prefab in this folder (under assets/) shows after the items: new ones appear by themselves");
    ImGui::SeparatorText("Items");

    int removeAt = -1, moveFrom = -1, moveBy = 0;
    for (int i = 0; i < static_cast<int>(s.items.size()); ++i) {
        ImGui::PushID(i);
        bool remove = false;
        int move = 0;
        done |= itemEditor(s.items[static_cast<size_t>(i)], ctx, remove, move);
        if (remove) removeAt = i;
        if (move) moveFrom = i, moveBy = move;
        ImGui::Separator();
        ImGui::PopID();
    }
    if (removeAt >= 0) s.items.erase(s.items.begin() + removeAt), done = true;
    if (moveFrom >= 0 && moveFrom + moveBy >= 0 && moveFrom + moveBy < static_cast<int>(s.items.size()))
        std::swap(s.items[static_cast<size_t>(moveFrom)], s.items[static_cast<size_t>(moveFrom + moveBy)]), done = true;
    if (s.items.size() < QuickMenu::kMaxItems) {
        if (ImGui::Button("Add Shape")) s.items.push_back({"Cube", "cube", "shape", R"(editor.place("builtin:cube"))"}), done = true;
        ImGui::SameLine();
        if (ImGui::Button("Add Prefab")) s.items.push_back({"New Item", "prefab", "prefab", ""}), done = true;
        ImGui::SameLine();
        if (ImGui::Button("Add Action")) s.items.push_back({"New Action", "action", "action", "print \"hello\""}), done = true;
        ImGui::SameLine();
        ImGui::BeginDisabled();
        ImGui::Button("Drop prefabs here");
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Drag prefabs from the Content Browser onto this: each becomes an item");
        // Prefabs dragged in from the Content Browser become items.
        static constexpr AssetKind kDroppable[]{AssetKind::Prefab};
        if (const std::string dropped = editor::acceptAssetDrop({.kinds = kDroppable}); !dropped.empty())
            s.items.push_back({std::filesystem::path(dropped).stem().stem().string(), "prefab", "prefab", placeCommand({dropped})}), done = true;
    } else {
        ImGui::TextDisabled("%zu items: the most a section shows", QuickMenu::kMaxItems);
    }
    ImGui::EndChild();
    return done;
}

} // namespace quickmenu
