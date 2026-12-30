#include "CloudPanel.hpp"

#include <imgui.h>
#include <raymath.h>

#include <engine/scene/Scene.hpp>

#include "AssetPicker.hpp"
#include "FieldInspector.hpp"
#include "panels/Panels.hpp"

void CloudPanel::open(std::string key) {
    key_ = std::move(key);
    open_ = focus_ = true, dirty_ = false, status_.clear();
}

void CloudPanel::puff(EditorContext& ctx, const Camera3D& view) {
    const Vector3 ahead = Vector3Normalize(Vector3Subtract(view.target, view.position));
    ctx.scene.puff(effect_, Vector3Add(view.position, Vector3Scale(ahead, 4.0f + effect_.radius)));
}

void CloudPanel::draw(EditorContext& ctx, const Camera3D& view) {
    if (!open_) return;
    if (focus_) ImGui::SetNextWindowFocus();
    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 24, ImGui::GetFontSize() * 30}, ImGuiCond_FirstUseEver);
    const bool shown = ImGui::Begin("Cloud Effect###CloudEffect", &open_);
    if (focus_ || (shown && effect_.rate <= 0.0f)) { // (re)read the file when opened
        if (auto e = eng::CloudEffect::load(ctx.scene.assets().path(key_))) effect_ = *e;
        else status_ = "Couldn't read " + key_;
        focus_ = false;
    }
    if (!shown) return ImGui::End();
    ImGui::TextUnformatted(key_.c_str());
    ImGui::SameLine();
    editor::browseButton(key_);
    ImGui::Separator();
    eng::game::ComponentType type{"CloudEffect", nullptr, nullptr, nullptr, [](void* c, eng::Fields& f) { static_cast<eng::CloudEffect*>(c)->fields(f); }};
    dirty_ |= editor::drawFields(type, &effect_, ctx.scene);
    ImGui::Separator();
    if (ImGui::Button("Puff")) puff(ctx, view);
    ImGui::SetItemTooltip("Play it in front of the viewport's camera (in the editor or while playing)");
    ImGui::SameLine();
    ImGui::Checkbox("Loop", &loop_);
    ImGui::SetItemTooltip("Puff again each time it ends (and a moment after), while you tune it");
    if (loop_ && GetTime() >= nextLoop_) puff(ctx, view), nextLoop_ = GetTime() + effect_.duration + 0.6;
    ImGui::SameLine();
    ImGui::BeginDisabled(!dirty_);
    if (ImGui::Button("Save")) {
        status_ = effect_.save(ctx.scene.assets().path(key_)) ? "Saved" : "Couldn't save " + key_;
        dirty_ = false;
    }
    ImGui::SameLine();
    if (ImGui::Button("Revert")) focus_ = true;
    ImGui::EndDisabled();
    if (!status_.empty()) ImGui::TextDisabled("%s", status_.c_str());
    ImGui::TextDisabled("Scripts: world.effect(\"%s\", x, y, z)", key_.c_str());
    ImGui::End();
}
