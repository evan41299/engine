#include "ui/NumberFields.hpp"
#include "ParamWidgets.hpp"

#include <algorithm>
#include <cmath>

#include <imgui.h>
#include <rlImGui.h>

#include <engine/assets/AssetManager.hpp>

#include "AssetPicker.hpp"
#include "Assets.hpp"

using eng::material::ParamDesc;
using eng::material::ParamType;
using eng::material::ParamValue;

int paramWidget(const ParamDesc& d, ParamValue& v, eng::AssetManager& assets) {
    const char* label = d.label.c_str();
    bool changed = false;
    switch (d.type) {
    case ParamType::Float:
        changed = d.hasRange() ? ui::SliderFloat(label, &v.v[0], d.min, d.max) : ui::DragFloat(label, &v.v[0], 0.01f);
        break;
    case ParamType::Int: {
        int i = static_cast<int>(std::lround(v.v[0]));
        if (!d.options.empty()) {
            const int n = static_cast<int>(d.options.size());
            if (ImGui::BeginCombo(label, i >= 0 && i < n ? d.options[static_cast<size_t>(i)].c_str() : "?")) {
                for (int o = 0; o < n; ++o)
                    if (ImGui::Selectable(d.options[static_cast<size_t>(o)].c_str(), o == i)) i = o, changed = true;
                ImGui::EndCombo();
            }
            v.v[0] = static_cast<float>(i);
            return changed ? 2 : 0;
        }
        changed = d.hasRange() ? ui::SliderInt(label, &i, static_cast<int>(d.min), static_cast<int>(d.max)) : ui::DragInt(label, &i);
        v.v[0] = static_cast<float>(i);
        break;
    }
    case ParamType::Bool: {
        bool b = v.v[0] != 0.0f;
        if (!ImGui::Checkbox(label, &b)) return 0;
        v.v[0] = b ? 1.0f : 0.0f;
        return 2;
    }
    case ParamType::Vec2:
        changed = d.hasRange() ? ui::SliderFloat2(label, v.v.data(), d.min, d.max) : ui::DragFloat2(label, v.v.data(), 0.01f);
        break;
    case ParamType::Vec3:
        changed = d.color ? ImGui::ColorEdit3(label, v.v.data(), ImGuiColorEditFlags_Float)
                          : (d.hasRange() ? ui::SliderFloat3(label, v.v.data(), d.min, d.max) : ui::DragFloat3(label, v.v.data(), 0.01f));
        break;
    case ParamType::Vec4:
        changed = d.color ? ImGui::ColorEdit4(label, v.v.data(), ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaBar)
                          : (d.hasRange() ? ui::SliderFloat4(label, v.v.data(), d.min, d.max) : ui::DragFloat4(label, v.v.data(), 0.01f));
        break;
    case ParamType::Texture: {
        // Thumbnail (or the default's name): click to search for an image, or drop one on it.
        static constexpr AssetKind kPictures[]{AssetKind::Picture};
        const std::string none = "Default (" + d.textureDefault + ")";
        const editor::AssetQuery query{.kinds = kPictures, .none = none.c_str()};
        const float thumb = ImGui::GetFrameHeight() * 2.0f;
        const eng::TextureHandle h = v.texture.empty() ? eng::TextureHandle{} : assets.texture(v.texture);
        ImGui::PushID(label);
        bool open = false;
        if (const Texture2D* t = assets.get(h); t && t->id) {
            open = rlImGuiImageButtonSize("##thumb", t, {thumb, thumb});
        } else {
            open = ImGui::Button(d.textureDefault.c_str(), {thumb, thumb});
        }
        if (open) ImGui::OpenPopup("##textures");
        int result = 0;
        if (std::string dropped = editor::acceptAssetDrop(query); !dropped.empty()) {
            v.texture = std::move(dropped);
            result = 2;
        }
        ImGui::SetItemTooltip("Click to search for an image, or drop one from the Content Browser");
        if (editor::assetPickerPopup("##textures", v.texture, query, assets)) result = 2;
        ImGui::PopID();
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextUnformatted(label);
        ImGui::TextDisabled("%s", v.texture.empty() ? ("(" + d.textureDefault + ")").c_str() : v.texture.c_str());
        ImGui::EndGroup();
        return result;
    }
    }
    if (!changed) return ImGui::IsItemDeactivatedAfterEdit() ? 2 : 0;
    return ImGui::IsItemDeactivatedAfterEdit() ? 2 : 1;
}


ParamEdit paramList(const std::vector<ParamDesc>& params, std::unordered_map<std::string, ParamValue>& overrides, eng::AssetManager& assets) {
    ParamEdit edit;
    std::string group = "\x01";
    bool groupOpen = true;
    for (const ParamDesc& d : params) {
        if (d.hidden) continue;
        if (d.group != group) {
            group = d.group;
            groupOpen = group.empty() || ImGui::CollapsingHeader(group.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
        }
        if (!groupOpen) continue;
        ImGui::PushID(d.name.c_str());
        const auto it = overrides.find(d.name);
        const bool overridden = it != overrides.end();
        ParamValue v = overridden ? it->second : d.value;
        if (overridden) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
        const int result = paramWidget(d, v, assets);
        if (overridden) ImGui::PopStyleColor();
        if (result) {
            // Keep the value's shape in step with the declared type (old files may disagree).
            const ParamValue shape = ParamValue::of(d.type);
            v.count = shape.count;
            v.isBool = shape.isBool;
            overrides[d.name] = v;
            edit.changed = true;
            edit.finished |= result == 2;
        }
        if (overridden) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset")) {
                overrides.erase(d.name);
                edit.changed = edit.finished = true;
            }
            ImGui::SetItemTooltip("Back to the default in the shader");
        }
        ImGui::PopID();
    }

    // Overrides the shader no longer has (renamed/removed uniforms).
    std::vector<std::string> unused;
    for (const auto& [name, value] : overrides)
        if (std::ranges::none_of(params, [&](const ParamDesc& d) { return d.name == name; })) unused.push_back(name);
    std::ranges::sort(unused);
    if (!unused.empty() && ImGui::CollapsingHeader("Unused overrides")) {
        for (const auto& name : unused) {
            ImGui::PushID(name.c_str());
            ImGui::BulletText("%s", name.c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton("Remove")) overrides.erase(name), edit.changed = edit.finished = true;
            ImGui::PopID();
        }
    }
    return edit;
}
