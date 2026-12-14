#include "panels/Panels.hpp"

#include <cmath>

#include <imgui.h>
#include <raymath.h>

#include <engine/scene/Scene.hpp>

#include "EditActions.hpp"

namespace panels {

namespace {

using namespace eng;

/// Color as an sRGB picker. Returns true when an edit finished (time to record undo).
bool color(const char* label, Color& c, bool& changed) {
    float v[3] = {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f};
    if (ImGui::ColorEdit3(label, v)) {
        c = ColorFromNormalized({v[0], v[1], v[2], 1.0f});
        changed = true;
    }
    return ImGui::IsItemDeactivatedAfterEdit();
}

template <class F>
bool edit(bool& changed, F&& widget) {
    changed |= widget();
    return ImGui::IsItemDeactivatedAfterEdit();
}

} // namespace

void worldSettings(EditorContext& ctx, bool* open) {
    if (!*open) return;
    if (!ImGui::Begin("World Settings", open)) return ImGui::End();

    Scene& scene = ctx.scene;
    WorldSettings& w = scene.world();
    Environment& env = w.environment;
    bool changed = false, done = false;
    ImGui::TextDisabled("This level's settings: saved with the scene, undoable.");

    if (ImGui::CollapsingHeader("Sun", ImGuiTreeNodeFlags_DefaultOpen)) {
        // Direction as compass heading + elevation: easier to aim than a vector.
        const Vector3 d = Vector3Normalize(env.lightDir);
        float heading = std::atan2(-d.x, -d.z) * RAD2DEG, elevation = std::asin(std::clamp(-d.y, -1.0f, 1.0f)) * RAD2DEG;
        const bool h = ImGui::SliderFloat("Heading", &heading, -180.0f, 180.0f, "%.0f deg");
        done |= ImGui::IsItemDeactivatedAfterEdit();
        const bool el = ImGui::SliderFloat("Elevation", &elevation, -10.0f, 90.0f, "%.0f deg");
        done |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SetItemTooltip("How high the sun is: 90 = straight down, 5 = sunset");
        if (h || el) {
            const float hr = heading * DEG2RAD, er = elevation * DEG2RAD;
            env.lightDir = {std::sin(hr) * std::cos(er), -std::sin(er), std::cos(hr) * std::cos(er)};
            changed = true;
        }
        done |= color("Color##sun", env.lightColor, changed);
        done |= edit(changed, [&] { return ImGui::SliderFloat("Intensity##sun", &env.lightIntensity, 0.0f, 10.0f); });
    }
    if (ImGui::CollapsingHeader("Sky Light", ImGuiTreeNodeFlags_DefaultOpen)) {
        done |= color("Sky", env.ambientSky, changed);
        done |= color("Ground", env.ambientGround, changed);
        done |= edit(changed, [&] { return ImGui::SliderFloat("Intensity##sky", &env.ambientIntensity, 0.0f, 3.0f); });
    }
    if (ImGui::CollapsingHeader("Fog", ImGuiTreeNodeFlags_DefaultOpen)) {
        done |= color("Color##fog", env.fogColor, changed);
        done |= edit(changed, [&] { return ImGui::SliderFloat("Density", &env.fogDensity, 0.0f, 0.1f, "%.3f"); });
        if (ImGui::SmallButton("Background = fog color")) w.background = env.fogColor, changed = done = true;
    }
    if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
        done |= edit(changed, [&] { return ImGui::SliderFloat("Exposure", &env.exposure, 0.1f, 4.0f); });
        done |= color("Background", w.background, changed);
    }
    if (ImGui::CollapsingHeader("Physics", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (edit(changed, [&] { return ImGui::DragFloat3("Gravity", &w.gravity.x, 0.05f, -100.0f, 100.0f, "%.2f"); })) done = true;
        ImGui::SetItemTooltip("m/s^2. Earth: (0, -9.81, 0)");
    }
    ImGui::Separator();
    if (ImGui::Button("Reset to Defaults")) w = {}, changed = done = true;

    if (changed) scene.applyWorld(); // gravity takes effect immediately, even in Play
    if (done) ctx.actions->commit();
    ImGui::End();
}

} // namespace panels
