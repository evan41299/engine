#include "panels/Panels.hpp"

#include <array>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>

namespace panels {

namespace {

using namespace eng;

constexpr std::array kBodyTypes{"Static", "Kinematic", "Dynamic"};
constexpr std::array kShapes{"Box", "Sphere"};

template <class E, size_t N>
bool enumCombo(const char* label, E& value, const std::array<const char*, N>& names) {
    int i = static_cast<int>(value);
    const bool changed = ImGui::Combo(label, &i, names.data(), static_cast<int>(N));
    if (changed) value = static_cast<E>(i);
    return changed;
}

/// Collapsible section with a remove button. Returns true if the body was edited.
/// `edit` returns whether anything changed; removal is reported through `removed`.
template <class C, class Edit>
bool section(entt::registry& reg, entt::entity e, bool removable, Edit&& edit, bool& removed) {
    auto* c = reg.try_get<C>(e);
    if (!c) return false;
    ImGui::PushID(C::kName);
    const bool open = ImGui::CollapsingHeader(C::kName, ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);
    if (removable) {
        ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
        if (ImGui::SmallButton("x")) removed = true;
    }
    const bool changed = open && !removed && edit(*c);
    ImGui::PopID();
    if (removed) reg.remove<C>(e);
    return changed;
}

bool editTransform(TransformComponent& t) {
    bool changed = ImGui::DragFloat3("Position", &t.position.x, 0.05f);
    Vector3 euler = Vector3Scale(QuaternionToEuler(t.rotation), RAD2DEG);
    if (ImGui::DragFloat3("Rotation", &euler.x, 0.5f)) {
        t.rotation = QuaternionFromEuler(euler.x * DEG2RAD, euler.y * DEG2RAD, euler.z * DEG2RAD);
        changed = true;
    }
    changed |= ImGui::DragFloat3("Scale", &t.scale.x, 0.02f, 0.01f, 1000.0f);
    return changed;
}

bool editMesh(AssetManager& assets, MeshRenderer& mr) {
    bool changed = false;
    const std::string current{assets.key(mr.model)};
    if (ImGui::BeginCombo("Model", current.c_str())) {
        for (std::string_view key : AssetManager::kBuiltinModels)
            if (ImGui::Selectable(key.data(), key == current)) { mr.model = assets.model(key); changed = true; }
        for (const std::string& key : assets.modelKeys())
            if (!key.starts_with("builtin:") && ImGui::Selectable(key.c_str(), key == current)) {
                mr.model = assets.model(key);
                changed = true;
            }
        ImGui::EndCombo();
    }
    float c[4] = {mr.tint.r / 255.0f, mr.tint.g / 255.0f, mr.tint.b / 255.0f, mr.tint.a / 255.0f};
    if (ImGui::ColorEdit4("Tint", c)) {
        mr.tint = ColorFromNormalized({c[0], c[1], c[2], c[3]});
        changed = true;
    }
    return changed;
}

bool editBody(RigidBody& rb) {
    bool changed = enumCombo("Type", rb.type, kBodyTypes);
    changed |= ImGui::DragFloat("Density", &rb.density, 0.05f, 0.0f, 1000.0f);
    changed |= ImGui::SliderFloat("Friction", &rb.friction, 0.0f, 1.0f);
    changed |= ImGui::SliderFloat("Restitution", &rb.restitution, 0.0f, 1.0f);
    return changed;
}

bool editCollider(Collider& col) {
    bool changed = enumCombo("Shape", col.shape, kShapes);
    if (col.shape == ColliderShape::Box) changed |= ImGui::DragFloat3("Half Extents", &col.halfExtents.x, 0.01f, 0.01f, 1000.0f);
    else changed |= ImGui::DragFloat("Radius", &col.radius, 0.01f, 0.01f, 1000.0f);
    return changed;
}

template <class C>
void addItem(entt::registry& reg, entt::entity e, auto&& make) {
    if (!reg.all_of<C>(e) && ImGui::MenuItem(C::kName)) reg.emplace<C>(e, make());
}

} // namespace

void inspector(Scene& scene, entt::entity e) {
    if (!ImGui::Begin("Inspector")) return ImGui::End();
    auto& reg = scene.registry();
    if (!reg.valid(e)) {
        ImGui::TextDisabled("Select an entity");
        return ImGui::End();
    }

    if (auto* tag = reg.try_get<Tag>(e)) ImGui::InputText("Name", &tag->name);

    bool removed = false, physicsDirty = false;
    physicsDirty |= section<TransformComponent>(reg, e, false, editTransform, removed);
    section<MeshRenderer>(reg, e, true, [&](MeshRenderer& mr) { return editMesh(scene.assets(), mr); }, removed);
    physicsDirty |= section<RigidBody>(reg, e, true, editBody, removed);
    physicsDirty |= section<Collider>(reg, e, true, editCollider, removed);

    // Any physics-relevant edit while simulating rebuilds the body from current data.
    if ((physicsDirty || removed) && reg.all_of<PhysicsBody>(e)) scene.invalidateBody(e);

    ImGui::Separator();
    if (ImGui::Button("Add Component", {-1, 0})) ImGui::OpenPopup("add");
    if (ImGui::BeginPopup("add")) {
        addItem<MeshRenderer>(reg, e, [&] { return MeshRenderer{scene.assets().model("builtin:cube")}; });
        addItem<RigidBody>(reg, e, [] { return RigidBody{}; });
        addItem<Collider>(reg, e, [] { return Collider{}; });
        ImGui::EndPopup();
    }
    ImGui::End();
}

} // namespace panels
