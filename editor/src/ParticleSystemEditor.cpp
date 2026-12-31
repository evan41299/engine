#include "ParticleSystemEditor.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/scene/Particles.hpp>
#include <engine/scene/Scene.hpp>

#include "AssetPicker.hpp"
#include "EmitterFields.hpp"
#include "FieldInspector.hpp"
#include "PreviewWorld.hpp"
#include "panels/Panels.hpp"
#include "ui/NumberFields.hpp"

namespace editor {

using namespace eng;
using Kind = EffectEmitter::Kind;

namespace {

constexpr std::array kClouds{"Dust", "Smoke", "Steam"}; // engine:effects/<name>.cloud.json

bool isCloudFile(const std::string& key) { return key.ends_with(CloudEffect::kExtension); }

/// "effects/Dust.cloud.json" -> "effects/Dust.fx.json"
std::string systemSibling(std::string key) {
    if (isCloudFile(key)) key.resize(key.size() - std::char_traits<char>::length(CloudEffect::kExtension));
    return key + Effect::kExtension;
}

/// What can change without starting over: everything but which emitters play, and when.
bool sameShape(const Effect& a, const Effect& b) {
    if (a.emitters.size() != b.emitters.size()) return false;
    for (size_t i = 0; i < a.emitters.size(); ++i) {
        const EffectEmitter &x = a.emitters[i], &y = b.emitters[i];
        if (x.kind != y.kind || x.enabled != y.enabled || x.delay != y.delay) return false;
    }
    return true;
}

} // namespace

ParticleSystemEditor::ParticleSystemEditor() = default;
ParticleSystemEditor::~ParticleSystemEditor() = default;

void ParticleSystemEditor::open(std::string key) {
    key_ = std::move(key);
    open_ = focus_ = true;
}

void ParticleSystemEditor::load(EditorContext& ctx) {
    focus_ = false;
    dirty_ = false, selected_ = 0, solo_ = -1;
    if (auto fx = Effect::load(ctx.scene.assets().path(key_))) effect_ = std::move(*fx), status_.clear();
    else effect_ = {}, status_ = "Couldn't read " + key_;
    if (!view_) view_ = std::make_unique<PreviewWorld>(ctx), view_->frame({0, 1.2f, 0}, 3.0f);
    replay();
}

bool ParticleSystemEditor::save(EditorContext& ctx) {
    // A cloud file holds one cloud: anything more is a particle system next to it.
    const bool asCloud = isCloudFile(key_) && effect_.emitters.size() == 1 && effect_.emitters[0].kind == Kind::Cloud &&
                         effect_.emitters[0].delay == 0.0f && Vector3Length(effect_.emitters[0].offset) == 0.0f;
    std::string target = isCloudFile(key_) && !asCloud ? systemSibling(key_) : key_;
    const auto path = ctx.scene.assets().path(target);
    const bool ok = asCloud ? effect_.emitters[0].cloud.save(path) : effect_.save(path);
    if (ok) {
        status_ = target == key_ ? "Saved" : "Saved as " + target + " (a cloud file holds just one cloud)";
        key_ = std::move(target), dirty_ = false;
    } else {
        status_ = "Couldn't save " + target;
    }
    return ok;
}

std::shared_ptr<const Effect> ParticleSystemEditor::playing() const {
    auto fx = std::make_shared<Effect>(effect_);
    if (solo_ >= 0 && solo_ < static_cast<int>(fx->emitters.size()))
        for (size_t i = 0; i < fx->emitters.size(); ++i) fx->emitters[i].enabled = static_cast<int>(i) == solo_;
    return fx;
}

void ParticleSystemEditor::replay() {
    if (!view_) return;
    Scene& w = view_->scene();
    if (w.registry().valid(player_)) w.destroy(player_);
    player_ = effects::play(w, playing(), {0, 0, 0});
    gap_ = 0.0f;
}

void ParticleSystemEditor::edited() {
    dirty_ = true;
    if (!view_) return;
    auto& reg = view_->scene().registry();
    auto* p = reg.valid(player_) ? reg.try_get<EffectPlayer>(player_) : nullptr;
    const auto now = playing();
    if (!p || !sameShape(*p->effect, *now)) return replay();
    p->effect = now; // its length, its clouds' next puffs
    for (size_t i = 0; i < now->emitters.size() && i < p->emitters.size(); ++i) { // particles change as they fly
        const entt::entity e = p->emitters[i].entity;
        if (e == entt::null || !reg.valid(e) || !reg.all_of<ParticleEmitter>(e)) continue;
        ParticleEmitter settings = now->emitters[i].particles;
        settings.destroyWhenDone = true;
        reg.get<ParticleEmitter>(e) = settings;
        reg.get<TransformComponent>(e).position = now->emitters[i].offset;
    }
}

void ParticleSystemEditor::preview(EditorContext& ctx, float width, float height) {
    if (!view_) return ImGui::Dummy({width, height});
    Scene& w = view_->scene();
    const float dt = std::min(ImGui::GetIO().DeltaTime, 1.0f / 20.0f) * speed_;
    particles::update(w.registry(), dt);
    effects::update(w, dt);
    w.tickClouds(dt);
    if (!w.registry().valid(player_)) { // played out: again after a moment
        player_ = entt::null;
        if (loop_ && (gap_ += dt) > 0.6f) replay();
    }
    const PreviewWorld::View v = view_->draw({width, height});
    // Over the picture (on dark bands, readable over a bright sky): the controls, and how far it is.
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float band = ImGui::GetFrameHeightWithSpacing() + 8;
    draw->AddRectFilled(v.at, {v.at.x + width, v.at.y + band}, IM_COL32(0, 0, 0, 110));
    draw->AddRectFilled({v.at.x, v.at.y + height - band}, {v.at.x + width, v.at.y + height}, IM_COL32(0, 0, 0, 110));
    ImGui::SetCursorScreenPos({v.at.x + 8, v.at.y + 4});
    if (ImGui::Button("Restart")) replay();
    ImGui::SetItemTooltip("Play it again from the start (Space over the preview)");
    if (v.hovered && ImGui::IsKeyPressed(ImGuiKey_Space)) replay();
    ImGui::SameLine();
    ImGui::Checkbox("Loop", &loop_);
    ImGui::SetItemTooltip("Play it again a moment after it has played out");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6);
    ui::SliderFloat("##speed", &speed_, 0.05f, 2.0f, "Speed %.2fx", ImGuiSliderFlags_Logarithmic);
    const float length = playing()->length();
    const auto* p = w.registry().valid(player_) ? w.registry().try_get<EffectPlayer>(player_) : nullptr;
    ImGui::SetCursorScreenPos({v.at.x + 8, v.at.y + height - band + 6});
    if (std::isinf(length)) ImGui::TextDisabled("%.1f s | emits until stopped | %zu particles", p ? p->age : 0.0f, particles::alive(w.registry()));
    else ImGui::TextDisabled("%.1f / %.1f s | %zu particles | drag: orbit, wheel: zoom", p ? p->age : length, length, particles::alive(w.registry()));
    ImGui::SetCursorScreenPos({v.at.x, v.at.y + height});
    (void)ctx;
}

void ParticleSystemEditor::stack(EditorContext& ctx) {
    (void)ctx;
    ImGui::SeparatorText("Emitters");
    int remove = -1, swapUp = -1;
    for (int i = 0; i < static_cast<int>(effect_.emitters.size()); ++i) {
        EffectEmitter& e = effect_.emitters[static_cast<size_t>(i)];
        ImGui::PushID(i);
        if (ImGui::Checkbox("##on", &e.enabled)) edited();
        ImGui::SetItemTooltip("Plays (off: kept, silent)");
        ImGui::SameLine();
        const bool soloed = solo_ == i;
        if (soloed) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::SmallButton("S")) solo_ = soloed ? -1 : i, replay();
        if (soloed) ImGui::PopStyleColor();
        ImGui::SetItemTooltip("Solo: the preview plays only this one (not saved)");
        ImGui::SameLine();
        const float tools = ImGui::GetFrameHeight() * 3 + ImGui::GetStyle().ItemSpacing.x * 4 + ImGui::CalcTextSize("sprites").x;
        ImGui::BeginDisabled(!e.enabled);
        if (ImGui::Selectable(e.name.c_str(), selected_ == i, ImGuiSelectableFlags_AllowOverlap, {ImGui::GetContentRegionAvail().x - tools, 0})) selected_ = i;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled(e.kind == Kind::Cloud ? "cloud  " : "sprites");
        ImGui::SameLine();
        ImGui::BeginDisabled(i == 0);
        if (ImGui::ArrowButton("##up", ImGuiDir_Up)) swapUp = i;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(i + 1 == static_cast<int>(effect_.emitters.size()));
        if (ImGui::ArrowButton("##down", ImGuiDir_Down)) swapUp = i + 1;
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) remove = i;
        ImGui::SetItemTooltip("Remove it");
        ImGui::PopID();
    }
    if (swapUp > 0) {
        std::swap(effect_.emitters[static_cast<size_t>(swapUp)], effect_.emitters[static_cast<size_t>(swapUp - 1)]);
        selected_ = selected_ == swapUp ? swapUp - 1 : selected_ == swapUp - 1 ? swapUp : selected_;
        solo_ = -1, dirty_ = true;
        replay();
    }
    if (remove >= 0) {
        effect_.emitters.erase(effect_.emitters.begin() + remove);
        selected_ = std::clamp(selected_ - (selected_ >= remove ? 1 : 0), 0, std::max(static_cast<int>(effect_.emitters.size()) - 1, 0));
        solo_ = -1, dirty_ = true;
        replay();
    }
    if (ImGui::Button("+ Add Emitter")) ImGui::OpenPopup("##add");
    if (ImGui::BeginPopup("##add")) {
        const auto add = [&](EffectEmitter e) {
            effect_.emitters.push_back(std::move(e));
            selected_ = static_cast<int>(effect_.emitters.size()) - 1, solo_ = -1, dirty_ = true;
            replay();
        };
        ImGui::TextDisabled("Sprites");
        for (const std::string_view name : particles::presetNames())
            if (ImGui::Selectable(std::string(name).c_str()))
                if (auto p = particles::preset(name)) add(EffectEmitter::sprites(std::string(name), particles::oneShot(*p)));
        ImGui::SetItemTooltip("Camera-facing sprites, as a ParticleEmitter (each played once: change Mode / Emit For to keep it going)");
        ImGui::Separator();
        ImGui::TextDisabled("Clouds");
        for (const char* name : kClouds)
            if (ImGui::Selectable(TextFormat("%s##cloud", name)))
                add(EffectEmitter::puffs(name, clouds::get(ctx.scene.assets(), TextFormat("engine:effects/%s.cloud.json", name)).value_or(CloudEffect{})));
        ImGui::EndPopup();
    }
    ImGui::SetItemTooltip("Another emitter, from a built-in look to start from");
}

void ParticleSystemEditor::properties(EditorContext& ctx) {
    if (effect_.emitters.empty()) return ImGui::TextDisabled("No emitters: + Add Emitter");
    selected_ = std::clamp(selected_, 0, static_cast<int>(effect_.emitters.size()) - 1);
    EffectEmitter& e = effect_.emitters[static_cast<size_t>(selected_)];
    ImGui::SeparatorText(e.kind == Kind::Cloud ? "Cloud" : "Sprites");
    bool changed = ImGui::InputText("Name", &e.name);
    float offset[3] = {e.offset.x, e.offset.y, e.offset.z};
    if (ui::DragFloat3("Offset", offset, 0.01f, -100.0f, 100.0f, "%.2f m")) e.offset = {offset[0], offset[1], offset[2]}, changed = true;
    ImGui::SetItemTooltip("Where it plays from, from the system's origin");
    changed |= ui::SliderFloat("Delay", &e.delay, 0.0f, 10.0f, "%.2f s");
    ImGui::SetItemTooltip("Seconds after the system starts");
    if (e.kind == Kind::Particles) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
        if (ImGui::BeginCombo("##look", "Load Look", ImGuiComboFlags_NoArrowButton)) {
            for (const std::string_view name : particles::presetNames())
                if (ImGui::Selectable(std::string(name).c_str()))
                    if (auto p = particles::preset(name)) e.particles = particles::oneShot(*p), changed = true;
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("Every setting from a built-in look (played once)");
        changed |= emitterFields(e.particles, ctx.scene.assets(), ctx.editMaterial, true);
    } else {
        game::ComponentType type{"CloudEffect", nullptr, nullptr, nullptr, [](void* c, Fields& f) { static_cast<CloudEffect*>(c)->fields(f); }};
        changed |= drawFields(type, &e.cloud, ctx.scene);
        ImGui::TextDisabled("Clouds change at their next puff (Loop plays it again)");
    }
    if (changed) edited();
}

void ParticleSystemEditor::draw(EditorContext& ctx) {
    if (!open_) {
        if (view_) view_.reset(), player_ = entt::null; // the preview world goes with the window
        return;
    }
    if (focus_) ImGui::SetNextWindowFocus();
    ImGui::SetNextWindowSize({ImGui::GetFontSize() * 62, ImGui::GetFontSize() * 34}, ImGuiCond_FirstUseEver);
    const bool shown = ImGui::Begin("Particle System###ParticleSystem", &open_);
    if (focus_) load(ctx);
    if (!shown) return ImGui::End();
    // The asset bar.
    ImGui::TextUnformatted(key_.c_str());
    ImGui::SameLine();
    browseButton(key_);
    ImGui::SameLine();
    ImGui::BeginDisabled(!dirty_);
    if (ImGui::Button("Save")) (void)save(ctx);
    ImGui::SameLine();
    if (ImGui::Button("Revert")) load(ctx);
    ImGui::EndDisabled();
    if (isCloudFile(key_)) {
        ImGui::SameLine();
        if (ImGui::Button("Make Particle System")) {
            const std::string target = systemSibling(key_);
            if (effect_.save(ctx.scene.assets().path(target))) key_ = target, dirty_ = false, status_ = "Now " + target;
        }
        ImGui::SetItemTooltip("A particle system (.fx.json) next to it, starting as this cloud: add sprites, more clouds, delays");
    }
    if (dirty_) ImGui::SameLine(), ImGui::TextColored({1.0f, 0.75f, 0.3f, 1.0f}, "unsaved changes");
    else if (!status_.empty()) ImGui::SameLine(), ImGui::TextDisabled("%s", status_.c_str());
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float left = std::floor(avail.x * 0.55f);
    ImGui::BeginChild("##preview", {left, avail.y}, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    preview(ctx, ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y);
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##system", {0, avail.y});
    stack(ctx);
    properties(ctx);
    ImGui::Separator();
    ImGui::TextDisabled("Scripts: world.effect(\"%s\", x, y, z)", key_.c_str());
    ImGui::EndChild();
    ImGui::End();
}

} // namespace editor
