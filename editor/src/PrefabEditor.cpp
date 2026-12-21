#include "PrefabEditor.hpp"
#include <engine/core/Platform.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

#include <imgui.h>
#include <ImGuizmo.h>
#include <raymath.h>
#include <rlImGui.h>

#include <engine/core/Profiler.hpp>
#include <engine/assets/AssetManager.hpp>
#include <engine/render/MaterialLibrary.hpp>
#include <engine/render/SceneRenderer.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/scene/SceneSerializer.hpp>
#include <engine/script/ScriptSystem.hpp>

#include "AssetPicker.hpp"
#include "EditActions.hpp"
#include "RenderImage.hpp"
#include "ViewportTools.hpp"
#include "panels/Panels.hpp"

namespace fs = std::filesystem;
using namespace eng;

PrefabEditor::PrefabEditor(AssetManager& assets, MaterialLibrary& materials, Input& input, AudioEngine& audio, std::function<void()> allowInput)
    : assets_(assets), materials_(materials), input_(input), audio_(audio), allowInput_(std::move(allowInput)), gizmoOp_(ImGuizmo::TRANSLATE) {}

PrefabEditor::~PrefabEditor() {
    if (target_.id) UnloadRenderTexture(target_);
}

bool PrefabEditor::hasUnsaved() const { return actions_ && actions_->dirty(); }

void PrefabEditor::open(const fs::path& file) {
    if (file == file_ && scene_) return;
    if (hasUnsaved()) {
        pending_ = file;
        askSwitch_ = true;
        return;
    }
    load(file);
}

void PrefabEditor::setLighting(LightingSettings lighting) {
    lighting.shadows.resolution = std::min(lighting.shadows.resolution, 1024);
    lighting.shadows.cascades = std::min(lighting.shadows.cascades, 2);
    lighting.shadows.distance = std::min(lighting.shadows.distance, 30.0f);
    lighting.gi.enabled = false; // a small preview: not worth a probe grid
    lighting_ = lighting;
    if (renderer_) renderer_->setLighting(lighting_);
}

void PrefabEditor::close() {
    actions_.reset();
    ctx_.reset();
    renderer_.reset();
    scripts_.reset();
    scene_.reset();
    file_.clear();
    root_ = entt::null;
}

void PrefabEditor::load(const fs::path& file) {
    close();
    std::ifstream in(file, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    auto scene = std::make_unique<Scene>(assets_);
    try {
        root_ = scene_io::instantiate(*scene, ss.str());
    } catch (const std::exception& ex) {
        status_ = std::string("Can't open: ") + ex.what();
        return;
    }
    scene_ = std::move(scene);
    // Its own script system: validating prefab scripts must not rebind the level's entity names.
    scripts_ = std::make_unique<ScriptSystem>(assets_.root(), input_, audio_);
    ctx_ = std::make_unique<EditorContext>(EditorContext{*scene_, *scripts_, {}, entt::null, file.parent_path(), nullptr, {}, {}, {}, {}, nullptr, {}, {}, {}, {}, {}, {}, entt::null, {}, {}, {}});
    ctx_->selection.set(root_);
    actions_ = std::make_unique<EditActions>(*ctx_);
    ctx_->actions = actions_.get();
    actions_->reset(true);
    renderer_ = std::make_unique<SceneRenderer>(materials_);
    renderer_->setLighting(lighting_);
    scripts_->validate(*scene_);
    file_ = file;
    status_.clear();
    needsFrame_ = true;
    const auto pose = hierarchy::worldPose(scene_->registry(), root_);
    camera_.focus(pose.position, std::max(1.0f, Vector3Length(pose.scale)));
}

entt::entity PrefabEditor::root() {
    auto& reg = scene_->registry();
    if (reg.valid(root_) && hierarchy::parentOf(reg, root_) == entt::null) return root_;
    root_ = entt::null; // deleted or attached under something: the first top-level entity takes over
    for (auto [e, tag] : reg.view<const Tag>().each())
        if (hierarchy::parentOf(reg, e) == entt::null && (root_ == entt::null || entt::to_integral(e) < entt::to_integral(root_))) root_ = e;
    return root_;
}

bool PrefabEditor::save() {
    if (!scene_) return false;
    auto& reg = scene_->registry();
    const entt::entity r = root();
    if (r == entt::null) {
        status_ = "Nothing to save: the prefab is empty";
        return false;
    }
    // A prefab has one root: anything created at the top level is attached to it.
    std::vector<entt::entity> loose;
    for (auto [e, tag] : reg.view<const Tag>().each())
        if (e != r && hierarchy::parentOf(reg, e) == entt::null) loose.push_back(e);
    for (const entt::entity e : loose) hierarchy::attach(reg, e, r);
    if (!loose.empty()) actions_->commit();

    if (!scene_io::savePrefab(*scene_, r, file_)) {
        status_ = "Couldn't write " + file_.filename().string();
        return false;
    }
    actions_->markSaved();
    status_ = "Saved";
    TraceLog(LOG_INFO, "EDITOR: saved prefab %s", eng::utf8(file_).c_str());
    return true;
}

void PrefabEditor::render() {
    ENG_PROFILE_GPU("Prefab Viewport");
    if (width_ <= 0 || height_ <= 0) return;
    if (target_.texture.width != width_ || target_.texture.height != height_) {
        if (target_.id) UnloadRenderTexture(target_);
        target_ = LoadRenderTexture(width_, height_);
    }
    const Camera3D& cam = camera_.camera();
    renderer_->prepare(*scene_, 1.0f, cam, static_cast<float>(width_) / static_cast<float>(height_));
    BeginTextureMode(target_);
    ClearBackground(scene_->world().background);
    BeginMode3D(cam);
    renderer_->draw(*scene_, cam);
    DrawGrid(20, 0.5f);
    viewport::drawHelpers(*scene_, ctx_->selection);
    EndMode3D();
    EndTextureMode();
    needsFrame_ = false;
}

void PrefabEditor::drawToolbar() {
    if (ImGui::Button("Save")) save();
    ImGui::SetItemTooltip("Ctrl+S while this window is focused");
    ImGui::SameLine();
    if (ImGui::Button("Revert")) load(file_);
    ImGui::SameLine();
    ImGui::BeginDisabled(!actions_->canUndo());
    if (ImGui::Button("Undo")) actions_->undo();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!actions_->canRedo());
    if (ImGui::Button("Redo")) actions_->redo();
    ImGui::EndDisabled();
    ImGui::SameLine();
    for (const auto& [op, label] : {std::pair{ImGuizmo::TRANSLATE, "Move"}, {ImGuizmo::ROTATE, "Rotate"}, {ImGuizmo::SCALE, "Scale"}}) {
        if (ImGui::RadioButton(label, gizmoOp_ == op)) gizmoOp_ = op;
        ImGui::SameLine();
    }
    editor::browseButton(eng::utf8(file_), "##browsePrefab");
    if (editor::browseKeyPressed()) editor::browseTo(eng::utf8(file_));
    ImGui::SameLine();
    ImGui::TextDisabled("%s%s  %s", eng::utf8(file_.filename()).c_str(), hasUnsaved() ? " *" : "", status_.c_str());
}

void PrefabEditor::drawViewport() {
    const ImVec2 size = ImGui::GetContentRegionAvail();
    width_ = static_cast<int>(size.x);
    height_ = static_cast<int>(size.y);
    if (width_ <= 0 || height_ <= 0) return;
    // Only spend GPU time while someone is looking (focused/hovered), or once after opening/resizing.
    const bool resized = target_.texture.width != width_ || target_.texture.height != height_;
    if (focused_ || hovered_ || needsFrame_ || resized) render();
    if (!target_.id) return;

    renderImage(target_.texture, {static_cast<float>(width_), static_cast<float>(height_)});
    const ImVec2 min = ImGui::GetItemRectMin();
    hovered_ = ImGui::IsItemHovered();
    if (!focused_ && !hovered_) {
        ImGui::GetWindowDrawList()->AddText({min.x + 8, min.y + 6}, IM_COL32(200, 200, 200, 160), "Paused: hover or click to edit");
        return;
    }
    viewport::gizmo(*scene_, ctx_->selection, camera_.camera(), {min.x, min.y}, {size.x, size.y}, {gizmoOp_, false, false}, this,
                    [this] { if (ImGui::GetIO().KeyAlt) actions_->duplicate(false); });
    boxSelecting_ = picker_.update(*scene_, ctx_->selection, camera_.camera(), {min.x, min.y}, {size.x, size.y}, hovered_);
    gizmoHot_ = ImGuizmo::IsOver() || ImGuizmo::IsUsing();
    if (hovered_ || camera_.capturingMouse()) {
        if (allowInput_) allowInput_();
        ImGui::SetNextFrameWantCaptureKeyboard(false); // WASD flies the camera, not ImGui navigation
    }
}

void PrefabEditor::shortcuts() {
    if (!focused_ || ImGui::GetIO().WantTextInput) return;
    const bool ctrl = viewport::ctrlDown();
    if (ctrl && IsKeyPressed(KEY_S)) save();
    if (ctrl && IsKeyPressed(KEY_Z)) viewport::shiftDown() ? actions_->redo() : actions_->undo();
    if (ctrl && IsKeyPressed(KEY_Y)) actions_->redo();
    if (ctrl && IsKeyPressed(KEY_C)) actions_->copy();
    if (ctrl && IsKeyPressed(KEY_V)) actions_->paste();
    if (ctrl && IsKeyPressed(KEY_D)) actions_->duplicate();
    if (IsKeyPressed(KEY_DELETE)) actions_->remove();
    if (IsKeyPressed(KEY_ESCAPE)) ctx_->selection.clear();
    if (ctrl && IsKeyPressed(KEY_G)) actions_->group();
    if (IsKeyPressed(KEY_END) && viewport::dropToSurface(*scene_, ctx_->selection) > 0) actions_->commit();
    if (IsKeyPressed(KEY_F2) && ctx_->selection.size() == 1) ctx_->renaming = ctx_->selection.primary();
    if (!hovered_ || camera_.capturingMouse() || ctrl) return;
    if (IsKeyPressed(KEY_W)) gizmoOp_ = ImGuizmo::TRANSLATE;
    if (IsKeyPressed(KEY_E)) gizmoOp_ = ImGuizmo::ROTATE;
    if (IsKeyPressed(KEY_R)) gizmoOp_ = ImGuizmo::SCALE;
    if (IsKeyPressed(KEY_F) && scene_->registry().valid(ctx_->selection.primary())) {
        const auto pose = hierarchy::worldPose(scene_->registry(), ctx_->selection.primary());
        camera_.focus(pose.position, Vector3Length(pose.scale) * 0.5f);
    }
}

void PrefabEditor::prompt() {
    if (askSwitch_) {
        ImGui::OpenPopup("Unsaved Prefab");
        askSwitch_ = false;
    }
    if (!ImGui::BeginPopupModal("Unsaved Prefab", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::Text("Save changes to %s?", eng::utf8(file_.filename()).c_str());
    const auto next = [&] {
        ImGui::CloseCurrentPopup();
        load(std::exchange(pending_, {}));
    };
    if (ImGui::Button("Save") && save()) next();
    ImGui::SameLine();
    if (ImGui::Button("Don't Save")) next();
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        pending_.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void PrefabEditor::draw(EditorContext& main, bool* visible) {
    focused_ = false;
    if (!*visible) return;
    const std::string title = (scene_ ? "Prefab: " + file_.filename().string() + (hasUnsaved() ? " *" : "") : std::string("Prefab Editor")) +
                              "###PrefabEditor";
    if (!ImGui::Begin(title.c_str(), visible)) {
        prompt();
        return ImGui::End();
    }
    focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (!scene_) {
        ImGui::TextDisabled("%s", status_.empty() ? "Double-click a prefab in the Content Browser to edit it here." : status_.c_str());
        prompt();
        return ImGui::End();
    }
    // Borrow the level editor's ways of opening things.
    ctx_->openCode = main.openCode;
    ctx_->editMaterial = main.editMaterial;
    ctx_->openPrefab = main.openPrefab;
    ctx_->materials = main.materials;

    camera_.update(hovered_ && !gizmoHot_ && !boxSelecting_, GetFrameTime());
    drawToolbar();
    if (ImGui::BeginTable("##prefab", 3, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
        ImGui::TableSetupColumn("tree", ImGuiTableColumnFlags_WidthFixed, 180.0f);
        ImGui::TableSetupColumn("view", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("details", ImGuiTableColumnFlags_WidthFixed, 300.0f);
        ImGui::TableNextColumn();
        if (ImGui::BeginChild("##tree")) panels::hierarchyContents(*ctx_);
        ImGui::EndChild();
        ImGui::TableNextColumn();
        if (ImGui::BeginChild("##view", {}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) drawViewport();
        ImGui::EndChild();
        ImGui::TableNextColumn();
        if (ImGui::BeginChild("##details")) panels::inspectorContents(*ctx_);
        ImGui::EndChild();
        ImGui::EndTable();
    }
    shortcuts();
    // An edit is done when the mouse or Enter/Tab is released: one undo step (prefab history only).
    if (focused_ && (ImGui::IsMouseReleased(ImGuiMouseButton_Left) || ImGui::IsKeyReleased(ImGuiKey_Enter) || ImGui::IsKeyReleased(ImGuiKey_Tab)))
        actions_->commit();
    prompt();
    ImGui::End();
}
