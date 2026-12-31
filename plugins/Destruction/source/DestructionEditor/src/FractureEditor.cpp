// The Fracture Editor: one window for a fracture asset (.fracture.json), everything about how a thing breaks.
//
// Left, a live preview: the asset's mesh standing on a floor in a little world of its own, drawn by the real renderer
// and broken by the real Destruction runtime (so what you see is what the game does: chunks, bits, dust, settling).
// Drag to orbit, wheel to zoom, click the mesh to set where it's hit; Smash hits it there, Shatter blows it all apart,
// Explode spreads the pieces, Reset puts it back. Right, the asset: source model, pattern (Wood / Stone / Glass /
// Brick), pieces, seed, grain, inside colour, and its dust: a cloud effect whose values you tune right here (live
// in the preview), saved to that cloud file or to a copy of its own. Opened by double-clicking a .fracture.json, or from
// Fracture mode.
#include "FractureEditor.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>

#include <imgui.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/project/Project.hpp>
#include <engine/render/MaterialLibrary.hpp>
#include <engine/render/RenderPipeline.hpp>
#include <engine/scene/Cloud.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Particles.hpp>
#include <engine/scene/Scene.hpp>

#include <destruction/Destruction.hpp>

#include "AssetPicker.hpp"
#include "FieldInspector.hpp"
#include "RenderImage.hpp"
#include "panels/Panels.hpp"

#include <raymath.h>

namespace destruction_editor {

using namespace eng;

namespace {

constexpr const char* kDraft = "fracture-editor-draft";

struct Editor {
    std::string key; // the asset open (empty: none)
    FractureAsset asset;
    bool dirty = false;
    std::string status;
    // The dust: the cloud effect it puffs (its file, or the project's / engine's), edited here.
    std::string cloudKey;
    CloudEffect cloud;
    bool cloudDirty = false;
    // The preview: a little world of its own.
    std::unique_ptr<Scene> world;
    std::unique_ptr<RenderPipeline> pipeline;
    entt::entity whole = entt::null;
    std::vector<entt::entity> spread; // Explode's pieces
    std::shared_ptr<const BuiltFracture> built;
    bool rebuild = true;
    double cutMs = 0.0;
    float yaw = 0.7f, pitch = 0.35f, distance = 3.0f;
    Vector3 focus{};
    Vector3 impact{};
    bool hasImpact = false;
    float explode = 0.0f, impactScale = 4.0f, strength = 150.0f, spreadSetting = 0.35f;
    bool anchored = false, broken = false;
    float split = 0.55f; // preview's share of the width
};

Editor& state() {
    static Editor e;
    return e;
}

std::string siblingCloud(std::string_view fractureKey) { // "fracture/Crate.fracture.json" -> "fracture/Crate.cloud.json"
    std::string k(fractureKey);
    if (k.ends_with(FractureAsset::kExtension)) k.resize(k.size() - std::char_traits<char>::length(FractureAsset::kExtension));
    return k + CloudEffect::kExtension;
}

/// The dust it puffs now: its own cloud file, else the project's dust setting, else the engine's.
void loadCloud(Editor& ed, EditorContext& ctx) {
    std::string key = ed.asset.effect.ends_with(CloudEffect::kExtension) ? ed.asset.effect : std::string();
    if (key.empty() && ctx.projectSettings)
        if (const auto it = ctx.projectSettings->plugins.find("Destruction"); it != ctx.projectSettings->plugins.end())
            key = DebrisSettings::fromJson(it->second).dust;
    if (key.empty()) key = "engine:effects/Dust.cloud.json";
    ed.cloudKey = key;
    ed.cloud = clouds::get(ctx.scene.assets(), key).value_or(CloudEffect{});
    ed.cloudDirty = false;
}

DestructionSubsystem* runtime(Editor& ed) { return ed.world ? ed.world->subsystem<DestructionSubsystem>() : nullptr; }

/// The preview world: a floor, and the whole standing on it as a Destructible of the draft.
void stage(Editor& ed, EditorContext& ctx) {
    ed.world = std::make_unique<Scene>(ctx.scene.assets());
    Scene& w = *ed.world;
    auto& reg = w.registry();
    const entt::entity floor = w.create("Floor");
    reg.get<TransformComponent>(floor).position = {0, -0.5f, 0};
    reg.get<TransformComponent>(floor).scale = {40, 1, 40};
    reg.emplace<MeshRenderer>(floor).model = ctx.scene.assets().model("builtin:cube");
    reg.get<MeshRenderer>(floor).tint = {150, 150, 146, 255};
    reg.emplace<Collider>(floor);
    reg.emplace<RigidBody>(floor).type = BodyType::Static;
    ed.whole = w.create("Whole");
    reg.emplace<MeshRenderer>(ed.whole).model = ctx.scene.assets().model(ed.asset.model);
    reg.emplace<Collider>(ed.whole).shape = ColliderShape::Hull;
    reg.emplace<RigidBody>(ed.whole).type = BodyType::Static;
    reg.get<RigidBody>(ed.whole).density = 1500.0f;
    reg.emplace<Destructible>(ed.whole);
    ProjectSettings settings = ctx.projectSettings ? *ctx.projectSettings : ProjectSettings{};
    if (DestructionSubsystem* sub = runtime(ed)) sub->configure(settings);
    if (!ed.pipeline && ctx.materials) ed.pipeline = std::make_unique<RenderPipeline>(*ctx.materials), ed.pipeline->configure(settings);
    w.setSimulating(true);
    ed.broken = false;
}

void clearSpread(Editor& ed) {
    if (!ed.world) return;
    for (const entt::entity e : ed.spread)
        if (ed.world->registry().valid(e)) ed.world->destroy(e);
    ed.spread.clear();
}

/// Cuts the draft again and puts the whole back on the floor, its bottom on the ground.
void recut(Editor& ed, EditorContext& ctx) {
    ed.rebuild = false;
    if (!ed.world) stage(ed, ctx);
    Scene& w = *ed.world;
    auto& reg = w.registry();
    w.setSimulating(false); // the pieces go, the whole comes back
    clearSpread(ed);
    reg.remove<Hidden>(ed.whole);
    DestructionSubsystem* sub = runtime(ed);
    const Model* model = ctx.scene.assets().get(ctx.scene.assets().model(ed.asset.model));
    if (!sub || !model || model->meshCount == 0) {
        ed.built.reset();
        ed.status = "Can't read the model " + ed.asset.model;
        return w.setSimulating(true);
    }
    const auto t0 = std::chrono::steady_clock::now();
    ed.built = sub->library().buildFrom(kDraft, ed.asset, fracture::fromModel(*model));
    ed.cutMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    auto& mr = reg.get<MeshRenderer>(ed.whole);
    mr.model = ctx.scene.assets().model(ed.asset.model);
    auto& t = reg.get<TransformComponent>(ed.whole);
    t.scale = ed.asset.scale, t.rotation = QuaternionIdentity();
    if (ed.built) {
        const Vector3 lo = Vector3Multiply(ed.built->geometry.min, ed.asset.scale), hi = Vector3Multiply(ed.built->geometry.max, ed.asset.scale);
        t.position = {0, -lo.y, 0};
        ed.focus = {0, (hi.y - lo.y) * 0.5f, 0};
        ed.distance = std::clamp(Vector3Distance(lo, hi) * 1.6f, 1.0f, 60.0f);
    }
    auto& d = reg.get<Destructible>(ed.whole);
    d.asset = kDraft, d.strength = ed.strength, d.spread = ed.spreadSetting, d.anchor = ed.anchored ? Destructible::Anchor::Ground : Destructible::Anchor::None;
    d.effect.clear();
    w.invalidateBody(ed.whole); // its collider fits the new size
    w.setSimulating(true);
    ed.broken = false;
}

/// Explode: the pieces apart around the middle, still (no physics), the whole hidden.
void showSpread(Editor& ed) {
    if (!ed.world || !ed.built || ed.broken) return;
    Scene& w = *ed.world;
    auto& reg = w.registry();
    if (ed.explode <= 0.0f) {
        clearSpread(ed);
        reg.remove<Hidden>(ed.whole);
        return;
    }
    reg.emplace_or_replace<Hidden>(ed.whole);
    const auto& pieces = ed.built->geometry.pieces;
    if (ed.spread.size() != pieces.size()) {
        clearSpread(ed);
        for (size_t i = 0; i < pieces.size(); ++i) {
            const entt::entity p = w.create("Piece");
            reg.emplace<Transient>(p);
            MeshRenderer mr = reg.get<MeshRenderer>(ed.whole);
            mr.model = ed.built->models[i];
            reg.emplace<MeshRenderer>(p, mr);
            ed.spread.push_back(p);
        }
    }
    const auto& whole = reg.get<TransformComponent>(ed.whole);
    const Vector3 mid = Vector3Scale(Vector3Add(ed.built->geometry.min, ed.built->geometry.max), 0.5f);
    for (size_t i = 0; i < pieces.size(); ++i) {
        auto& t = reg.get<TransformComponent>(ed.spread[i]);
        t.scale = whole.scale, t.rotation = whole.rotation;
        const Vector3 out = Vector3Multiply(Vector3Scale(Vector3Subtract(pieces[i].center, mid), ed.explode * 1.2f), whole.scale);
        t.position = Vector3Add(whole.position, out);
    }
}

void hit(Editor& ed, bool shatter) {
    DestructionSubsystem* sub = runtime(ed);
    if (!sub || !ed.built) return;
    if (ed.broken) { // again from whole
        ed.world->setSimulating(false);
        ed.world->setSimulating(true);
    }
    clearSpread(ed);
    auto& reg = ed.world->registry();
    reg.remove<Hidden>(ed.whole);
    ed.explode = 0.0f;
    ed.world->fixedUpdate(1.0f / 60.0f); // its body, its hits on
    const auto& t = reg.get<TransformComponent>(ed.whole);
    const Vector3 local = ed.hasImpact ? ed.impact : Vector3{ed.built->geometry.max.x, (ed.built->geometry.min.y + ed.built->geometry.max.y) * 0.5f, 0};
    const Vector3 at = Vector3Add(t.position, Vector3Multiply(local, t.scale));
    sub->setDustOverride(ed.cloud);
    ed.broken = sub->damage(ed.whole, at, shatter ? ed.strength * 1000.0f : ed.strength * ed.impactScale);
}

bool save(Editor& ed, EditorContext& ctx) {
    bool ok = true;
    if (ed.cloudDirty) {
        if (ed.cloudKey.starts_with("engine:")) { // the engine's is shared: this asset gets a copy of its own
            ed.cloudKey = siblingCloud(ed.key);
            ed.asset.effect = ed.cloudKey;
        }
        ok &= ed.cloud.save(ctx.scene.assets().path(ed.cloudKey));
        ed.cloudDirty = !ok;
    }
    ok &= ed.asset.save(ctx.scene.assets().path(ed.key));
    if (ok) {
        ed.dirty = false;
        if (DestructionSubsystem* sub = ctx.scene.subsystem<DestructionSubsystem>()) sub->library().forget(ed.key); // the level's copy is cut again
    }
    ed.status = ok ? "Saved " + ed.key : "Couldn't save " + ed.key;
    return ok;
}

// ---- the window's halves ----

void preview(Editor& ed, EditorContext& ctx, ImVec2 size) {
    if (!ed.world || !ed.pipeline || size.x < 16 || size.y < 16) return ImGui::Dummy(size);
    ed.world->fixedUpdate(std::min(ImGui::GetIO().DeltaTime, 1.0f / 30.0f));
    const Vector3 eye = Vector3Add(ed.focus, Vector3Scale({std::cos(ed.pitch) * std::sin(ed.yaw), std::sin(ed.pitch), std::cos(ed.pitch) * std::cos(ed.yaw)}, ed.distance));
    const Camera3D cam{eye, ed.focus, {0, 1, 0}, 50.0f, CAMERA_PERSPECTIVE};
    const int w = static_cast<int>(size.x), h = static_cast<int>(size.y);
    const Texture2D& tex = ed.pipeline->render(*ed.world, 1.0f, cam, w, h);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    renderImage(tex, size);
    // Orbit (drag), zoom (wheel), click: where it's hit.
    const bool hovered = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();
    if (hovered && (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f) || ImGui::IsMouseDragging(ImGuiMouseButton_Right, 1.0f))) {
        ed.yaw -= io.MouseDelta.x * 0.01f;
        ed.pitch = std::clamp(ed.pitch + io.MouseDelta.y * 0.01f, -0.2f, 1.45f);
    }
    if (hovered && io.MouseWheel != 0.0f) ed.distance = std::clamp(ed.distance * std::pow(0.88f, io.MouseWheel), 0.3f, 80.0f);
    if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < 9.0f && !ed.broken) {
        const Ray ray = GetScreenToWorldRayEx({io.MousePos.x - at.x, io.MousePos.y - at.y}, cam, w, h);
        const auto& reg = ed.world->registry();
        if (const auto hitAt = ed.world->physics().raycast({ray.position.x, ray.position.y, ray.position.z},
                                                           {ray.direction.x * 200, ray.direction.y * 200, ray.direction.z * 200});
            hitAt && static_cast<entt::entity>(hitAt->userData) == ed.whole) {
            const auto& t = reg.get<TransformComponent>(ed.whole);
            ed.impact = Vector3Divide(Vector3Subtract({hitAt->point.x, hitAt->point.y, hitAt->point.z}, t.position), t.scale), ed.hasImpact = true;
            if (ed.asset.settings.pattern == fracture::Pattern::Radial) ed.asset.settings.origin = ed.impact, ed.dirty = ed.rebuild = true;
        }
    }
    if (ed.hasImpact && !ed.broken) { // the red dot, drawn over the picture
        const auto& t = ed.world->registry().get<TransformComponent>(ed.whole);
        const Vector2 s = GetWorldToScreenEx(Vector3Add(t.position, Vector3Multiply(ed.impact, t.scale)), cam, w, h);
        ImGui::GetWindowDrawList()->AddCircleFilled({at.x + s.x, at.y + s.y}, 5.0f, IM_COL32(255, 70, 50, 255));
    }
    // The toolbar over its top.
    ImGui::SetCursorScreenPos({at.x + 8, at.y + 8});
    if (ImGui::Button("Smash")) hit(ed, false);
    ImGui::SetItemTooltip("Hit it where you clicked (red), Impact times its Strength: what's near comes loose, the rest holds in chunks");
    ImGui::SameLine();
    if (ImGui::Button("Shatter")) hit(ed, true);
    ImGui::SetItemTooltip("All of it apart");
    ImGui::SameLine();
    if (ImGui::Button("Reset")) ed.explode = 0.0f, ed.rebuild = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
    if (ImGui::SliderFloat("##explode", &ed.explode, 0.0f, 1.0f, "Explode %.2f")) showSpread(ed);
    ImGui::SetCursorScreenPos({at.x + 8, at.y + size.y - ImGui::GetFrameHeightWithSpacing() - 4});
    if (ed.built)
        ImGui::TextDisabled("%zu pieces, %zu bonds, cut in %.0f ms | drag: orbit, wheel: zoom, click: where it's hit", ed.built->count(),
                            ed.built->geometry.bonds.size(), ed.cutMs);
    ImGui::SetCursorScreenPos({at.x, at.y + size.y});
    (void)ctx;
}

void properties(Editor& ed, EditorContext& ctx) {
    static constexpr AssetKind kModels[] = {AssetKind::Model3D};
    static constexpr AssetKind kOther[] = {AssetKind::Other};
    auto& s = ed.asset.settings;
    const auto recut = [&] { ed.dirty = ed.rebuild = true; };
    const auto onRelease = [&] { if (ImGui::IsItemDeactivatedAfterEdit()) recut(); };
    ImGui::TextUnformatted(ed.key.c_str());
    ImGui::SameLine();
    editor::browseButton(ed.key);

    ImGui::SeparatorText("Source");
    if (editor::assetField("Model", ed.asset.model, {.kinds = kModels, .engineContent = true}, ctx.scene.assets())) recut();
    float sc[3] = {ed.asset.scale.x, ed.asset.scale.y, ed.asset.scale.z};
    if (ImGui::DragFloat3("Cut at Size", sc, 0.01f, 0.01f, 100.0f, "%.2f")) ed.asset.scale = {sc[0], sc[1], sc[2]};
    onRelease();
    ImGui::SetItemTooltip("Cut as if the model were scaled this much (match the entity's scale: a 4 x 2 m wall of a unit cube gets bricks)");

    ImGui::SeparatorText("Pattern");
    for (int i = 0; i < 4; ++i) {
        if (i) ImGui::SameLine();
        if (ImGui::Button(kFracturePresets[i], {ImGui::GetFontSize() * 4.2f, 0})) {
            const std::string keep = ed.asset.effect;
            ed.asset.applyPreset(kFracturePresets[i]);
            if (keep.ends_with(CloudEffect::kExtension)) ed.asset.effect = keep;
            recut();
        }
    }
    int pattern = static_cast<int>(s.pattern);
    if (ImGui::Combo("Cells", &pattern, "Uniform (stone)\0Splinters (wood)\0Radial (glass)\0Bricks\0")) s.pattern = static_cast<fracture::Pattern>(pattern), recut();
    ImGui::SliderInt("Pieces", &s.pieces, 2, 128), onRelease();
    int seed = static_cast<int>(s.seed);
    if (ImGui::InputInt("Seed", &seed)) s.seed = static_cast<uint32_t>(std::max(seed, 0)), recut();
    ImGui::SameLine();
    if (ImGui::SmallButton("Reseed")) s.seed = static_cast<uint32_t>(GetRandomValue(1, 1 << 30)), recut();
    ImGui::BeginDisabled(s.pattern != fracture::Pattern::Splinters && s.pattern != fracture::Pattern::Bricks);
    ImGui::SliderFloat("Grain", &s.grain, 1.0f, 12.0f, "%.1f"), onRelease();
    ImGui::SetItemTooltip("Splinters: how much longer than wide; Bricks: their length to height");
    ImGui::EndDisabled();
    float inside[3] = {ed.asset.inside.r / 255.0f, ed.asset.inside.g / 255.0f, ed.asset.inside.b / 255.0f};
    if (ImGui::ColorEdit3("Inside", inside, ImGuiColorEditFlags_NoInputs))
        ed.asset.inside = {static_cast<unsigned char>(inside[0] * 255), static_cast<unsigned char>(inside[1] * 255), static_cast<unsigned char>(inside[2] * 255), 255};
    onRelease();
    ImGui::SetItemTooltip("The cut faces' colour (materials that use vertex colour show it; the dust takes it, greyed)");

    ImGui::SeparatorText("Dust");
    std::string own = ed.asset.effect.ends_with(CloudEffect::kExtension) ? ed.asset.effect : std::string();
    if (editor::assetField("Cloud Effect", own, {.kinds = kOther, .none = "The project's dust", .suffix = CloudEffect::kExtension}, ctx.scene.assets())) {
        ed.asset.effect = own.empty() ? "Dust" : own, ed.dirty = true;
        loadCloud(ed, ctx);
    }
    ImGui::SetItemTooltip("What it puffs when it breaks: its own cloud effect, or the project's dust (Project Settings > Destruction)");
    ImGui::TextDisabled("Editing %s%s", ed.cloudKey.c_str(), ed.cloudKey.starts_with("engine:") ? " (Save makes this asset its own copy)" : "");
    eng::game::ComponentType type{"CloudEffect", nullptr, nullptr, nullptr, [](void* c, eng::Fields& f) { static_cast<CloudEffect*>(c)->fields(f); }};
    if (editor::drawFields(type, &ed.cloud, ctx.scene)) ed.cloudDirty = ed.dirty = true;
    if (ImGui::Button("Puff")) {
        Scene& w = *ed.world;
        w.puff(ed.cloud, ed.focus);
    }
    ImGui::SetItemTooltip("Just the dust, in the middle of the preview");

    ImGui::SeparatorText("Try it with");
    ImGui::SliderFloat("Strength", &ed.strength, 1.0f, 5000.0f, "%.0f J", ImGuiSliderFlags_Logarithmic), onRelease();
    ImGui::SetItemTooltip("Its Destructible's Strength in the level (here only for the preview: each entity sets its own)");
    ImGui::SliderFloat("Spread", &ed.spreadSetting, 0.0f, 1.0f), onRelease();
    ImGui::SliderFloat("Impact", &ed.impactScale, 1.0f, 20.0f, "x%.1f strength");
    if (ImGui::Checkbox("Anchored to the Ground", &ed.anchored)) recut();
    ImGui::SetItemTooltip("As a wall: the bottom row holds on");

    ImGui::Separator();
    ImGui::BeginDisabled(!ed.dirty);
    if (ImGui::Button("Save")) (void)save(ed, ctx);
    ImGui::SameLine();
    if (ImGui::Button("Revert")) {
        if (auto a = FractureAsset::load(ctx.scene.assets().path(ed.key))) ed.asset = *a;
        loadCloud(ed, ctx);
        ed.dirty = false, ed.rebuild = true;
    }
    ImGui::EndDisabled();
    if (!ed.status.empty()) ImGui::TextDisabled("%s", ed.status.c_str());
}

} // namespace

void open(EditorContext& ctx, const std::string& key) {
    Editor& ed = state();
    auto loaded = FractureAsset::load(ctx.scene.assets().path(key));
    if (!loaded) {
        ed.status = "Couldn't read " + key;
        return;
    }
    ed.key = key, ed.asset = *loaded, ed.dirty = false, ed.status.clear(), ed.hasImpact = false, ed.explode = 0.0f, ed.rebuild = true;
    loadCloud(ed, ctx);
    if (ctx.openPanel) ctx.openPanel(kPanel);
}

void draw(EditorContext& ctx, bool* visible) {
    Editor& ed = state();
    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 60, ImGui::GetFontSize() * 34}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kPanel, visible)) return ImGui::End();
    if (ed.key.empty()) {
        ImGui::TextWrapped("Double-click a fracture asset (.fracture.json) in the Content Browser, or use Fracture mode (Shift+6) on a mesh "
                           "and its Edit button.");
        return ImGui::End();
    }
    if (ed.rebuild) recut(ed, ctx);
    if (ed.dirty) ImGui::TextColored({1.0f, 0.75f, 0.3f, 1.0f}, "unsaved changes");
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float left = std::floor(avail.x * ed.split);
    ImGui::BeginChild("##preview", {left, avail.y}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    preview(ed, ctx, ImGui::GetContentRegionAvail());
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##asset", {0, avail.y});
    properties(ed, ctx);
    ImGui::EndChild();
    ImGui::End();
}

void close() {
    Editor& ed = state();
    ed.pipeline.reset(), ed.world.reset(), ed.built.reset(), ed.spread.clear();
}

} // namespace destruction_editor
