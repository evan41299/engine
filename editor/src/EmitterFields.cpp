#include "EmitterFields.hpp"

#include <array>

#include <imgui.h>

#include <engine/scene/Components.hpp>

#include "AssetPicker.hpp"
#include "PropertyEdit.hpp"
#include "ui/NumberFields.hpp"

namespace editor {

using namespace eng;

namespace {

template <class E, size_t N>
bool enumCombo(const char* label, E& value, const std::array<const char*, N>& names) {
    int i = static_cast<int>(value);
    const bool changed = ImGui::Combo(label, &i, names.data(), static_cast<int>(N));
    if (changed) value = static_cast<E>(i);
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

} // namespace

bool emitterFields(ParticleEmitter& p, AssetManager& assets, const std::function<void(const std::string&)>& editMaterial, bool inSystem) {
    using P = ParticleEmitter;
    bool changed = false;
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
    if (!inSystem) {
        changed |= editor::property("destroyWhenDone", [&] { return ImGui::Checkbox("Destroy When Done", &p.destroyWhenDone); });
        ImGui::SetItemTooltip("Play: remove the entity once it has stopped emitting and its last particle is gone (one-shot effects)");
    }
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
            c |= editor::assetField("##custom", p.material, {.kinds = kMaterials, .none = "Unlit (glow)"}, assets);
            if (p.material.empty()) p.material = P::kUnlit;
        }
        return c;
    });
    if (editMaterial && ImGui::SmallButton("Edit Material")) editMaterial(p.material);
    ImGui::SetItemTooltip("Shape (soft dot, circle, ring, star, picture), brightness, softness, flipbook");
    return changed;
}

} // namespace editor
