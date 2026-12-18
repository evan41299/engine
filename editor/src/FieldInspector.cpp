#include "ui/NumberFields.hpp"
#include "FieldInspector.hpp"

#include <algorithm>
#include <cctype>
#include <string>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <engine/scene/Scene.hpp>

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

struct Drawer final : Fields {
    const Scene& scene;
    bool changed = false;
    explicit Drawer(const Scene& s) : scene(s) {}

    void after(const FieldInfo& i) {
        if (i.tip) ImGui::SetItemTooltip("%s", i.tip);
    }
    float speed(const FieldInfo& i, float fallback) const { return i.speed > 0 ? i.speed : fallback; }

    void field(const char* n, bool& v, const FieldInfo& i) override {
        changed |= property(n, [&] { return ImGui::Checkbox(label(n).c_str(), &v); });
        after(i);
    }
    void field(const char* n, int32_t& v, const FieldInfo& i) override {
        changed |= property(n, [&] { return intField(n, v, i); });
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
        changed |= property(n, [&] { return i.max > i.min ? ui::SliderFloat(label(n).c_str(), &v, i.min, i.max) : ui::DragFloat(label(n).c_str(), &v, speed(i, 0.05f)); });
        after(i);
    }
    void field(const char* n, std::string& v, const FieldInfo& i) override {
        changed |= property(n, [&] { return ImGui::InputText(label(n).c_str(), &v); });
        after(i);
    }
    void field(const char* n, Vector2& v, const FieldInfo& i) override {
        changed |= property(n, [&] { return ui::DragFloat2(label(n).c_str(), &v.x, speed(i, 0.05f), i.min, i.max); });
        after(i);
    }
    void field(const char* n, Vector3& v, const FieldInfo& i) override {
        changed |= property(n, [&] { return ui::DragFloat3(label(n).c_str(), &v.x, speed(i, 0.05f), i.min, i.max); });
        after(i);
    }
    void field(const char* n, Color& v, const FieldInfo& i) override {
        changed |= property(n, [&] {
            float c[4] = {v.r / 255.0f, v.g / 255.0f, v.b / 255.0f, v.a / 255.0f};
            if (!ImGui::ColorEdit4(label(n).c_str(), c, ImGuiColorEditFlags_NoOptions)) return false; // right-click: the property menu
            const auto byte = [](float f) { return static_cast<unsigned char>(std::clamp(f, 0.0f, 1.0f) * 255.0f + 0.5f); };
            v = {byte(c[0]), byte(c[1]), byte(c[2]), byte(c[3])};
            return true;
        });
        after(i);
    }
    /// A combo of the scene's entities by name, and a drop target for one dragged from the Hierarchy.
    void field(const char* n, EntityRef& v, const FieldInfo& i) override { changed |= property(n, [&] { return refField(n, v, i); }); }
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

bool drawFields(const game::ComponentType& type, void* component, const Scene& scene) {
    Drawer d(scene);
    ImGui::PushID(type.name.c_str());
    type.fields(component, d);
    ImGui::PopID();
    return d.changed;
}

} // namespace editor
