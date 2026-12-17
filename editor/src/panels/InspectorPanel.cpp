#include "engine/render/Lods.hpp"
#include "panels/Panels.hpp"
#include "../FieldInspector.hpp"
#include "../NameCheck.hpp"
#include <engine/core/Platform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <utility>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <engine/render/MaterialParams.hpp>
#include <engine/script/ScriptValue.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/script/ScriptSystem.hpp>

#include "AssetPicker.hpp"
#include "Assets.hpp"

namespace panels {

namespace {

using namespace eng;

constexpr std::array kBodyTypes{"Static", "Kinematic", "Dynamic"};
constexpr std::array kShapes{"Box", "Sphere", "Capsule"};

template <class E, size_t N>
bool enumCombo(const char* label, E& value, const std::array<const char*, N>& names) {
    int i = static_cast<int>(value);
    const bool changed = ImGui::Combo(label, &i, names.data(), static_cast<int>(N));
    if (changed) value = static_cast<E>(i);
    return changed;
}

/// Collapsible section with a remove button. Returns true if the body was edited.
/// `edit` returns whether anything changed; removing this component also sets `removed`.
template <class C, class Edit>
bool section(entt::registry& reg, entt::entity e, bool removable, Edit&& edit, bool& removed) {
    auto* c = reg.try_get<C>(e);
    if (!c) return false;
    ImGui::PushID(C::kName);
    const bool open = ImGui::CollapsingHeader(C::kName, ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);
    bool removeThis = false;
    if (removable) {
        ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
        removeThis = ImGui::SmallButton("x");
    }
    const bool changed = open && !removeThis && edit(*c);
    ImGui::PopID();
    if (removeThis) {
        reg.remove<C>(e);
        removed = true;
    }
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

using eng::material::prettyName; // "jumpHeight" -> "Jump Height"

/// Material slot: name, drop target, Edit (Material panel) and Clear.
bool editMaterial(EditorContext& ctx, AssetManager& assets, MeshRenderer& mr) {
    bool changed = false;
    static constexpr AssetKind kMaterials[]{AssetKind::MaterialInstance, AssetKind::MasterMaterial};
    const float buttons = ImGui::CalcTextSize("EditX").x + ImGui::GetStyle().FramePadding.x * 4 + ImGui::GetStyle().ItemSpacing.x * 2;
    ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - buttons);
    changed |= editor::assetField("##material", mr.material, {.kinds = kMaterials, .none = "MasterLit (defaults)"}, assets);
    ImGui::SameLine();
    if (ImGui::SmallButton("Edit")) ctx.editMaterial(mr.material.empty() ? std::string(material::kDefaultMaterial) : mr.material);
    ImGui::SameLine();
    ImGui::BeginDisabled(mr.material.empty());
    if (ImGui::SmallButton("X")) {
        mr.material.clear();
        changed = true;
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Back to MasterLit defaults");
    ImGui::SameLine();
    ImGui::TextUnformatted("Material");
    return changed;
}

bool editMesh(EditorContext& ctx, AssetManager& assets, MeshRenderer& mr) {
    bool changed = false;
    static constexpr AssetKind kModels[]{AssetKind::Model3D};
    std::string current{assets.key(mr.model)};
    if (editor::assetField("Model", current, {.kinds = kModels, .extras = AssetManager::kBuiltinModels}, assets)) {
        mr.model = assets.model(current.empty() ? std::string_view("builtin:cube") : std::string_view(current));
        changed = true;
    }
    if (const LodChain& lods = assets.lods(mr.model); lods.count() > 0) { // built on first look (then cached)
        std::string line = lods.count() > 1 ? "LODs:" : "No LODs:";
        for (const int t : lods.triangles) line += ' ' + std::to_string(t) + (&t == &lods.triangles.back() ? " triangles" : " /");
        ImGui::TextDisabled("%s", line.c_str());
        ImGui::SetItemTooltip("Simplified levels, made automatically (Project Settings > Rendering > Meshes).\n"
                              "Per model: <model>.lod.json beside it ({\"enabled\": false}, \"levels\", \"reduction\", \"error\", \"minTriangles\").\n"
                              "Small meshes (under minTriangles) and skinned ones get none.");
    }
    float c[4] = {mr.tint.r / 255.0f, mr.tint.g / 255.0f, mr.tint.b / 255.0f, mr.tint.a / 255.0f};
    if (ImGui::ColorEdit4("Tint", c)) {
        mr.tint = ColorFromNormalized({c[0], c[1], c[2], c[3]});
        changed = true;
    }
    changed |= editMaterial(ctx, assets, mr);
    changed |= ImGui::Checkbox("Static", &mr.isStatic);
    ImGui::SetItemTooltip("It never moves at runtime: walls, floors, props that stay put.\n"
                          "Static meshes are what global illumination bounces light off.");
    changed |= ImGui::Checkbox("Cast Shadow", &mr.castShadow);
    ImGui::SetItemTooltip("In the shadow maps (cascades and far shadows) and, in Blob Shadows mode, as a blob.\n"
                          "Off for things that shouldn't: floors, decals, glow cards, distant backdrops");
    int vis = static_cast<int>(mr.visibleTo);
    if (ImGui::Combo("Visible To", &vis, "Everyone\0Owner only\0Others only\0")) mr.visibleTo = static_cast<Visibility>(vis), changed = true;
    ImGui::SetItemTooltip("Split screen: which players' views draw it, by its Owner (inherited).\n"
                          "Owner only: a marker for one player. Others only: your own first-person body. Shadows stay");
    return changed;
}

bool editBody(RigidBody& rb) {
    bool changed = enumCombo("Type", rb.type, kBodyTypes);
    changed |= ImGui::DragFloat("Density", &rb.density, 0.05f, 0.0f, 1000.0f);
    changed |= ImGui::SliderFloat("Friction", &rb.friction, 0.0f, 1.0f);
    changed |= ImGui::SliderFloat("Restitution", &rb.restitution, 0.0f, 1.0f);
    changed |= ImGui::Checkbox("Lock Rotation", &rb.lockRotation);
    ImGui::SetItemTooltip("Collisions never tip it over: for players and characters");
    return changed;
}

bool editCollider(Collider& col) {
    bool changed = enumCombo("Shape", col.shape, kShapes);
    if (col.shape == ColliderShape::Box) {
        changed |= ImGui::DragFloat3("Half Extents", &col.halfExtents.x, 0.01f, 0.01f, 1000.0f);
    } else {
        changed |= ImGui::DragFloat("Radius", &col.radius, 0.01f, 0.01f, 1000.0f);
        if (col.shape == ColliderShape::Capsule) {
            changed |= ImGui::DragFloat("Half Height", &col.halfExtents.y, 0.01f, 0.01f, 1000.0f);
            ImGui::SetItemTooltip("Center to the top of the cap (a 1.8 m character: 0.9). Best shape for characters.");
        }
    }
    changed |= ImGui::Checkbox("Trigger", &col.trigger);
    if (col.trigger) ImGui::TextDisabled("Overlaps fire `when me.enter` / `when me.exit`");
    return changed;
}

std::string newScriptName;          // the New script popup
std::filesystem::path editRequest; // set by the Edit and New buttons, handled after the section (needs the context)

/// One widget for a script arg value; true when it changed.
bool argWidget(const char* label, const ScriptArgInfo& a, ScriptValue& v) {
    if (auto* b = std::get_if<bool>(&v)) return ImGui::Checkbox(label, b);
    if (auto* i = std::get_if<int64_t>(&v)) {
        int x = static_cast<int>(*i);
        const bool ch = a.hasRange() ? ImGui::SliderInt(label, &x, static_cast<int>(a.min), static_cast<int>(a.max)) : ImGui::DragInt(label, &x);
        *i = x;
        return ch;
    }
    if (auto* d = std::get_if<double>(&v)) {
        float x = static_cast<float>(*d);
        const bool ch = a.hasRange() ? ImGui::SliderFloat(label, &x, a.min, a.max) : ImGui::DragFloat(label, &x, 0.05f);
        *d = x;
        return ch;
    }
    if (auto* str = std::get_if<std::string>(&v)) return ImGui::InputText(label, str);
    if (auto* c = std::get_if<Color>(&v)) {
        float f[4] = {c->r / 255.0f, c->g / 255.0f, c->b / 255.0f, c->a / 255.0f};
        if (!ImGui::ColorEdit4(label, f)) return false;
        *c = ColorFromNormalized({f[0], f[1], f[2], f[3]});
        return true;
    }
    return false;
}

/// The script's `arg`s as editable values. Only changed ones are stored (Script::args), so a new
/// default in the script reaches every entity that didn't override it. Applies live in Play.
bool editArgs(ScriptSystem& scripts, entt::entity e, Script& s) {
    const auto& args = scripts.args(s.path);
    if (args.empty()) return false;
    ImGui::SeparatorText("Args");
    bool changed = false;
    for (const ScriptArgInfo& a : args) {
        ImGui::PushID(a.name.c_str());
        const auto it = s.args.find(a.name);
        const bool overridden = it != s.args.end();
        ScriptValue v = overridden ? it->second : a.value;
        if (v.index() != a.value.index()) { // type changed in the script: convert numbers, else default
            if (const auto* d = std::get_if<double>(&v); d && std::holds_alternative<int64_t>(a.value)) v = static_cast<int64_t>(std::llround(*d));
            else if (const auto* i = std::get_if<int64_t>(&v); i && std::holds_alternative<double>(a.value)) v = static_cast<double>(*i);
            else v = a.value;
        }
        const std::string label = a.label.empty() ? prettyName(a.name) : a.label;
        if (overridden) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
        if (argWidget(label.c_str(), a, v)) {
            s.args[a.name] = v;
            changed = true;
        }
        if (overridden) ImGui::PopStyleColor();
        if (!a.tooltip.empty()) ImGui::SetItemTooltip("%s", a.tooltip.c_str());
        if (overridden) {
            ImGui::SameLine();
            if (ImGui::SmallButton("Reset")) {
                s.args.erase(a.name);
                changed = true;
            }
            ImGui::SetItemTooltip("Back to the script's default");
        }
        ImGui::PopID();
    }
    if (changed) scripts.applyArgs(e); // live while playing; otherwise used at the next Play
    return changed;
}

bool editScript(ScriptSystem& scripts, AssetManager& assets, entt::entity e, Script& s) {
    bool changed = false;
    // Script paths are relative to assets/scripts; asset keys are relative to assets/.
    static constexpr AssetKind kScripts[]{AssetKind::Script};
    constexpr std::string_view kDir = "scripts/";
    std::string key = s.path.empty() ? std::string() : std::string(kDir) + s.path;
    const float newWidth = ImGui::CalcTextSize("New").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - newWidth);
    if (editor::assetField("##file", key, {.kinds = kScripts, .engineContent = false, .none = "(none)", .under = kDir}, assets, s.path)) {
        s.path = key.empty() ? std::string() : key.substr(kDir.size());
        changed = true;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("New")) {
        ImGui::OpenPopup("New script");
        newScriptName = "NewScript";
    }
    ImGui::SetItemTooltip("Make a new script in assets/scripts, use it here and open it in the code editor");
    if (ImGui::BeginPopup("New script")) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        bool create = ImGui::InputText("Name", &newScriptName, ImGuiInputTextFlags_EnterReturnsTrue);
        const bool nameOk = editor::portableName(newScriptName);
        ImGui::BeginDisabled(!nameOk);
        create |= ImGui::Button("Create");
        ImGui::EndDisabled();
        create &= nameOk;
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        if (create) {
            if (const auto path = templates::newScript(scripts.scriptRoot(), newScriptName); !path.empty()) {
                s.path = eng::utf8Generic(std::filesystem::relative(path, scripts.scriptRoot()));
                editRequest = path;
                changed = true;
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!s.path.empty()) {
        ImGui::SameLine();
        if (ImGui::SmallButton("Edit")) editRequest = scripts.scriptRoot() / s.path;
    }
    changed |= editArgs(scripts, e, s);
    if (const std::string name = scripts.deviceName(e); !name.empty())
        ImGui::TextDisabled("Other scripts call this entity: %s", name.c_str());
    ImGui::TextDisabled("Files live in %s", eng::utf8(scripts.scriptRoot()).c_str());
    return changed;
}

bool editArm(CameraArm& a) {
    bool changed = ImGui::DragFloat3("Pivot Offset", &a.offset.x, 0.02f);
    ImGui::SetItemTooltip("Point on the parent the arm hangs from (head height), relative to the parent");
    changed |= ImGui::SliderFloat("Length", &a.length, 0.0f, 30.0f, "%.2f m");
    changed |= ImGui::SliderFloat("Yaw", &a.yaw, -180.0f, 180.0f, "%.0f deg");
    changed |= ImGui::SliderFloat("Pitch", &a.pitch, -89.0f, 89.0f, "%.0f deg");
    changed |= ImGui::Checkbox("Turn With Parent", &a.followParentYaw);
    ImGui::SetItemTooltip("Off: the character can turn without swinging the camera (third person)");
    changed |= ImGui::SliderFloat("Lag", &a.lag, 0.0f, 40.0f, a.lag == 0.0f ? "rigid" : "%.1f");
    ImGui::SetItemTooltip("How quickly the camera catches up: lower = floatier");
    changed |= ImGui::Checkbox("Collide", &a.collide);
    ImGui::SameLine();
    changed |= ImGui::SliderFloat("##probe", &a.probeRadius, 0.05f, 1.0f, "probe %.2f m");
    ImGui::TextDisabled("Moves the camera during Play; the orange line shows where.");
    return changed;
}

bool editOwner(Owner& o) {
    int player = o.player + 1;
    const bool changed = ImGui::SliderInt("Player", &player, 1, kMaxPlayers);
    ImGui::SetItemTooltip("Who controls this and everything attached under it: its scripts read this player's input,\n"
                          "its HUD goes in their view and its camera is their view. Without one: shared by everyone");
    o.player = static_cast<PlayerId>(player - 1);
    return changed;
}

bool editPlayerStart(PlayerStart& s) {
    int player = s.player == kAnyPlayer ? 0 : s.player + 1;
    const bool changed = ImGui::SliderInt("For Player", &player, 0, kMaxPlayers, player == 0 ? "anyone" : "%d");
    ImGui::SetItemTooltip("Where a joining player's character appears (World Settings > Player Prefab). Facing: this entity's -Z");
    s.player = player == 0 ? kAnyPlayer : static_cast<PlayerId>(player - 1);
    return changed;
}

bool editReflection(PlanarReflection& r) {
    bool changed = ImGui::SliderFloat("Strength", &r.strength, 0.0f, 1.0f, "%.2f");
    ImGui::SetItemTooltip("How much of the plain sky reflection the mirrored scene replaces");
    changed |= ImGui::SliderFloat("Distortion", &r.distortion, 0.0f, 0.2f, "%.3f");
    ImGui::SetItemTooltip("How much bumpy materials (Bump Strength) ripple the reflection: water");
    ImGui::TextDisabled("Mirrors on its top side (local +Y). Sharpness = the material's roughness.");
    ImGui::TextDisabled("Project Settings > Rendering > Planar Reflections turns them on.");
    return changed;
}

bool editCamera(CameraComponent& c) {
    bool changed = ImGui::SliderFloat("FOV", &c.fov, 10.0f, 120.0f);
    changed |= ImGui::Checkbox("Primary", &c.primary);
    return changed;
}

/// C++ game components (game/Registry.hpp), drawn from their fields() lists, and components this
/// editor doesn't have the C++ for (kept as they are).
void gameComponents(Scene& scene, entt::entity e) {
    auto& reg = scene.registry();
    std::optional<const game::ComponentType*> removeType;
    for (const game::ComponentType& type : game::registry().components()) {
        void* c = type.get(reg, e);
        if (!c) continue;
        ImGui::PushID(type.name.c_str());
        const bool open = ImGui::CollapsingHeader(type.name.c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);
        ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
        if (ImGui::SmallButton("x")) removeType = &type;
        else if (open) editor::drawFields(type, c, scene);
        ImGui::PopID();
    }
    if (removeType) (*removeType)->remove(reg, e);

    auto* unknown = reg.try_get<UnknownComponents>(e);
    if (!unknown) return;
    std::optional<std::string> forget;
    for (const auto& [name, text] : unknown->json) {
        ImGui::PushID(name.c_str());
        const bool open = ImGui::CollapsingHeader((name + " (not built in)").c_str(), ImGuiTreeNodeFlags_AllowOverlap);
        ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
        if (ImGui::SmallButton("x")) forget = name;
        ImGui::SetItemTooltip("Remove it from this entity for good");
        if (open) {
            ImGui::TextWrapped("This component's C++ isn't built into this editor, so it can't be edited or run here. "
                               "It's kept unchanged when you save.");
            ImGui::TextDisabled("%s", text.c_str());
        }
        ImGui::PopID();
    }
    if (forget) {
        unknown->json.erase(*forget);
        if (unknown->json.empty()) reg.remove<UnknownComponents>(e);
    }
}

template <class C>
void addItem(entt::registry& reg, entt::entity e, auto&& make) {
    if (!reg.all_of<C>(e) && ImGui::MenuItem(C::kName)) reg.emplace<C>(e, make());
}

} // namespace

void inspector(EditorContext& ctx, bool* open) {
    if (!*open) return;
    if (ImGui::Begin("Inspector", open)) inspectorContents(ctx);
    ImGui::End();
}

void inspectorContents(EditorContext& ctx) {
    Scene& scene = ctx.scene;
    const entt::entity e = ctx.selected;
    auto& reg = scene.registry();
    if (!reg.valid(e)) {
        ImGui::TextDisabled("Select an entity");
        return;
    }

    if (auto* tag = reg.try_get<Tag>(e)) ImGui::InputText("Name", &tag->name);
    if (const auto* id = reg.try_get<EntityId>(e)) {
        const std::string text = id->str();
        ImGui::TextDisabled("Id %s", text.c_str());
        if (ImGui::IsItemClicked()) ImGui::SetClipboardText(text.c_str());
        ImGui::SetItemTooltip("Permanent: the same after saving, undo and Play. Scripts: me.id, world.find(id). Click to copy");
    }
    if (const entt::entity parent = hierarchy::parentOf(reg, e); parent != entt::null) {
        const auto* ptag = reg.try_get<Tag>(parent);
        ImGui::TextDisabled("Attached to %s: Transform is relative to it", ptag ? ptag->name.c_str() : "?");
        ImGui::SameLine();
        if (ImGui::SmallButton("Select")) ctx.selected = parent;
    }

    bool removed = false, physicsDirty = false;
    physicsDirty |= section<TransformComponent>(reg, e, false, editTransform, removed);
    section<MeshRenderer>(reg, e, true, [&](MeshRenderer& mr) { return editMesh(ctx, scene.assets(), mr); }, removed);
    physicsDirty |= section<RigidBody>(reg, e, true, editBody, removed);
    physicsDirty |= section<Collider>(reg, e, true, editCollider, removed);
    if (section<Script>(reg, e, true, [&](Script& sc) { return editScript(ctx.scripts, scene.assets(), e, sc); }, removed) || removed)
        if (!ctx.scripts.running()) ctx.scripts.validate(scene); // report errors as soon as a script is picked
    section<CameraComponent>(reg, e, true, editCamera, removed);
    section<CameraArm>(reg, e, true, editArm, removed);
    section<Owner>(reg, e, true, editOwner, removed);
    section<PlayerStart>(reg, e, true, editPlayerStart, removed);
    section<PlanarReflection>(reg, e, true, editReflection, removed);
    gameComponents(scene, e);
    if (!editRequest.empty()) ctx.openCode(std::exchange(editRequest, {}), 0);

    // Any physics-relevant edit while simulating rebuilds the body from current data.
    if ((physicsDirty || removed) && reg.all_of<PhysicsBody>(e)) scene.invalidateBody(e);

    ImGui::Separator();
    if (ImGui::Button("Add Component", {-1, 0})) ImGui::OpenPopup("add");
    if (ImGui::BeginPopup("add")) {
        addItem<MeshRenderer>(reg, e, [&] { return MeshRenderer{scene.assets().model("builtin:cube"), WHITE, {}, false}; });
        addItem<RigidBody>(reg, e, [] { return RigidBody{}; });
        addItem<Collider>(reg, e, [] { return Collider{}; });
        addItem<Script>(reg, e, [] { return Script{}; });
        addItem<CameraComponent>(reg, e, [] { return CameraComponent{}; });
        addItem<CameraArm>(reg, e, [] { return CameraArm{}; });
        addItem<Owner>(reg, e, [] { return Owner{}; });
        addItem<PlayerStart>(reg, e, [] { return PlayerStart{}; });
        addItem<PlanarReflection>(reg, e, [] { return PlanarReflection{}; });
        bool first = true;
        for (const game::ComponentType& type : game::registry().components()) {
            if (type.get(reg, e)) continue;
            if (std::exchange(first, false)) ImGui::SeparatorText("Game (C++)");
            if (ImGui::MenuItem(type.name.c_str())) type.emplace(reg, e);
        }
        ImGui::EndPopup();
    }
}

} // namespace panels
