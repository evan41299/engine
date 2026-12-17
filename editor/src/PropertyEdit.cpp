#include "PropertyEdit.hpp"

#include "PlayChanges.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>

namespace editor {

using json = nlohmann::json;

namespace {

ComponentEdit* current = nullptr;

json parseOr(const std::string& text, json fallback = json::object()) {
    json j = json::parse(text, nullptr, false);
    return j.is_discarded() ? fallback : j;
}

/// A key's value, or null when it's absent (absent = the codec's default).
const json* at(const json& j, const std::string& key) {
    const auto it = j.find(key);
    return it == j.end() ? nullptr : &*it;
}

bool same(const json* a, const json* b) { return (!a && !b) || (a && b && *a == *b); }

/// Same kind of value (both numbers, both 3-arrays...): what a paste must match.
bool compatible(const json& a, const json& b) {
    if (a.is_number() && b.is_number()) return true;
    if (a.type() != b.type()) return false;
    return !a.is_array() || a.size() == b.size();
}

} // namespace

void applyChange(const json& before, const json& after, json& target) {
    if (before.is_object() && after.is_object() && target.is_object()) {
        for (auto it = before.begin(); it != before.end(); ++it)
            if (!after.contains(it.key())) target.erase(it.key());
        for (auto it = after.begin(); it != after.end(); ++it) {
            const auto was = before.find(it.key());
            if (was != before.end() && *was == *it) continue;
            if (was != before.end() && target.contains(it.key())) applyChange(*was, *it, target[it.key()]);
            else target[it.key()] = *it;
        }
        return;
    }
    if (before.is_array() && after.is_array() && target.is_array() && before.size() == after.size() && target.size() == after.size()) {
        for (size_t i = 0; i < after.size(); ++i)
            if (before[i] != after[i]) applyChange(before[i], after[i], target[i]);
        return;
    }
    target = after;
}

ComponentEdit::ComponentEdit(eng::Scene& scene, std::string name, std::span<const entt::entity> entities)
    : scene_(scene), name_(std::move(name)), entities_(entities.begin(), entities.end()), outer_(current) {
    if (!entities_.empty()) before_ = parseOr(eng::scene_io::componentToJson(scene_, entities_.front(), name_));
    for (size_t i = 1; i < entities_.size(); ++i) others_.push_back(parseOr(eng::scene_io::componentToJson(scene_, entities_[i], name_)));
    defaults_ = parseOr(eng::scene_io::defaultComponentJson(scene_, name_));
    current = this;
}

ComponentEdit::~ComponentEdit() { current = outer_; }

bool ComponentEdit::finish(bool edited) {
    if (edited || applied_)
        for (const entt::entity e : entities_) noteEdit(e, name_); // during Play: Stop offers to keep it
    if (applied_) return true;
    if (!edited || entities_.size() < 2) return edited;
    const json after = parseOr(eng::scene_io::componentToJson(scene_, entities_.front(), name_));
    for (size_t i = 1; i < entities_.size(); ++i) {
        json target = others_[i - 1];
        applyChange(before_, after, target);
        eng::scene_io::componentFromJson(scene_, entities_[i], name_, target.dump());
    }
    return true;
}

bool ComponentEdit::mixed(const std::string& key) const {
    const json* mine = at(before_, key);
    for (const json& o : others_)
        if (!same(mine, at(o, key))) return true;
    return false;
}

bool ComponentEdit::differsFromDefault(const std::string& key) const {
    const json* mine = at(before_, key);
    const json* def = at(defaults_, key);
    if (!mine) return false;            // not written = the default
    if (!def) return !defaults_.empty(); // written only when not the default
    return *mine != *def;
}

void ComponentEdit::setOnAll(const std::string& key, const json* value) {
    for (const entt::entity e : entities_) {
        json j = parseOr(eng::scene_io::componentToJson(scene_, e, name_));
        if (value) j[key] = *value;
        else j.erase(key);
        eng::scene_io::componentFromJson(scene_, e, name_, j.dump());
    }
    applied_ = true;
}

void ComponentEdit::reset(const std::string& key) { setOnAll(key, at(defaults_, key)); }

void ComponentEdit::copy(const std::string& key) const {
    if (const json* v = at(before_, key)) ImGui::SetClipboardText(v->dump().c_str());
}

bool ComponentEdit::canPaste(const std::string& key) const {
    const char* text = ImGui::GetClipboardText();
    if (!text || !*text) return false;
    const json v = json::parse(text, nullptr, false);
    const json* mine = at(before_, key);
    const json* def = at(defaults_, key);
    const json* like = mine ? mine : def;
    return !v.is_discarded() && like && compatible(*like, v);
}

void ComponentEdit::paste(const std::string& key) {
    if (!canPaste(key)) return;
    const json v = json::parse(ImGui::GetClipboardText(), nullptr, false);
    setOnAll(key, &v);
}

bool property(const char* key, const std::function<bool()>& widget) {
    ComponentEdit* edit = current;
    if (!edit) return widget();
    const std::string k(key);
    ImGui::PushID(key);
    const bool mixed = edit->mixed(k);
    const float top = ImGui::GetCursorScreenPos().y;
    ImGui::BeginGroup();
    if (mixed) ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true); // drags and checkboxes show "--"
    bool changed = widget();
    if (mixed) ImGui::PopItemFlag();
    ImGui::EndGroup();
    const float bottom = ImGui::GetItemRectMax().y;

    // Changed from the default: a mark in the left margin; clicking it resets. Drawn and hit-tested by
    // hand, not an item, so SameLine() and tooltips after property() still go with the widget.
    if (edit->differsFromDefault(k)) {
        const float x = ImGui::GetWindowPos().x + 1.0f, w = std::max(ImGui::GetStyle().WindowPadding.x - 2.0f, 3.0f);
        const ImVec2 a{x, top}, b{x + w, bottom};
        const bool hot = ImGui::IsMouseHoveringRect(a, b) && ImGui::IsWindowHovered();
        ImGui::GetWindowDrawList()->AddRectFilled({x + w * 0.5f - 1.5f, top + 2.0f}, {x + w * 0.5f + 1.5f, bottom - 2.0f},
                                                  ImGui::GetColorU32(hot ? ImGuiCol_Text : ImGuiCol_CheckMark), 1.5f);
        if (hot) {
            ImGui::SetTooltip("Changed from the default: click to reset");
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) edit->reset(k), changed = true;
        }
    }

    // The property's menu, on a right-click anywhere on its row.
    const ImVec2 rowMin{ImGui::GetWindowPos().x, top}, rowMax{ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), bottom};
    if (ImGui::IsMouseHoveringRect(rowMin, rowMax) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
        ImGui::IsMouseReleased(ImGuiMouseButton_Right))
        ImGui::OpenPopup("##property");
    if (ImGui::BeginPopup("##property")) {
        if (ImGui::MenuItem("Reset to Default", nullptr, false, edit->differsFromDefault(k) || mixed)) edit->reset(k), changed = true;
        ImGui::Separator();
        if (ImGui::MenuItem("Copy")) edit->copy(k);
        if (ImGui::MenuItem("Paste", nullptr, false, edit->canPaste(k))) edit->paste(k), changed = true;
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

} // namespace editor
