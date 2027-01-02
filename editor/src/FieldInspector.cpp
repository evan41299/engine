#include "ui/NumberFields.hpp"
#include "FieldInspector.hpp"

#include <unordered_map>

#include <engine/anim/Animator.hpp>

#include <algorithm>
#include <cctype>
#include <optional>
#include <vector>
#include <string>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <engine/scene/Scene.hpp>

#include "AssetPicker.hpp"
#include "Assets.hpp"
#include "PropertyEdit.hpp"

namespace editor {

namespace {

using namespace eng;

/// "jumpHeight" / "jump_height" -> "Jump Height".
std::string label(const char* name) {
    std::string out;
    for (const char* p = name; *p; ++p) {
        const char c = *p == '_' ? ' ' : *p;
        if (p != name && std::isupper(static_cast<unsigned char>(c)) && out.back() != ' ') out += ' ';
        out += out.empty() || out.back() == ' ' ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
    }
    return out;
}

std::unordered_map<std::string, Choices>& choiceLists(); // "choices:<name>" fields (below)

struct Drawer final : Fields {
    const Scene& scene;
    entt::entity self;
    bool nested = false; // a list element's fields: no per-property menu (the list has one)
    bool changed = false;
    std::vector<std::pair<std::string, EntityRef>> refs; // this struct's entity fields so far ("call:target")
    Drawer(const Scene& s, entt::entity e, bool inList = false) : scene(s), self(e), nested(inList) {}

    bool wrap(const char* n, const std::function<bool()>& widget) { return nested ? widget() : property(n, widget); }

    void after(const FieldInfo& i) {
        if (i.tip) ImGui::SetItemTooltip("%s", i.tip);
    }
    float speed(const FieldInfo& i, float fallback) const { return i.speed > 0 ? i.speed : fallback; }

    void field(const char* n, bool& v, const FieldInfo& i) override {
        changed |= wrap(n, [&] { return ImGui::Checkbox(label(n).c_str(), &v); });
        after(i);
    }
    void field(const char* n, int32_t& v, const FieldInfo& i) override {
        changed |= wrap(n, [&] { return intField(n, v, i); });
        after(i);
    }
    bool intField(const char* n, int32_t& v, const FieldInfo& i) {
        bool edited = false;
        if (!i.names.empty()) {
            const char* shown = v >= 0 && static_cast<size_t>(v) < i.names.size() ? i.names[static_cast<size_t>(v)] : "?";
            if (ImGui::BeginCombo(label(n).c_str(), shown)) {
                for (size_t k = 0; k < i.names.size(); ++k)
                    if (ImGui::Selectable(i.names[k], static_cast<size_t>(v) == k)) v = static_cast<int32_t>(k), edited = true;
                ImGui::EndCombo();
            }
        } else if (i.max > i.min) {
            edited |= ui::SliderInt(label(n).c_str(), &v, static_cast<int>(i.min), static_cast<int>(i.max));
        } else {
            edited |= ui::DragInt(label(n).c_str(), &v, speed(i, 0.2f));
        }
        return edited;
    }
    void field(const char* n, float& v, const FieldInfo& i) override {
        changed |= wrap(n, [&] { return i.max > i.min ? ui::SliderFloat(label(n).c_str(), &v, i.min, i.max) : ui::DragFloat(label(n).c_str(), &v, speed(i, 0.05f)); });
        after(i);
    }
    void field(const char* n, std::string& v, const FieldInfo& i) override {
        const std::string_view hint = i.hint ? i.hint : "";
        if (hint.starts_with("call:") && callSuggestions()) { // a function of the entity in that ref field (none: this one)
            const auto it = std::ranges::find(refs, hint.substr(5), &std::pair<std::string, EntityRef>::first);
            const entt::entity target = it != refs.end() && it->second ? scene.find(it->second.id) : self;
            changed |= wrap(n, [&] {
                bool edited = false;
                if (ImGui::BeginCombo(label(n).c_str(), v.empty() ? "(just the event)" : v.c_str())) {
                    if (ImGui::Selectable("(just the event)", v.empty())) v.clear(), edited = true;
                    for (const std::string& name : target == entt::null ? std::vector<std::string>{} : callSuggestions()(scene, target))
                        if (ImGui::Selectable(name.c_str(), name == v)) v = name, edited = true;
                    ImGui::EndCombo();
                }
                return edited;
            });
        } else if (hint.starts_with("choices:") && choiceLists().contains(std::string(hint.substr(8)))) { // pick from a list
            const std::vector<std::string> options = choiceLists()[std::string(hint.substr(8))](scene, self);
            changed |= wrap(n, [&] {
                bool edited = false;
                if (ImGui::BeginCombo(label(n).c_str(), v.empty() ? "(none)" : v.c_str())) {
                    if (ImGui::Selectable("(none)", v.empty())) v.clear(), edited = true;
                    for (const std::string& o : options)
                        if (ImGui::Selectable(o.c_str(), o == v)) v = o, edited = true;
                    if (options.empty()) ImGui::TextDisabled("Nothing to pick yet");
                    ImGui::EndCombo();
                }
                return edited;
            });
        } else if (hint.starts_with("asset:")) { // a project file by its name's ending: the asset picker (browse to, drop)
            static constexpr AssetKind kOther[] = {AssetKind::Other};
            const std::string suffix(hint.substr(6));
            changed |= wrap(n, [&]() -> bool {
                // (the picker lists the project's files; the manager is only read)
                return assetField(label(n).c_str(), v, {.kinds = kOther, .engineContent = false, .none = "None", .suffix = suffix},
                                  const_cast<eng::AssetManager&>(scene.assets()));
            });
        } else {
            changed |= wrap(n, [&] { return ImGui::InputText(label(n).c_str(), &v); });
        }
        after(i);
    }
    void field(const char* n, Vector2& v, const FieldInfo& i) override {
        changed |= wrap(n, [&] { return ui::DragFloat2(label(n).c_str(), &v.x, speed(i, 0.05f), i.min, i.max); });
        after(i);
    }
    void field(const char* n, Vector3& v, const FieldInfo& i) override {
        changed |= wrap(n, [&] { return ui::DragFloat3(label(n).c_str(), &v.x, speed(i, 0.05f), i.min, i.max); });
        after(i);
    }
    void field(const char* n, Color& v, const FieldInfo& i) override {
        changed |= wrap(n, [&] {
            float c[4] = {v.r / 255.0f, v.g / 255.0f, v.b / 255.0f, v.a / 255.0f};
            if (!ImGui::ColorEdit4(label(n).c_str(), c, ImGuiColorEditFlags_NoOptions)) return false; // right-click: the property menu
            const auto byte = [](float f) { return static_cast<unsigned char>(std::clamp(f, 0.0f, 1.0f) * 255.0f + 0.5f); };
            v = {byte(c[0]), byte(c[1]), byte(c[2]), byte(c[3])};
            return true;
        });
        after(i);
    }
    /// A combo of the scene's entities by name, and a drop target for one dragged from the Hierarchy.
    void field(const char* n, EntityRef& v, const FieldInfo& i) override {
        changed |= wrap(n, [&] { return refField(n, v, i); });
        refs.emplace_back(n, v);
    }
    /// Each element in a collapsible row with a remove button; "+" adds one at the end.
    void list(const char* n, void* v, const ListAccess& a, const FieldInfo& info) override {
        changed |= wrap(n, [&] {
            bool edited = false;
            ImGui::PushID(n);
            ImGui::SeparatorText(label(n).c_str());
            if (info.tip) ImGui::SetItemTooltip("%s", info.tip);
            std::optional<size_t> remove;
            for (size_t k = 0; k < a.size(v); ++k) {
                ImGui::PushID(static_cast<int>(k));
                const bool open = ImGui::TreeNodeEx("##el", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap, "%zu", k + 1);
                ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
                if (ImGui::SmallButton("x")) remove = k;
                if (open) {
                    Drawer inner(scene, self, true);
                    a.fields(a.at(v, k), inner);
                    edited |= inner.changed;
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            if (remove) a.erase(v, *remove), edited = true;
            if (ImGui::SmallButton("+ Add")) a.resize(v, a.size(v) + 1), edited = true;
            ImGui::PopID();
            return edited;
        });
    }
    bool refField(const char* n, EntityRef& v, const FieldInfo& i) { return entityPicker(label(n).c_str(), v, scene, {}, i.tip); }
};

} // namespace

bool entityPicker(const char* label, EntityRef& v, const Scene& scene, const std::function<bool(entt::entity)>& allowed, const char* tooltip) {
    bool edited = false;
    const auto& reg = scene.registry();
    const entt::entity target = scene.find(v.id);
    const auto nameOf = [&](entt::entity e) {
        const auto* tag = reg.try_get<Tag>(e);
        return tag ? tag->name : std::string("?");
    };
    const std::string shown = !v ? std::string("None") : target == entt::null ? "Missing (" + v.id.str() + ")" : nameOf(target);
    if (ImGui::BeginCombo(label, shown.c_str())) {
        if (ImGui::Selectable("None", !v)) v = {}, edited = true;
        for (auto [e, id] : reg.view<const EntityId>().each()) {
            if (allowed && !allowed(e)) continue;
            ImGui::PushID(static_cast<int>(entt::to_integral(e)));
            if (ImGui::Selectable(nameOf(e).c_str(), id == v.id)) v.id = id, edited = true;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kEntityPayload); p && p->DataSize >= static_cast<int>(sizeof(entt::entity))) {
            const entt::entity dropped = *static_cast<const entt::entity*>(p->Data);
            if (const EntityId id = scene.idOf(dropped); id && (!allowed || allowed(dropped))) v.id = id, edited = true;
        }
        ImGui::EndDragDropTarget();
    }
    if (tooltip) ImGui::SetItemTooltip("%s", tooltip);
    else ImGui::SetItemTooltip("Pick an entity, or drag one here from the Hierarchy");
    return edited;
}

namespace {
std::unordered_map<std::string, Choices>& choiceLists() {
    static std::unordered_map<std::string, Choices> lists{
        {"clip", [](const Scene& scene, entt::entity e) { return e == entt::null ? std::vector<std::string>{} : anim::clips(const_cast<Scene&>(scene), e); }}};
    return lists;
}
} // namespace

void registerChoices(std::string name, Choices list) { choiceLists()[std::move(name)] = std::move(list); }

CallSuggestions& callSuggestions() {
    static CallSuggestions fn;
    return fn;
}

bool drawFields(const game::ComponentType& type, void* component, const Scene& scene, entt::entity self) {
    Drawer d(scene, self);
    ImGui::PushID(type.name.c_str());
    type.fields(component, d);
    ImGui::PopID();
    return d.changed;
}

} // namespace editor
