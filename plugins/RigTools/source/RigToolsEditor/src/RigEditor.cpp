// The Rig Editor: one window for rigging a character mesh (RigTools' auto-rigger) and trying it.
//
// Left, a preview of the mesh standing on a floor (the real renderer). Right, in tabs:
//  - Auto Rig: the eight markers (chin, groin, wrists, elbows, knees). Pick one and click the body to place it (it sits in
//    the middle of the limb under the mouse, not on its skin); Mirror copies each side to the other as you go. Guess
//    places them all from the body's proportions, so usually it's a few nudges. Rig builds the Unreal mannequin's
//    skeleton inside the body, skins it by bone heat and writes <model>_Rigged.glb (markers kept in <model>.rig.json).
//  - Try: the rigged mesh playing clips from any file on the mannequin's skeleton (the Demo dummy's by default).
//  - Import: turn a file that isn't Y-up / meters / facing +Z as it loads (<model>.import.json).
// Opened from Window > Rig Editor, or by double-clicking a .rig.json.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <memory>
#include <optional>
#include <string>

#include <imgui.h>
#include <raylib.h>
#include <raymath.h>

#include <engine/anim/Animator.hpp>
#include <engine/anim/Mannequin.hpp>
#include <engine/assets/AssetManager.hpp>
#include <engine/assets/ModelImport.hpp>
#include <engine/core/Platform.hpp>
#include <engine/plugin/Plugins.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>

#include <rigtools/AutoRig.hpp>

#include "AssetPicker.hpp"
#include "EditorExtensions.hpp"
#include "PreviewWorld.hpp"
#include "panels/Panels.hpp"

namespace rigtools_editor {

using namespace eng;
using namespace rigtools;

namespace {

constexpr const char* kPanel = "Rig Editor";
constexpr const char* kRigSuffix = ".rig.json";
constexpr ImU32 kColors[kMarkers] = {IM_COL32(255, 210, 60, 255), IM_COL32(255, 120, 200, 255), IM_COL32(80, 200, 255, 255), IM_COL32(255, 110, 80, 255),
                                     IM_COL32(80, 200, 255, 255), IM_COL32(255, 110, 80, 255),  IM_COL32(80, 200, 255, 255), IM_COL32(255, 110, 80, 255)};

struct Job {
    std::shared_ptr<anim::Skeleton> skeleton;
    Weights weights;
    double ms = 0;
};

struct Editor {
    std::string model;  // the source's key
    std::string output; // the rigged file's key
    Markers markers;
    int selected = 0;
    bool mirror = true, showBones = true, tryRigged = false;
    float stiffness = 1.0f;
    std::optional<Surface> surface;
    std::shared_ptr<anim::Skeleton> skeleton; // placed from the markers (shown), or the rigged one
    std::future<Job> job;
    std::string status;
    ModelImport import;
    bool importDirty = false;
    // Try
    std::string clips = "models/Dummy.glb", clip = "Walk";
    // Preview
    std::unique_ptr<editor::PreviewWorld> view;
    entt::entity body = entt::null;
};

Editor& state() {
    static Editor e;
    return e;
}

std::filesystem::path sidecar(AssetManager& assets, const std::string& key) {
    std::filesystem::path p = assets.path(key);
    p += kRigSuffix;
    return p;
}

std::string defaultOutput(const std::string& key) {
    const auto dot = key.rfind('.');
    return (dot == std::string::npos ? key : key.substr(0, dot)) + "_Rigged.glb";
}

const Model* sourceModel(Editor& ed, AssetManager& assets) { return ed.model.empty() ? nullptr : assets.get(assets.model(ed.model)); }

/// The preview: the source (or the rigged result, playing a clip) standing on the floor.
void stage(Editor& ed, EditorContext& ctx) {
    AssetManager& assets = ctx.scene.assets();
    ed.view = std::make_unique<editor::PreviewWorld>(ctx);
    Scene& w = ed.view->scene();
    ed.body = w.create("Body");
    const bool rigged = ed.tryRigged && !ed.output.empty() && std::filesystem::exists(assets.path(ed.output));
    auto& mr = w.registry().emplace<MeshRenderer>(ed.body);
    mr.model = assets.model(rigged ? ed.output : ed.model);
    if (rigged) {
        Animator& a = w.registry().emplace<Animator>(ed.body);
        a.clip = ed.clip, a.animations = ed.clips;
    }
    if (ed.surface) {
        const Surface& s = *ed.surface;
        w.registry().get<TransformComponent>(ed.body).position = {0, -s.min.y, 0};
        ed.view->frame({0, s.height() * 0.5f, 0}, s.height() * 0.6f);
    }
}

void openModel(Editor& ed, EditorContext& ctx, const std::string& key) {
    AssetManager& assets = ctx.scene.assets();
    ed.model = key, ed.status.clear(), ed.skeleton.reset(), ed.tryRigged = false, ed.selected = 0;
    ed.import = ModelImport::read(assets.path(key));
    const Model* m = sourceModel(ed, assets);
    ed.surface = m && m->meshCount > 0 ? std::optional(weld(*m)) : std::nullopt;
    std::string out;
    if (auto loaded = Markers::load(sidecar(assets, key), &out)) ed.markers = *loaded, ed.output = out.empty() ? defaultOutput(key) : out;
    else ed.markers = ed.surface ? guess(*ed.surface) : Markers{}, ed.output = defaultOutput(key);
    if (ed.surface && ed.markers.complete()) ed.skeleton = skeleton(*ed.surface, ed.markers);
    stage(ed, ctx);
}

void markersChanged(Editor& ed) {
    if (ed.surface && ed.markers.complete()) ed.skeleton = skeleton(*ed.surface, ed.markers);
}

/// Through the body under the mouse: the middle of the first stretch of it the ray crosses.
std::optional<Vector3> pick(Editor& ed, EditorContext& ctx, const Ray& ray) {
    const Model* m = sourceModel(ed, ctx.scene.assets());
    if (!m || !ed.view) return std::nullopt;
    auto& reg = ed.view->scene().registry();
    const Matrix world = meshMatrix(*m, reg.get<MeshRenderer>(ed.body), hierarchy::worldMatrix(reg, ed.body));
    const auto cast = [&](Ray r) {
        RayCollision best{};
        best.distance = 1e30f;
        for (int i = 0; i < m->meshCount; ++i)
            if (const RayCollision c = GetRayCollisionMesh(r, m->meshes[i], world); c.hit && c.distance < best.distance) best = c;
        return best;
    };
    const RayCollision in = cast(ray);
    if (!in.hit) return std::nullopt;
    Ray past{Vector3Add(in.point, Vector3Scale(ray.direction, 1e-3f)), ray.direction};
    const RayCollision out = cast(past);
    const Vector3 inside = out.hit && out.distance < ed.surface->height() * 0.4f ? Vector3Lerp(in.point, out.point, 0.5f) : in.point;
    return Vector3Subtract(inside, reg.get<TransformComponent>(ed.body).position); // into the model's space (it stands lifted onto the floor)
}

void place(Editor& ed, Vector3 p) {
    const auto mk = static_cast<Marker>(ed.selected);
    ed.markers.set(mk, p);
    if (ed.mirror)
        if (const auto other = mirrorOf(mk)) ed.markers.set(*other, mirrored(*ed.surface, p));
    markersChanged(ed);
    for (int k = 1; k <= kMarkers; ++k) // on to the next one still to place (placing in turn, as Mixamo does)
        if (const int next = (ed.selected + k) % kMarkers; !ed.markers.placed[static_cast<size_t>(next)]) {
            ed.selected = next;
            break;
        }
}

void startRig(Editor& ed) {
    if (!ed.surface || !ed.markers.complete() || ed.job.valid()) return;
    ed.status = "Rigging...";
    ed.job = std::async(std::launch::async, [s = *ed.surface, m = ed.markers, stiff = ed.stiffness] {
        const auto t0 = std::chrono::steady_clock::now();
        Job j;
        j.skeleton = skeleton(s, m);
        j.weights = skin(s, *j.skeleton, {.falloff = stiff});
        j.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return j;
    });
}

void finishRig(Editor& ed, EditorContext& ctx) {
    if (!ed.job.valid() || ed.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    Job j = ed.job.get();
    AssetManager& assets = ctx.scene.assets();
    const Model* m = sourceModel(ed, assets);
    if (!m || !ed.surface) return;
    const std::filesystem::path out = assets.path(ed.output);
    std::error_code ec;
    std::filesystem::create_directories(out.parent_path(), ec);
    const bool ok = anim::save(out, rigged(*m, *ed.surface, j.skeleton, j.weights, assets.path(ed.model), out.parent_path()));
    ed.markers.save(sidecar(assets, ed.model), ed.output);
    if (ok) {
        ed.skeleton = j.skeleton;
        (void)assets.replaceModel(ed.output, LoadModel(utf8(out).c_str())); // fresh if it was rigged before
        ed.tryRigged = true;
        stage(ed, ctx);
    }
    const anim::Compatibility c = anim::checkMannequin(*j.skeleton);
    ed.status = ok ? TextFormat("Rigged in %.1f s: %s (%zu points, mannequin %s)", j.ms / 1000.0, ed.output.c_str(), ed.surface->points.size(), c.compatible() ? "compatible" : "NOT compatible")
                   : "Couldn't write " + ed.output;
}

// ---- the window's halves ----

void preview(Editor& ed, EditorContext& ctx, ImVec2 size) {
    if (!ed.view) return ImGui::Dummy(size);
    Scene& w = ed.view->scene();
    const float dt = std::min(ImGui::GetIO().DeltaTime, 1.0f / 20.0f);
    anim::update(w, dt);
    const editor::PreviewWorld::View v = ed.view->draw(size);
    auto* draw = ImGui::GetWindowDrawList();
    const Vector3 lift{0, ed.surface ? -ed.surface->min.y : 0.0f, 0};
    if (v.clicked && !ed.tryRigged)
        if (const auto p = pick(ed, ctx, v.ray)) place(ed, *p);
    if (ed.showBones && ed.skeleton && !ed.tryRigged) { // the skeleton placed from the markers
        std::vector<Matrix> m(ed.skeleton->size());
        anim::modelSpace(*ed.skeleton, ed.skeleton->bind, m);
        for (size_t i = 0; i < ed.skeleton->size(); ++i) {
            const int p = ed.skeleton->parents[i];
            const std::string& name = ed.skeleton->names[i];
            if (p < 0 || !deforms(name)) continue;
            const Vector3 a = Vector3Add({m[i].m12, m[i].m13, m[i].m14}, lift), b = Vector3Add({m[static_cast<size_t>(p)].m12, m[static_cast<size_t>(p)].m13, m[static_cast<size_t>(p)].m14}, lift);
            draw->AddLine(v.onScreen(a), v.onScreen(b), IM_COL32(120, 255, 160, 200), 2.0f);
            draw->AddCircleFilled(v.onScreen(a), 2.5f, IM_COL32(120, 255, 160, 255));
        }
    }
    if (!ed.tryRigged)
        for (int i = 0; i < kMarkers; ++i) {
            if (!ed.markers.placed[static_cast<size_t>(i)]) continue;
            const ImVec2 s = v.onScreen(Vector3Add(ed.markers.at[static_cast<size_t>(i)], lift));
            draw->AddCircleFilled(s, i == ed.selected ? 7.0f : 5.0f, kColors[i]);
            draw->AddCircle(s, i == ed.selected ? 9.0f : 6.0f, IM_COL32(0, 0, 0, 200), 0, 1.5f);
        }
    ImGui::SetCursorScreenPos({v.at.x + 8, v.at.y + size.y - ImGui::GetFrameHeightWithSpacing() - 4});
    ImGui::TextDisabled(ed.tryRigged ? "The rigged mesh playing %s | drag: orbit, wheel: zoom" : "Click the body to place %s | drag: orbit, wheel: zoom",
                        ed.tryRigged ? ed.clip.c_str() : markerName(static_cast<Marker>(ed.selected)));
    ImGui::SetCursorScreenPos({v.at.x, v.at.y + size.y});
}

void autoRigTab(Editor& ed, EditorContext& ctx) {
    if (!ed.surface) return ImGui::TextDisabled("The model has no mesh to rig.");
    ImGui::TextWrapped("Place the markers (click the body; each sits in the middle of the limb under the mouse). The mesh should stand Y up, "
                       "facing +Z, arms out (A or T pose): turn it in Import if not.");
    if (ed.tryRigged && ImGui::Button("Back to the markers")) ed.tryRigged = false, stage(ed, ctx);
    for (int i = 0; i < kMarkers; ++i) {
        ImGui::PushID(i);
        ImGui::ColorButton("##c", ImGui::ColorConvertU32ToFloat4(kColors[i]), ImGuiColorEditFlags_NoTooltip, {ImGui::GetFontSize(), ImGui::GetFontSize()});
        ImGui::SameLine();
        if (ImGui::RadioButton(markerName(static_cast<Marker>(i)), ed.selected == i)) ed.selected = i, ed.tryRigged = false;
        ImGui::SameLine(ImGui::GetFontSize() * 9);
        ImGui::TextDisabled(ed.markers.placed[static_cast<size_t>(i)] ? "placed" : "-");
        ImGui::PopID();
    }
    ImGui::Checkbox("Mirror", &ed.mirror);
    ImGui::SetItemTooltip("Placing one side places the other (mirrored across the body's middle)");
    ImGui::SameLine();
    if (ImGui::Button("Guess All")) ed.markers = guess(*ed.surface), markersChanged(ed);
    ImGui::SetItemTooltip("Every marker where a humanoid of this mesh's proportions has it");
    ImGui::SameLine();
    ImGui::Checkbox("Bones", &ed.showBones);

    ImGui::SeparatorText("Rig");
    ImGui::SliderFloat("Stiffness", &ed.stiffness, 0.25f, 4.0f, "%.2f", ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("How hard each part holds to its nearest bone: higher is sharper at the joints, lower softer (bone heat)");
    char out[512];
    std::snprintf(out, sizeof out, "%s", ed.output.c_str());
    if (ImGui::InputText("Output", out, sizeof out)) ed.output = out;
    ImGui::BeginDisabled(!ed.markers.complete() || ed.job.valid());
    if (ImGui::Button(ed.job.valid() ? "Rigging..." : "Rig")) startRig(ed);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Build the mannequin's skeleton in the body, skin it and write Output (then try it)");
    if (!ed.status.empty()) ImGui::TextWrapped("%s", ed.status.c_str());
}

void tryTab(Editor& ed, EditorContext& ctx) {
    static constexpr AssetKind kModels[] = {AssetKind::Model3D};
    AssetManager& assets = ctx.scene.assets();
    const bool have = !ed.output.empty() && std::filesystem::exists(assets.path(ed.output));
    if (!have) return ImGui::TextDisabled("Rig it first (Auto Rig).");
    if (editor::assetField("Clips From", ed.clips, {.kinds = kModels, .engineContent = false}, assets)) stage(ed, ctx);
    ImGui::SetItemTooltip("A file with clips on the mannequin's skeleton (the Demo dummy's, a pack you have the rights to)");
    const auto from = anim::cached(assets, ed.clips);
    if (from && ImGui::BeginCombo("Clip", ed.clip.c_str())) {
        for (const anim::Clip& c : from->clips)
            if (ImGui::Selectable(c.name.c_str(), c.name == ed.clip)) ed.clip = c.name, ed.tryRigged = true, stage(ed, ctx);
        ImGui::EndCombo();
    }
    if (ImGui::Checkbox("Play on the rigged mesh", &ed.tryRigged)) stage(ed, ctx);
}

void importTab(Editor& ed, EditorContext& ctx) {
    ImGui::TextWrapped("How the file turns as it loads (saved beside it as .import.json). Blender's glTF export is already Y up and facing +Z "
                       "(its -Y); use this for Z-up files, 100x scale, or a character facing another way.");
    bool changed = ImGui::Checkbox("File is Z up", &ed.import.zUp);
    int turn = ed.import.turn / 90;
    if (ImGui::Combo("Turn", &turn, "0\0" "90\0" "180\0" "270\0")) ed.import.turn = turn * 90, changed = true;
    changed |= ImGui::InputFloat("Scale", &ed.import.scale, 0, 0, "%.4f") && ed.import.scale > 0;
    ImGui::SameLine();
    if (ImGui::SmallButton("cm")) ed.import.scale = 0.01f, changed = true;
    ed.importDirty |= changed;
    if (ed.importDirty && !ImGui::IsAnyItemActive()) { // applied once the edit is done (not every keystroke)
        ed.importDirty = false;
        AssetManager& assets = ctx.scene.assets();
        const std::filesystem::path file = assets.path(ed.model);
        ed.import.write(file);
        Model fresh = LoadModel(utf8(file).c_str());
        fresh.transform = MatrixMultiply(fresh.transform, ed.import.matrix());
        (void)assets.replaceModel(ed.model, fresh);
        const std::string key = ed.model;
        openModel(ed, ctx, key);
    }
}

void draw(EditorContext& ctx, bool* visible) {
    static constexpr AssetKind kModels[] = {AssetKind::Model3D};
    Editor& ed = state();
    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 64, ImGui::GetFontSize() * 36}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(kPanel, visible)) return ImGui::End();
    std::string key = ed.model;
    if (editor::assetField("Model", key, {.kinds = kModels, .engineContent = false}, ctx.scene.assets()) && !key.empty()) openModel(ed, ctx, key);
    if (ed.model.empty()) {
        ImGui::TextWrapped("Pick a character mesh (glTF) to rig.");
        return ImGui::End();
    }
    finishRig(ed, ctx);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float left = std::floor(avail.x * 0.58f);
    ImGui::BeginChild("##preview", {left, avail.y}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    preview(ed, ctx, ImGui::GetContentRegionAvail());
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##side", {0, avail.y});
    if (ImGui::BeginTabBar("##modes")) {
        if (ImGui::BeginTabItem("Auto Rig")) autoRigTab(ed, ctx), ImGui::EndTabItem();
        if (ImGui::BeginTabItem("Try")) tryTab(ed, ctx), ImGui::EndTabItem();
        if (ImGui::BeginTabItem("Import")) importTab(ed, ctx), ImGui::EndTabItem();
        ImGui::EndTabBar();
    }
    ImGui::EndChild();
    ImGui::End();
}

void open(EditorContext& ctx, const std::string& rigKey) { // "models/Hero.glb.rig.json" -> "models/Hero.glb"
    std::string key = rigKey;
    if (key.ends_with(kRigSuffix)) key.resize(key.size() - std::char_traits<char>::length(kRigSuffix));
    openModel(state(), ctx, key);
    if (ctx.openPanel) ctx.openPanel(kPanel);
}

} // namespace

struct RigToolsEditorModule final : eng::plugins::Module {
    void startup() override {
        editor::extensions::addPanel({kPanel, draw});
        editor::extensions::addAssetOpener({kRigSuffix, open});
    }
    void shutdown() override {
        editor::extensions::removeAssetOpener(kRigSuffix);
        editor::extensions::removePanel(kPanel);
        Editor& ed = state();
        if (ed.job.valid()) ed.job.wait();
        ed.view.reset();
    }
};

} // namespace rigtools_editor

ENGINE_MODULE(RigToolsEditor, rigtools_editor::RigToolsEditorModule);
