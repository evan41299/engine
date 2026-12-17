#include "ui/NumberFields.hpp"
#include "FieldInspector.hpp"

#include <algorithm>
#include <cctype>
#include <string>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <engine/scene/Scene.hpp>

#include "Assets.hpp"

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
        changed |= ImGui::Checkbox(label(n).c_str(), &v);
        after(i);
    }
    void field(const char* n, int32_t& v, const FieldInfo& i) override {
        if (!i.names.empty()) {
            const char* shown = v >= 0 && static_cast<size_t>(v) < i.names.size() ? i.names[static_cast<size_t>(v)] : "?";
            if (ImGui::BeginCombo(label(n).c_str(), shown)) {
                for (size_t k = 0; k < i.names.size(); ++k)
                    if (ImGui::Selectable(i.names[k], static_cast<size_t>(v) == k)) v = static_cast<int32_t>(k), changed = true;
                ImGui::EndCombo();
            }
        } else if (i.max > i.min) {
            changed |= ui::SliderInt(label(n).c_str(), &v, static_cast<int>(i.min), static_cast<int>(i.max));
        } else {
            changed |= ui::DragInt(label(n).c_str(), &v, speed(i, 0.2f));
        }
        after(i);
    }
    void field(const char* n, float& v, const FieldInfo& i) override {
        changed |= i.max > i.min ? ui::SliderFloat(label(n).c_str(), &v, i.min, i.max) : ui::DragFloat(label(n).c_str(), &v, speed(i, 0.05f));
        after(i);
    }
    void field(const char* n, std::string& v, const FieldInfo& i) override {
        changed |= ImGui::InputText(label(n).c_str(), &v);
        after(i);
    }
    void field(const char* n, Vector2& v, const FieldInfo& i) override {
        changed |= ui::DragFloat2(label(n).c_str(), &v.x, speed(i, 0.05f), i.min, i.max);
        after(i);
    }
    void field(const char* n, Vector3& v, const FieldInfo& i) override {
        changed |= ui::DragFloat3(label(n).c_str(), &v.x, speed(i, 0.05f), i.min, i.max);
        after(i);
    }
    void field(const char* n, Color& v, const FieldInfo& i) override {
        float c[4] = {v.r / 255.0f, v.g / 255.0f, v.b / 255.0f, v.a / 255.0f};
        if (ImGui::ColorEdit4(label(n).c_str(), c)) {
            const auto byte = [](float f) { return static_cast<unsigned char>(std::clamp(f, 0.0f, 1.0f) * 255.0f + 0.5f); };
            v = {byte(c[0]), byte(c[1]), byte(c[2]), byte(c[3])};
            changed = true;
        }
        after(i);
    }
    /// A combo of the scene's entities by name, and a drop target for one dragged from the Hierarchy.
    void field(const char* n, EntityRef& v, const FieldInfo& i) override {
        const auto& reg = scene.registry();
        const entt::entity target = scene.find(v.id);
        const auto nameOf = [&](entt::entity e) {
            const auto* tag = reg.try_get<Tag>(e);
            return tag ? tag->name : std::string("?");
        };
        const std::string shown = !v ? std::string("None") : target == entt::null ? "Missing (" + v.id.str() + ")" : nameOf(target);
        if (ImGui::BeginCombo(label(n).c_str(), shown.c_str())) {
            if (ImGui::Selectable("None", !v)) v = {}, changed = true;
            for (auto [e, id] : reg.view<const EntityId>().each()) {
                ImGui::PushID(static_cast<int>(entt::to_integral(e)));
                if (ImGui::Selectable(nameOf(e).c_str(), id == v.id)) v.id = id, changed = true;
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kEntityPayload); p && p->DataSize == sizeof(entt::entity)) {
                const entt::entity dropped = *static_cast<const entt::entity*>(p->Data);
                if (const EntityId id = scene.idOf(dropped)) v.id = id, changed = true;
            }
            ImGui::EndDragDropTarget();
        }
        if (i.tip) ImGui::SetItemTooltip("%s", i.tip);
        else ImGui::SetItemTooltip("Pick an entity, or drag one here from the Hierarchy");
    }
};

} // namespace

bool drawFields(const game::ComponentType& type, void* component, const Scene& scene) {
    Drawer d(scene);
    ImGui::PushID(type.name.c_str());
    type.fields(component, d);
    ImGui::PopID();
    return d.changed;
}

} // namespace editor
