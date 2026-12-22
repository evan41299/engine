#include "../ui/NumberFields.hpp"
#include "engine/render/Lods.hpp"
#include "panels/Panels.hpp"
#include "../FieldInspector.hpp"
#include "../PlayChanges.hpp"
#include "../PropertyEdit.hpp"
#include "../NameCheck.hpp"
#include <engine/core/Platform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <optional>
#include <span>
#include <utility>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <engine/render/MaterialParams.hpp>
#include <engine/script/ScriptValue.hpp>
#include <engine/scene/CameraLens.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Particles.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/script/ScriptSystem.hpp>

#include "AssetPicker.hpp"
#include "RenderSettingsUI.hpp"
#include "Assets.hpp"

namespace panels {

namespace {

using namespace eng;

constexpr std::array kBodyTypes{"Static", "Kinematic", "Dynamic"};
constexpr std::array kShapes{"Box", "Sphere", "Capsule", "Hull (from mesh)"};

template <class E, size_t N>
bool enumCombo(const char* label, E& value, const std::array<const char*, N>& names) {
    int i = static_cast<int>(value);
    const bool changed = ImGui::Combo(label, &i, names.data(), static_cast<int>(N));
    if (changed) value = static_cast<E>(i);
    return changed;
}

/// Collapsible section with a remove button, over every selected entity (`sel`, the primary first:
/// its values are shown and edited, and what changes goes to the others; see PropertyEdit.hpp).
/// Drawn only when all of them have the component. `edit` returns whether anything changed;
/// removing it (from all) also sets `removed`.
template <class C, class Edit>
bool section(Scene& scene, std::span<const entt::entity> sel, bool removable, Edit&& edit, bool& removed) {
    auto& reg = scene.registry();
    auto* c = reg.try_get<C>(sel.front());
    if (!c || !std::ranges::all_of(sel, [&](entt::entity x) { return reg.all_of<C>(x); })) return false;
    ImGui::PushID(C::kName);
    const bool open = ImGui::CollapsingHeader(C::kName, ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);
    bool removeThis = false;
    if (removable) {
        ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
        removeThis = ImGui::SmallButton("x");
    }
    bool changed = false;
    if (open && !removeThis) {
        editor::ComponentEdit ce(scene, C::kName, sel);
        changed = ce.finish(edit(*c));
    }
    ImGui::PopID();
    if (removeThis) {
        for (const entt::entity x : sel) reg.remove<C>(x);
        removed = true;
    }
    return changed;
}

bool editTransform(TransformComponent& t) {
    bool changed = editor::property("position", [&] { return ui::DragFloat3("Position", &t.position.x, 0.05f); });
    changed |= editor::property("rotation", [&] {
        Vector3 euler = Vector3Scale(QuaternionToEuler(t.rotation), RAD2DEG);
        if (!ui::DragFloat3("Rotation", &euler.x, 0.5f)) return false;
        t.rotation = QuaternionFromEuler(euler.x * DEG2RAD, euler.y * DEG2RAD, euler.z * DEG2RAD);
        return true;
    });
    changed |= editor::property("scale", [&] { return ui::DragFloat3("Scale", &t.scale.x, 0.02f, 0.01f, 1000.0f); });
    return changed;
}

using eng::material::prettyName; // "jumpHeight" -> "Jump Height"

bool materialSlot(EditorContext& ctx, AssetManager& assets, MeshRenderer& mr);

/// Material slot: name, drop target, Edit (Material panel) and Clear.
bool editMaterial(EditorContext& ctx, AssetManager& assets, MeshRenderer& mr) {
    return editor::property("material", [&] { return materialSlot(ctx, assets, mr); });
}

bool materialSlot(EditorContext& ctx, AssetManager& assets, MeshRenderer& mr) {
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
    changed |= editor::property("model", [&] {
        std::string current{assets.key(mr.model)};
        if (!editor::assetField("Model", current, {.kinds = kModels, .extras = AssetManager::kBuiltinModels}, assets)) return false;
        mr.model = assets.model(current.empty() ? std::string_view("builtin:cube") : std::string_view(current));
        return true;
    });
    if (const LodChain& lods = assets.lods(mr.model); lods.count() > 0) { // built on first look (then cached)
        std::string line = lods.count() > 1 ? "LODs:" : "No LODs:";
        for (const int t : lods.triangles) line += ' ' + std::to_string(t) + (&t == &lods.triangles.back() ? " triangles" : " /");
        ImGui::TextDisabled("%s", line.c_str());
        ImGui::SetItemTooltip("Simplified levels, made automatically (Project Settings > Rendering > Meshes).\n"
                              "Per model: <model>.lod.json beside it ({\"enabled\": false}, \"levels\", \"reduction\", \"error\", \"minTriangles\").\n"
                              "Small meshes (under minTriangles) and skinned ones get none.");
    }
    changed |= editor::property("tint", [&] {
        float c[4] = {mr.tint.r / 255.0f, mr.tint.g / 255.0f, mr.tint.b / 255.0f, mr.tint.a / 255.0f};
        if (!ImGui::ColorEdit4("Tint", c, ImGuiColorEditFlags_NoOptions)) return false; // right-click is the property menu
        mr.tint = ColorFromNormalized({c[0], c[1], c[2], c[3]});
        return true;
    });
    changed |= editMaterial(ctx, assets, mr);
    changed |= editor::property("static", [&] { return ImGui::Checkbox("Static", &mr.isStatic); });
    ImGui::SetItemTooltip("It never moves at runtime: walls, floors, props that stay put.\n"
                          "Static meshes are what global illumination bounces light off.");
    changed |= editor::property("castShadow", [&] { return ImGui::Checkbox("Cast Shadow", &mr.castShadow); });
    ImGui::SetItemTooltip("In the shadow maps (cascades and far shadows) and, in Blob Shadows mode, as a blob.\n"
                          "Off for things that shouldn't: floors, decals, glow cards, distant backdrops");
    changed |= editor::property("visibleTo", [&] {
        int vis = static_cast<int>(mr.visibleTo);
        if (!ImGui::Combo("Visible To", &vis, "Everyone\0Owner only\0Others only\0Debug only\0")) return false;
        mr.visibleTo = static_cast<Visibility>(vis);
        return true;
    });
    ImGui::SetItemTooltip("Split screen: which players' views draw it, by its Owner (inherited).\n"
                          "Owner only: a marker for one player. Others only: your own first-person body. Shadows stay");
    return changed;
}

bool editBody(RigidBody& rb) {
    bool changed = editor::property("type", [&] { return enumCombo("Type", rb.type, kBodyTypes); });
    changed |= editor::property("density", [&] { return ui::DragFloat("Density", &rb.density, 0.05f, 0.0f, 1000.0f); });
    changed |= editor::property("friction", [&] { return ui::SliderFloat("Friction", &rb.friction, 0.0f, 1.0f); });
    changed |= editor::property("restitution", [&] { return ui::SliderFloat("Restitution", &rb.restitution, 0.0f, 1.0f); });
    changed |= editor::property("lockRotation", [&] { return ImGui::Checkbox("Lock Rotation", &rb.lockRotation); });
    ImGui::SetItemTooltip("Collisions never tip it over: for players and characters");
    return changed;
}

bool editCollider(Collider& col) {
    bool changed = editor::property("shape", [&] { return enumCombo("Shape", col.shape, kShapes); });
    if (col.shape == ColliderShape::Box) {
        changed |= editor::property("halfExtents", [&] { return ui::DragFloat3("Half Extents", &col.halfExtents.x, 0.01f, 0.01f, 1000.0f); });
    } else if (col.shape == ColliderShape::Hull) {
        ImGui::TextDisabled("The convex hull of this entity's mesh: ramps, stairs, rocks");
    } else {
        changed |= editor::property("radius", [&] { return ui::DragFloat("Radius", &col.radius, 0.01f, 0.01f, 1000.0f); });
        if (col.shape == ColliderShape::Capsule) {
            changed |= editor::property("halfExtents", [&] { return ui::DragFloat("Half Height", &col.halfExtents.y, 0.01f, 0.01f, 1000.0f); });
            ImGui::SetItemTooltip("Center to the top of the cap (a 1.8 m character: 0.9). Best shape for characters.");
        }
    }
    changed |= editor::property("trigger", [&] { return ImGui::Checkbox("Trigger", &col.trigger); });
    if (col.trigger) ImGui::TextDisabled("Overlaps fire `when me.enter(other)` / `when me.exit(other)`");
    return changed;
}

std::string newScriptName;          // the New script popup
std::filesystem::path editRequest; // set by the Edit and New buttons, handled after the section (needs the context)

/// One widget for a script arg value; true when it changed.
bool argWidget(const char* label, const ScriptArgInfo& a, ScriptValue& v, const Scene& scene) {
    if (auto* ref = std::get_if<EntityRef>(&v)) {
        // arg Door door: only entities running door.swag (arg Entity x: any entity)
        const bool any = a.entityType.empty() || a.entityType == "Entity";
        const auto allowed = [&](entt::entity e) {
            const auto* script = scene.registry().try_get<Script>(e);
            return any || (script && ScriptSystem::typeName(script->path) == ScriptSystem::typeName(a.entityType));
        };
        const std::string tip = any ? std::string("Any entity: pick one, or drag one here from the Hierarchy")
                                    : "An entity running a " + a.entityType + " script: pick one, or drag one here from the Hierarchy";
        return editor::entityPicker(label, *ref, scene, allowed, tip.c_str());
    }
    if (auto* b = std::get_if<bool>(&v)) return ImGui::Checkbox(label, b);
    if (auto* i = std::get_if<int64_t>(&v)) {
        int x = static_cast<int>(*i);
        const bool ch = a.hasRange() ? ui::SliderInt(label, &x, static_cast<int>(a.min), static_cast<int>(a.max)) : ui::DragInt(label, &x);
        *i = x;
        return ch;
    }
    if (auto* d = std::get_if<double>(&v)) {
        float x = static_cast<float>(*d);
        const bool ch = a.hasRange() ? ui::SliderFloat(label, &x, a.min, a.max) : ui::DragFloat(label, &x, 0.05f);
        *d = x;
        return ch;
    }
    if (auto* str = std::get_if<std::string>(&v)) return ImGui::InputText(label, str);
    if (auto* c = std::get_if<Color>(&v)) {
        float f[4] = {c->r / 255.0f, c->g / 255.0f, c->b / 255.0f, c->a / 255.0f};
        if (!ImGui::ColorEdit4(label, f, ImGuiColorEditFlags_NoOptions)) return false;
        *c = ColorFromNormalized({f[0], f[1], f[2], f[3]});
        return true;
    }
    return false;
}

/// The script's `arg`s as editable values. Only changed ones are stored (Script::args), so a new
/// default in the script reaches every entity that didn't override it. Applies live in Play.
bool editArgs(ScriptSystem& scripts, const Scene& scene, entt::entity e, Script& s) {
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
        if (argWidget(label.c_str(), a, v, scene)) {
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

bool editScript(ScriptSystem& scripts, Scene& scene, entt::entity e, Script& s) {
    AssetManager& assets = scene.assets();
    bool changed = false;
    // Script paths are relative to assets/scripts; asset keys are relative to assets/.
    static constexpr AssetKind kScripts[]{AssetKind::Script};
    constexpr std::string_view kDir = "scripts/";
    std::string key = s.path.empty() ? std::string() : std::string(kDir) + s.path;
    const float newWidth = ImGui::CalcTextSize("New").x + ImGui::GetStyle().FramePadding.x * 2 + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetNextItemWidth(ImGui::CalcItemWidth() - newWidth);
    changed |= editor::property("path", [&] {
        if (!editor::assetField("##file", key, {.kinds = kScripts, .engineContent = false, .none = "(none)", .under = kDir}, assets, s.path)) return false;
        s.path = key.empty() ? std::string() : key.substr(kDir.size());
        return true;
    });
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
    changed |= editArgs(scripts, scene, e, s);
    if (!s.path.empty()) {
        const std::string type = ScriptSystem::typeName(s.path);
        ImGui::TextDisabled("This is a %s: other scripts take it as  arg %s name", type.c_str(), type.c_str());
        ImGui::SetItemTooltip("Then pick this entity for that arg in their inspector, and call its functions: name.someFunction()");
    }
    ImGui::TextDisabled("Files live in %s", eng::utf8(scripts.scriptRoot()).c_str());
    return changed;
}

bool editArm(CameraArm& a) {
    bool changed = editor::property("offset", [&] { return ui::DragFloat3("Pivot Offset", &a.offset.x, 0.02f); });
    ImGui::SetItemTooltip("Point on the parent the arm hangs from (head height), relative to the parent");
    changed |= editor::property("length", [&] { return ui::SliderFloat("Length", &a.length, 0.0f, 30.0f, "%.2f m"); });
    changed |= editor::property("yaw", [&] { return ui::SliderFloat("Yaw", &a.yaw, -180.0f, 180.0f, "%.0f deg"); });
    changed |= editor::property("pitch", [&] { return ui::SliderFloat("Pitch", &a.pitch, -89.0f, 89.0f, "%.0f deg"); });
    changed |= editor::property("followParentYaw", [&] { return ImGui::Checkbox("Turn With Parent", &a.followParentYaw); });
    ImGui::SetItemTooltip("Off: the character can turn without swinging the camera (third person)");
    changed |= editor::property("lag", [&] { return ui::SliderFloat("Lag", &a.lag, 0.0f, 40.0f, a.lag == 0.0f ? "rigid" : "%.1f"); });
    ImGui::SetItemTooltip("How quickly the camera catches up: lower = floatier");
    changed |= editor::property("collide", [&] { return ImGui::Checkbox("Collide", &a.collide); });
    ImGui::SameLine();
    changed |= editor::property("probeRadius", [&] { return ui::SliderFloat("##probe", &a.probeRadius, 0.05f, 1.0f, "probe %.2f m"); });
    ImGui::TextDisabled("Moves the camera during Play; the orange line shows where.");
    return changed;
}

bool editOwner(Owner& o) {
    int player = o.player + 1;
    const bool changed = editor::property("player", [&] { return ui::SliderInt("Player", &player, 1, kMaxPlayers); });
    ImGui::SetItemTooltip("Who controls this and everything attached under it: its scripts read this player's input,\n"
                          "its HUD goes in their view and its camera is their view. Without one: shared by everyone");
    o.player = static_cast<PlayerId>(player - 1);
    return changed;
}

bool editPlayerStart(PlayerStart& s) {
    int player = s.player == kAnyPlayer ? 0 : s.player + 1;
    const bool changed = editor::property("player", [&] { return ui::SliderInt("For Player", &player, 0, kMaxPlayers, player == 0 ? "anyone" : "%d"); });
    ImGui::SetItemTooltip("Where a joining player's character appears (World Settings > Player Prefab). Facing: this entity's -Z");
    s.player = player == 0 ? kAnyPlayer : static_cast<PlayerId>(player - 1);
    return changed;
}

bool editStreaming(Streaming& s) {
    const bool changed = editor::property("alwaysLoaded", [&] { return ImGui::Checkbox("Always Loaded", &s.alwaysLoaded); });
    ImGui::SetItemTooltip("World partition: never put this away during Play, however far the players are");
    ImGui::TextDisabled("World Settings > Partition streams level content by cell.");
    return changed;
}

bool editReflection(PlanarReflection& r) {
    bool changed = editor::property("strength", [&] { return ui::SliderFloat("Strength", &r.strength, 0.0f, 1.0f, "%.2f"); });
    ImGui::SetItemTooltip("How much of the plain sky reflection the mirrored scene replaces");
    changed |= editor::property("distortion", [&] { return ui::SliderFloat("Distortion", &r.distortion, 0.0f, 0.2f, "%.3f"); });
    ImGui::SetItemTooltip("How much bumpy materials (Bump Strength) ripple the reflection: water");
    ImGui::TextDisabled("Mirrors on its top side (local +Y). Sharpness = the material's roughness.");
    ImGui::TextDisabled("Project Settings > Rendering > Planar Reflections turns them on.");
    return changed;
}

bool colorField(const char* key, const char* label, Color& c) {
    return editor::property(key, [&] {
        float f[4] = {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};
        if (!ImGui::ColorEdit4(label, f, ImGuiColorEditFlags_NoOptions)) return false;
        c = ColorFromNormalized({f[0], f[1], f[2], f[3]});
        return true;
    });
}

bool editLight(Light& l) {
    static constexpr std::array<const char*, 2> kTypes{"Point", "Spot"};
    static constexpr std::array<const char*, 7> kFunctions{"None", "Pulse", "Strobe", "Siren (turning beam)", "Blinds", "Leaves (dappled)", "Caustics (water)"};
    bool changed = editor::property("type", [&] { return enumCombo("Type", l.type, kTypes); });
    changed |= colorField("color", "Color", l.color);
    changed |= editor::property("intensity", [&] { return ui::SliderFloat("Intensity", &l.intensity, 0.0f, 200.0f, "%.1f", ImGuiSliderFlags_Logarithmic); });
    ImGui::SetItemTooltip("Brightness 1 m away");
    changed |= editor::property("range", [&] { return ui::SliderFloat("Range", &l.range, 0.1f, 100.0f, "%.1f m", ImGuiSliderFlags_Logarithmic); });
    ImGui::SetItemTooltip("Where it fades to nothing");
    changed |= editor::property("radius", [&] { return ui::SliderFloat("Size", &l.radius, 0.01f, 2.0f, "%.2f m", ImGuiSliderFlags_Logarithmic); });
    ImGui::SetItemTooltip("The bulb's size: closer than this it gets no brighter (softer near walls)");
    changed |= editor::property("flicker", [&] { return ui::SliderFloat("Flicker", &l.flicker, 0.0f, 1.0f, "%.2f"); });
    ImGui::SetItemTooltip("0 steady .. 1 a lot: fire, candles, a dodgy bulb");
    if (l.type == Light::Type::Spot) {
        changed |= editor::property("outerAngle", [&] { return ui::SliderFloat("Cone", &l.outerAngle, 1.0f, 89.0f, "%.0f deg"); });
        ImGui::SetItemTooltip("Half-angle of the cone; it points along the entity's forward (-Z)");
        changed |= editor::property("innerAngle", [&] { return ui::SliderFloat("Inner cone", &l.innerAngle, 0.0f, l.outerAngle, "%.0f deg"); });
        ImGui::SetItemTooltip("Full brightness inside this; it fades from here to the cone's edge");
    }
    changed |= editor::property("function", [&] { return enumCombo("Function", l.function, kFunctions); });
    ImGui::SetItemTooltip("A light function: animate it (Pulse, Strobe, Siren) or pattern what it lights (Blinds, Leaves, Caustics)");
    if (l.function != Light::Function::None) {
        if (l.function >= Light::Function::Blinds)
            changed |= editor::property("functionScale", [&] { return ui::SliderFloat("Pattern size", &l.functionScale, 0.05f, 20.0f, "%.2f", ImGuiSliderFlags_Logarithmic); });
        changed |= editor::property("functionSpeed", [&] { return ui::SliderFloat("Speed", &l.functionSpeed, -10.0f, 10.0f, "%.2f"); });
        if (l.function != Light::Function::Siren) {
            changed |= editor::property("functionIntensity", [&] { return ui::SliderFloat("Function intensity", &l.functionIntensity, 0.0f, 1.0f, "%.2f"); });
            ImGui::SetItemTooltip("How strong the function is: 0 none, 1 the full pattern (or the full pulse / strobe)");
        }
    }
    ImGui::TextDisabled("Each view uses the 16 lights that matter most to it.");
    return changed;
}

bool editEmitter(EditorContext& ctx, std::span<const entt::entity> sel, ParticleEmitter& p) {
    Scene& scene = ctx.scene;
    using P = ParticleEmitter;
    auto& reg = scene.registry();
    if (ImGui::Button("Reset")) // starts over now, burst included; not an edit (nothing to save)
        for (const entt::entity x : sel) particles::reset(reg, x);
    ImGui::SetItemTooltip("Clear the particles and start again (fires the burst again)");
    ImGui::SameLine();
    const auto* state = reg.try_get<ParticleState>(sel.front());
    ImGui::TextDisabled("%zu alive", state ? state->count() : size_t{0});

    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7);
    bool changed = false;
    if (ImGui::BeginCombo("##preset", "Load Preset", ImGuiComboFlags_NoArrowButton)) {
        for (const std::string_view name : particles::presetNames())
            if (ImGui::Selectable(std::string(name).c_str()))
                if (auto fx = particles::preset(name)) {
                    fx->destroyWhenDone = p.destroyWhenDone; // what it's for stays; the look changes
                    p = *fx;
                    changed = true;
                    for (const entt::entity x : sel) particles::reset(reg, x);
                }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Replace every setting with a built-in effect's (the quick menu's VFX section has them too)");
    changed |= editor::property("playing", [&] { return ImGui::Checkbox("Emitting", &p.playing); });
    ImGui::SetItemTooltip("Off: no new particles (the living ones finish)");
    ImGui::SeparatorText("Spawn");
    static constexpr std::array kModes{"Continuous", "Burst"};
    changed |= editor::property("mode", [&] { return enumCombo("Mode", p.mode, kModes); });
    if (p.mode == P::Mode::Continuous) {
        changed |= editor::property("rate", [&] { return ui::SliderFloat("Rate", &p.rate, 0.0f, 1000.0f, "%.0f / s", ImGuiSliderFlags_Logarithmic); });
    } else {
        changed |= editor::property("burstCount", [&] { return ui::SliderInt("Count", &p.burstCount, 1, 2000, "%d", ImGuiSliderFlags_Logarithmic); });
        changed |= editor::property("burstInterval", [&] {
            return ui::SliderFloat("Every", &p.burstInterval, 0.0f, 10.0f, p.burstInterval == 0.0f ? "once" : "%.2f s");
        });
        ImGui::SetItemTooltip("Seconds between bursts. 0: just one (Reset fires it again)");
    }
    changed |= editor::property("duration", [&] { return ui::SliderFloat("Emit For", &p.duration, 0.0f, 30.0f, p.duration == 0.0f ? "forever" : "%.1f s"); });
    ImGui::SetItemTooltip("Seconds it emits after starting (or Reset). 0: forever");
    changed |= editor::property("destroyWhenDone", [&] { return ImGui::Checkbox("Destroy When Done", &p.destroyWhenDone); });
    ImGui::SetItemTooltip("Play: remove the entity once it has stopped emitting and its last particle is gone (one-shot effects)");
    changed |= editor::property("maxParticles", [&] { return ui::SliderInt("Max Alive", &p.maxParticles, 1, 20000, "%d", ImGuiSliderFlags_Logarithmic); });
    static constexpr std::array kEmitShapes{"Point", "Sphere", "Box"};
    changed |= editor::property("shape", [&] { return enumCombo("Shape", p.shape, kEmitShapes); });
    if (p.shape != P::Shape::Point) changed |= editor::property("radius", [&] { return ui::SliderFloat("Radius", &p.radius, 0.0f, 20.0f, "%.2f m"); });

    ImGui::SeparatorText("Motion");
    changed |= editor::property("speed", [&] { return ui::SliderFloat("Speed", &p.speed, 0.0f, 50.0f, "%.2f m/s"); });
    changed |= editor::property("speedRandom", [&] { return ui::SliderFloat("Speed Random", &p.speedRandom, 0.0f, 1.0f, "+-%.2f"); });
    changed |= editor::property("spread", [&] { return ui::SliderFloat("Spread", &p.spread, 0.0f, 180.0f, "%.0f deg"); });
    ImGui::SetItemTooltip("How far off the entity's up (local +Y) they fly. 180: every direction");
    changed |= editor::property("gravity", [&] { return ui::SliderFloat("Gravity", &p.gravity, -2.0f, 2.0f, "%.2f x"); });
    ImGui::SetItemTooltip("Times normal gravity. Negative floats up (smoke, bubbles)");
    changed |= editor::property("drag", [&] { return ui::SliderFloat("Drag", &p.drag, 0.0f, 10.0f, "%.2f"); });
    changed |= editor::property("spin", [&] { return ui::SliderFloat("Spin", &p.spin, 0.0f, 10.0f, "+-%.1f rad/s"); });
    changed |= editor::property("worldSpace", [&] { return ImGui::Checkbox("World Space", &p.worldSpace); });
    ImGui::SetItemTooltip("On: particles stay where they were born when the emitter moves (trails). Off: they move with it");

    ImGui::SeparatorText("Life");
    changed |= editor::property("lifetime", [&] { return ui::SliderFloat("Lifetime", &p.lifetime, 0.05f, 20.0f, "%.2f s", ImGuiSliderFlags_Logarithmic); });
    changed |= editor::property("lifetimeRandom", [&] { return ui::SliderFloat("Lifetime Random", &p.lifetimeRandom, 0.0f, 1.0f, "+-%.2f"); });
    changed |= editor::property("fadeIn", [&] { return ui::SliderFloat("Fade In", &p.fadeIn, 0.0f, 5.0f, "%.2f s"); });
    changed |= editor::property("fadeOut", [&] { return ui::SliderFloat("Fade Out", &p.fadeOut, 0.0f, 5.0f, "%.2f s"); });
    ImGui::SetItemTooltip("Seconds over which each particle appears / disappears");

    ImGui::SeparatorText("Look");
    changed |= editor::property("sizeStart", [&] { return ui::SliderFloat("Size Start", &p.sizeStart, 0.0f, 200.0f, "%.2f m", ImGuiSliderFlags_Logarithmic); });
    changed |= editor::property("sizeEnd", [&] { return ui::SliderFloat("Size End", &p.sizeEnd, 0.0f, 200.0f, "%.2f m", ImGuiSliderFlags_Logarithmic); });
    ImGui::SetItemTooltip("Times the entity's scale too: scale the emitter to scale its particles");
    changed |= editor::property("sizeRandom", [&] { return ui::SliderFloat("Size Random", &p.sizeRandom, 0.0f, 1.0f, "+-%.2f"); });
    changed |= colorField("colorStart", "Color Start", p.colorStart);
    changed |= colorField("colorEnd", "Color End", p.colorEnd);
    ImGui::SetItemTooltip("Color over each particle's life (alpha too)");
    changed |= editor::property("material", [&] {
        static constexpr std::array kLooks{"Unlit (glow)", "Lit (smoke)", "Dithered (masked)", "Custom material"};
        int look = p.material == P::kUnlit ? 0 : p.material == P::kLit ? 1 : p.material == P::kDithered ? 2 : 3;
        bool c = ImGui::Combo("Material", &look, kLooks.data(), static_cast<int>(kLooks.size()));
        if (c && look < 3) p.material = look == 0 ? P::kUnlit : look == 1 ? P::kLit : P::kDithered;
        ImGui::SetItemTooltip("Unlit: bright cards added on top (fire, sparks, magic). Lit: see-through puffs the light shades (smoke, dust).\n"
                              "Dithered: solid-or-nothing pixels by a dither pattern: no sorting, writes depth, cheap for lots of overlap.\n"
                              "Custom: any material (instance) whose vertex section uses include/particle.glsl");
        if (look == 3) {
            static constexpr AssetKind kMaterials[]{AssetKind::MaterialInstance, AssetKind::MasterMaterial};
            c |= editor::assetField("##custom", p.material, {.kinds = kMaterials, .none = "Unlit (glow)"}, scene.assets());
            if (p.material.empty()) p.material = P::kUnlit;
        }
        return c;
    });
    if (ImGui::SmallButton("Edit Material")) ctx.editMaterial(p.material);
    ImGui::SetItemTooltip("Shape (soft dot, circle, ring, star, picture), brightness, softness, flipbook");
    return changed;
}

bool editSequencePlayer(EditorContext& ctx, SequencePlayer& p) {
    static constexpr AssetKind kSequences[]{AssetKind::Sequence};
    bool changed = editor::property("sequence", [&] { return editor::assetField("Sequence", p.sequence, {.kinds = kSequences, .none = "(none)"}, ctx.scene.assets()); });
    if (!p.sequence.empty() && ctx.openSequence && ImGui::SmallButton("Open in Sequencer")) ctx.openSequence(p.sequence);
    changed |= editor::property("playOnStart", [&] { return ImGui::Checkbox("Play on start", &p.playOnStart); });
    ImGui::SetItemTooltip("Off: it waits for a script (me.playSequence(\"\"))");
    changed |= editor::property("loop", [&] { return ImGui::Checkbox("Loop", &p.loop); });
    changed |= editor::property("speed", [&] { return ui::DragFloat("Speed", &p.speed, 0.01f, -10.0f, 10.0f, "%.2f x"); });
    changed |= editor::property("cameraCuts", [&] { return ImGui::Checkbox("Camera cuts", &p.cameraCuts); });
    ImGui::SetItemTooltip("While it plays, its camera cut track decides what the screen shows");
    if (ctx.scene.simulating()) ImGui::TextDisabled("%s %.2f s", p.playing ? "Playing" : "Stopped at", p.time);
    return changed;
}

bool editPostProcess(EditorContext& ctx, PostProcess& v) {
    static RenderSettingsUI ui; // its effect file list is cached
    bool changed = editor::property("priority", [&] { return ui::DragInt("Priority", &v.priority, 0.1f, -1000, 1000); });
    ImGui::SetItemTooltip("Where several apply at the camera, the highest wins");
    changed |= editor::property("unbound", [&] { return ImGui::Checkbox("Unbound (whole level)", &v.unbound); });
    ImGui::SetItemTooltip("Off: only while the camera is inside its box (scale the entity to size it)");
    ImGui::TextDisabled("Ticked sections replace Project Settings' while this applies:");
    PostProcess::Overrides& o = v.overrides;
    PostSettings& s = v.settings;
    const auto part = [&](const char* label, bool& on, const std::function<bool()>& body) {
        ImGui::PushID(label);
        bool c = ImGui::Checkbox("##on", &on);
        ImGui::SameLine();
        if (ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_SpanAvailWidth)) {
            ImGui::BeginDisabled(!on);
            c |= body();
            ImGui::EndDisabled();
            ImGui::TreePop();
        }
        ImGui::PopID();
        changed |= c;
    };
    part("Exposure", o.exposure, [&] {
        ui::SliderFloat("Exposure", &v.exposure, 0.05f, 16.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
        return ImGui::IsItemDeactivatedAfterEdit();
    });
    part("Tonemapping", o.tonemap, [&] { return ui.tonemap(s.tonemap, ctx); });
    part("Bloom", o.bloom, [&] { return ui.bloom(s.bloom); });
    part("Screen-Space Reflections", o.reflections, [&] { return ui.screenReflections(s.reflections); });
    part("Light Shafts", o.lightShafts, [&] { return ui.lightShafts(s.lightShafts); });
    part("Effects", o.effects, [&] { return ui.effects(s.effects, ctx); });
    return changed;
}

bool editCamera(EditorContext& ctx, entt::entity e, CameraComponent& c) {
    const bool piloting = ctx.piloting == e;
    if (ImGui::SmallButton(piloting ? "Stop Piloting" : "Pilot") && ctx.pilot) ctx.pilot(piloting ? entt::null : e);
    ImGui::SetItemTooltip("Look through it in the viewport (its lens and depth of field); flying moves it. Ctrl+Shift+P");
    bool changed = editor::property("primary", [&] { return ImGui::Checkbox("Primary", &c.primary); });
    changed |= editor::property("physical", [&] { return ImGui::Checkbox("Physical (cine camera)", &c.physical); });
    ImGui::SetItemTooltip("Sensor size and focal length set the view, like a real camera");
    if (!c.physical) {
        changed |= editor::property("fov", [&] { return ui::SliderFloat("FOV", &c.fov, 10.0f, 120.0f, "%.0f deg"); });
    } else {
        const auto& presets = lens::kSensorPresets;
        const auto match = std::ranges::find_if(presets, [&](const lens::SensorPreset& p) { return std::abs(p.width - c.sensorWidth) < 0.01f && std::abs(p.height - c.sensorHeight) < 0.01f; });
        if (ImGui::BeginCombo("Sensor", match != presets.end() ? match->name : "Custom")) {
            for (const lens::SensorPreset& p : presets)
                if (ImGui::Selectable(p.name, match != presets.end() && &p == &*match)) c.sensorWidth = p.width, c.sensorHeight = p.height, changed = true;
            ImGui::EndCombo();
        }
        changed |= editor::property("sensorWidth", [&] { return ui::SliderFloat("Sensor width", &c.sensorWidth, 1.0f, 80.0f, "%.2f mm"); });
        changed |= editor::property("sensorHeight", [&] { return ui::SliderFloat("Sensor height", &c.sensorHeight, 1.0f, 80.0f, "%.2f mm"); });
        changed |= editor::property("focalLength", [&] { return ui::SliderFloat("Focal length", &c.focalLength, 4.0f, 1000.0f, "%.0f mm", ImGuiSliderFlags_Logarithmic); });
        ImGui::TextDisabled("%.1f deg vertical view (fills the screen: the sensor's long side crops to fit)", lens::verticalFov(c));
    }
    changed |= editor::property("depthOfField", [&] { return ImGui::Checkbox("Depth of field", &c.depthOfField); });
    ImGui::SetItemTooltip("Blur in front of and behind the focus distance (post processing, from the depth prepass)");
    if (c.depthOfField) {
        changed |= editor::property("aperture", [&] { return ui::SliderFloat("Aperture", &c.aperture, 0.7f, 32.0f, "f/%.1f", ImGuiSliderFlags_Logarithmic); });
        ImGui::SetItemTooltip("f-stop: low = shallow focus, very blurry; high = most things sharp");
        changed |= editor::property("autoFocus", [&] { return ImGui::Checkbox("Autofocus", &c.autoFocus); });
        ImGui::SetItemTooltip("Focus on whatever is in the middle of the view");
        if (!c.autoFocus) changed |= editor::property("focusDistance", [&] { return ui::SliderFloat("Focus distance", &c.focusDistance, 0.05f, 1000.0f, "%.2f m", ImGuiSliderFlags_Logarithmic); });
        changed |= editor::property("maxBlur", [&] { return ui::SliderFloat("Max blur", &c.maxBlur, 0.2f, 6.0f, "%.1f %%"); });
        ImGui::SetItemTooltip("The widest blur as a share of the screen's height (wider costs no more taps, but gets coarser)");
        ImGui::TextDisabled("Hyperfocal %.1f m: focus there and everything past half of it looks sharp", lens::hyperfocal(c));
    }
    return changed;
}

/// C++ game components (game/Registry.hpp), drawn from their fields() lists, and components this
/// editor doesn't have the C++ for (kept as they are).
void gameComponents(Scene& scene, std::span<const entt::entity> sel) {
    auto& reg = scene.registry();
    const entt::entity e = sel.front();
    std::optional<const game::ComponentType*> removeType;
    for (const game::ComponentType& type : game::registry().components()) {
        void* c = type.get(reg, e);
        if (!c || !std::ranges::all_of(sel, [&](entt::entity x) { return type.get(reg, x) != nullptr; })) continue;
        ImGui::PushID(type.name.c_str());
        const bool open = ImGui::CollapsingHeader(type.name.c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);
        ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight());
        if (ImGui::SmallButton("x")) {
            removeType = &type;
        } else if (open) {
            editor::ComponentEdit ce(scene, type.name, sel);
            ce.finish(editor::drawFields(type, c, scene, e));
        }
        ImGui::PopID();
    }
    if (removeType)
        for (const entt::entity x : sel) (*removeType)->remove(reg, x);
    if (sel.size() > 1) return; // not-built-in components: one entity at a time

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
void addItem(entt::registry& reg, std::span<const entt::entity> sel, auto&& make) {
    if (std::ranges::all_of(sel, [&](entt::entity x) { return reg.all_of<C>(x); }) || !ImGui::MenuItem(C::kName)) return;
    for (const entt::entity x : sel)
        if (!reg.all_of<C>(x)) reg.emplace<C>(x, make());
}

} // namespace

void inspector(EditorContext& ctx, bool* open) {
    if (!*open) return;
    if (ImGui::Begin("Inspector", open)) inspectorContents(ctx);
    ImGui::End();
}

void inspectorContents(EditorContext& ctx) {
    Scene& scene = ctx.scene;
    auto& reg = scene.registry();
    ctx.selection.prune(reg);
    const entt::entity e = ctx.selection.primary();
    if (!reg.valid(e)) {
        ImGui::TextDisabled("Select an entity");
        return;
    }
    // Every selected entity, the primary first: sections show its values and edits go to all.
    std::vector<entt::entity> sel{e};
    for (const entt::entity x : ctx.selection.all())
        if (x != e) sel.push_back(x);
    const bool many = sel.size() > 1;

    if (many) {
        const auto* tag = reg.try_get<Tag>(e);
        ImGui::Text("%zu entities", sel.size());
        ImGui::TextDisabled("Showing %s's values; edits change all of them. \"--\": they differ.", tag ? tag->name.c_str() : "the last picked");
        ImGui::TextDisabled("Components they don't all have are hidden.");
    } else if (auto* tag = reg.try_get<Tag>(e)) {
        if (ImGui::InputText("Name", &tag->name)) editor::noteEdit(e, Tag::kName);
    }
    if (const auto* id = many ? nullptr : reg.try_get<EntityId>(e)) {
        const std::string text = id->str();
        ImGui::TextDisabled("Id %s", text.c_str());
        if (ImGui::IsItemClicked()) ImGui::SetClipboardText(text.c_str());
        ImGui::SetItemTooltip("Permanent: the same after saving, undo and Play. Scripts: me.id, world.find(id). Click to copy");
    }
    if (const entt::entity parent = many ? entt::null : hierarchy::parentOf(reg, e); parent != entt::null) {
        const auto* ptag = reg.try_get<Tag>(parent);
        ImGui::TextDisabled("Attached to %s: Transform is relative to it", ptag ? ptag->name.c_str() : "?");
        ImGui::SameLine();
        if (ImGui::SmallButton("Select")) ctx.selection.set(parent);
    }

    bool removed = false, physicsDirty = false;
    physicsDirty |= section<TransformComponent>(scene, sel, false, editTransform, removed);
    section<MeshRenderer>(scene, sel, true, [&](MeshRenderer& mr) { return editMesh(ctx, scene.assets(), mr); }, removed);
    physicsDirty |= section<RigidBody>(scene, sel, true, editBody, removed);
    physicsDirty |= section<Collider>(scene, sel, true, editCollider, removed);
    if (section<Script>(scene, sel, true, [&](Script& sc) { return editScript(ctx.scripts, scene, e, sc); }, removed) || removed)
        if (!ctx.scripts.running()) ctx.scripts.validate(scene); // report errors as soon as a script is picked
    section<CameraComponent>(scene, sel, true, [&](CameraComponent& c) { return editCamera(ctx, e, c); }, removed);
    section<CameraArm>(scene, sel, true, editArm, removed);
    section<Owner>(scene, sel, true, editOwner, removed);
    section<PlayerStart>(scene, sel, true, editPlayerStart, removed);
    section<PlanarReflection>(scene, sel, true, editReflection, removed);
    section<Streaming>(scene, sel, true, editStreaming, removed);
    section<Light>(scene, sel, true, editLight, removed);
    section<PostProcess>(scene, sel, true, [&](PostProcess& v) { return editPostProcess(ctx, v); }, removed);
    section<SequencePlayer>(scene, sel, true, [&](SequencePlayer& p) { return editSequencePlayer(ctx, p); }, removed);
    section<ParticleEmitter>(scene, sel, true, [&](ParticleEmitter& p) { return editEmitter(ctx, sel, p); }, removed);
    gameComponents(scene, sel);
    if (!editRequest.empty()) ctx.openCode(std::exchange(editRequest, {}), 0);

    // Any physics-relevant edit while simulating rebuilds the bodies from current data.
    if (physicsDirty || removed)
        for (const entt::entity x : sel)
            if (reg.all_of<PhysicsBody>(x)) scene.invalidateBody(x);

    ImGui::Separator();
    if (ImGui::Button("Add Component", {-1, 0})) ImGui::OpenPopup("add");
    if (ImGui::BeginPopup("add")) { // to every selected entity that doesn't have it yet
        addItem<MeshRenderer>(reg, sel, [&] { return MeshRenderer{scene.assets().model("builtin:cube"), WHITE, {}, false}; });
        addItem<RigidBody>(reg, sel, [] { return RigidBody{}; });
        addItem<Collider>(reg, sel, [] { return Collider{}; });
        addItem<Script>(reg, sel, [] { return Script{}; });
        addItem<CameraComponent>(reg, sel, [] { return CameraComponent{}; });
        addItem<CameraArm>(reg, sel, [] { return CameraArm{}; });
        addItem<Owner>(reg, sel, [] { return Owner{}; });
        addItem<PlayerStart>(reg, sel, [] { return PlayerStart{}; });
        addItem<PlanarReflection>(reg, sel, [] { return PlanarReflection{}; });
        addItem<Streaming>(reg, sel, [] { return Streaming{}; });
        addItem<ParticleEmitter>(reg, sel, [] { return ParticleEmitter{}; });
        addItem<Light>(reg, sel, [] { return Light{}; });
        addItem<PostProcess>(reg, sel, [] { return PostProcess{}; });
        addItem<SequencePlayer>(reg, sel, [] { return SequencePlayer{}; });
        bool first = true;
        for (const game::ComponentType& type : game::registry().components()) {
            if (std::ranges::all_of(sel, [&](entt::entity x) { return type.get(reg, x) != nullptr; })) continue;
            if (std::exchange(first, false)) ImGui::SeparatorText("Game (C++)");
            if (ImGui::MenuItem(type.name.c_str()))
                for (const entt::entity x : sel)
                    if (!type.get(reg, x)) type.emplace(reg, x);
        }
        ImGui::EndPopup();
    }
}

} // namespace panels
