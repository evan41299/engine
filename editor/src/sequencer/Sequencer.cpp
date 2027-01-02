#include "Sequencer.hpp"

#include <engine/anim/Animator.hpp>
#include <engine/anim/Bake.hpp>

#include "PoseEditing.hpp"

#include <algorithm>
#include <cmath>
#include <format>

#include <imgui.h>
#include <imgui_internal.h>
#include <raylib.h>
#include <raymath.h>

#include <engine/assets/AssetManager.hpp>
#include <engine/core/Platform.hpp>
#include <engine/scene/ComponentJson.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Scene.hpp>

#include "AssetPicker.hpp"
#include "panels/Panels.hpp"
#include "ui/NumberFields.hpp"

namespace editor {

using json = nlohmann::json;
using namespace eng;

namespace {

bool skipped(std::string_view component) { return component == "Id" || component == "Tag" || component == "Parent"; }

/// Every leaf that differs between two component JSONs (numbers, on/offs, number arrays), as dotted paths.
void diffLeaves(const json& a, const json& b, const std::string& prefix, const std::function<void(const std::string&, const json&, const json&)>& out) {
    if (a.is_object() && b.is_object()) {
        for (auto it = b.begin(); it != b.end(); ++it) {
            const auto was = a.find(it.key());
            if (was != a.end()) diffLeaves(*was, *it, prefix.empty() ? it.key() : prefix + "." + it.key(), out);
        }
        return;
    }
    if (a != b && !prefix.empty()) out(prefix, a, b);
}

/// The animatable leaves of a component's JSON (for the + Track menu).
void leaves(std::string_view component, const json& j, const std::string& prefix, std::vector<std::pair<std::string, const json*>>& out) {
    if (j.is_object()) {
        for (auto it = j.begin(); it != j.end(); ++it) leaves(component, *it, prefix.empty() ? it.key() : prefix + "." + it.key(), out);
        return;
    }
    if (!prefix.empty() && seq::kindOf(component, prefix, j)) out.emplace_back(prefix, &j);
}

constexpr ImU32 kKeyColor = IM_COL32(230, 200, 90, 255), kKeySelected = IM_COL32(255, 255, 255, 255), kCutColor = IM_COL32(120, 180, 255, 255);

void diamond(ImDrawList* dl, ImVec2 c, float r, ImU32 col, seq::Interp interp) {
    if (interp == seq::Interp::Constant) dl->AddRectFilled({c.x - r * 0.8f, c.y - r * 0.8f}, {c.x + r * 0.8f, c.y + r * 0.8f}, col); // held: square
    else if (interp == seq::Interp::Linear) dl->AddTriangleFilled({c.x, c.y - r}, {c.x + r, c.y + r * 0.8f}, {c.x - r, c.y + r * 0.8f}, col);
    else dl->AddQuadFilled({c.x, c.y - r}, {c.x + r, c.y}, {c.x, c.y + r}, {c.x - r, c.y}, col);
}

} // namespace

void Sequencer::open(EditorContext& ctx, const std::string& key) {
    if (previewing_) stopPreview(ctx);
    auto loaded = seq::load(ctx.scene.assets().path(key));
    seq_ = loaded ? std::move(*loaded) : seq::Sequence{};
    key_ = key;
    time_ = 0.0f, dirty_ = false, playing_ = false, needApply_ = true;
    selected_.reset(), selectedTrack_ = -1;
    status_ = loaded ? std::string{} : "New sequence (not saved yet)";
}

bool Sequencer::save(EditorContext& ctx) {
    if (key_.empty()) return false;
    if (!seq::save(seq_, ctx.scene.assets().path(key_))) return status_ = "Couldn't save " + key_, false;
    dirty_ = false, status_ = "Saved " + key_;
    return true;
}

void Sequencer::setTime(float t) {
    time_ = std::clamp(t, 0.0f, seq_.length);
    needApply_ = true;
}

float Sequencer::snap(float t) const {
    if (ImGui::GetIO().KeyShift) return std::clamp(t, 0.0f, seq_.length); // Shift: off the frame grid
    return std::clamp(std::round(t * seq_.fps) / seq_.fps, 0.0f, seq_.length);
}

std::string Sequencer::label(EditorContext& ctx, const seq::Binding& b) const {
    const entt::entity e = seq::resolve({ctx.scene}, b);
    if (const auto* tag = e != entt::null ? ctx.scene.registry().try_get<Tag>(e) : nullptr) return tag->name;
    return (b.name.empty() ? std::string("?") : b.name) + " (missing)";
}

// ---- preview -----------------------------------------------------------------------------------

void Sequencer::captureRestore(EditorContext& ctx) {
    for (const seq::Track& t : seq_.tracks) {
        if (!t.target.id) continue;
        if (std::ranges::any_of(restore_, [&](const Restore& r) { return r.id == t.target.id && r.component == t.component && r.property == t.property; }))
            continue;
        const entt::entity e = ctx.scene.find(t.target.id);
        const auto j = e != entt::null ? scene_io::componentJson(ctx.scene, e, t.component) : std::nullopt;
        if (const json* v = j ? seq::at(*j, t.property) : nullptr) restore_.push_back({t.target.id, t.component, t.property, *v});
    }
}

void Sequencer::rebuildBaseline(EditorContext& ctx) {
    std::vector<EntityId> ids;
    for (const seq::Track& t : seq_.tracks)
        if (t.target.id && !std::ranges::contains(ids, t.target.id)) ids.push_back(t.target.id);
    for (const entt::entity e : ctx.selection.all())
        if (const EntityId id = ctx.scene.idOf(e); id && !std::ranges::contains(ids, id)) ids.push_back(id);
    baseline_.clear();
    for (const EntityId id : ids)
        if (const entt::entity e = ctx.scene.find(id); e != entt::null) baseline_.push_back({id, scene_io::componentsJson(ctx.scene, e)});
}

void Sequencer::detectEdits(EditorContext& ctx) {
    for (const Baseline& b : baseline_) {
        const entt::entity e = ctx.scene.find(b.id);
        if (e == entt::null) continue;
        const json now = scene_io::componentsJson(ctx.scene, e);
        for (auto it = now.begin(); it != now.end(); ++it) {
            if (skipped(it.key())) continue;
            const auto was = b.components.find(it.key());
            if (was == b.components.end()) continue;
            diffLeaves(*was, *it, "", [&](const std::string& property, const json& before, const json& after) { keyChange(ctx, b.id, it.key(), property, before, after); });
        }
    }
}

void Sequencer::keyPose(EditorContext& ctx, entt::entity e, const std::string& property, const json& before, const json& after) {
    if (key_.empty() || e == entt::null) return;
    const bool was = autoKey;
    autoKey = true;
    keyChange(ctx, ctx.scene.idOf(e), BonePose::kName, property, before, after);
    autoKey = was;
    rebuildBaseline(ctx); // keyed: not an edit to find again
}

void Sequencer::clipMenu(EditorContext& ctx, entt::entity e, int binding, seq::ClipSection* into) {
    const std::vector<std::string> names = e == entt::null ? std::vector<std::string>{} : anim::clips(ctx.scene, e);
    if (names.empty()) ImGui::TextDisabled("No clips (set its Animator's model / Animations)");
    const SkinPose* p = e == entt::null ? nullptr : ctx.scene.registry().try_get<SkinPose>(e);
    for (const std::string& name : names) {
        const anim::Clip* c = nullptr;
        for (const auto& from : {p ? p->model : nullptr, p ? p->extra : nullptr})
            if (!c && from) c = from->clip(name);
        const float len = c ? std::max(c->duration, 1.0f / seq_.fps) : 1.0f;
        if (!ImGui::MenuItem(name.c_str(), std::format("{:.2f} s", len).c_str(), into && into->clip == name)) continue;
        if (into) {
            into->clip = name, into->end = into->start + len / std::max(std::fabs(into->rate), 0.01f);
        } else {
            seq::ClipSection s;
            s.target = seq_.bindings[static_cast<size_t>(binding)], s.clip = name, s.start = snap(time_), s.end = s.start + len;
            seq_.clips.push_back(s);
            seq_.length = std::max(seq_.length, s.end);
        }
        dirty_ = needApply_ = true;
    }
}

void Sequencer::animationRow(EditorContext& ctx, int binding, float y, float rowH, float x0, float x1, float pps) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const seq::Binding& b = seq_.bindings[static_cast<size_t>(binding)];
    const float mouse = ImGui::GetIO().MousePos.x;
    for (int i = 0; i < static_cast<int>(seq_.clips.size()); ++i) {
        seq::ClipSection& c = seq_.clips[static_cast<size_t>(i)];
        if (!c.target.same(b)) continue;
        ImGui::PushID(i);
        const float a = std::max(x0 + c.start * pps, x0 - 8), z = std::min(x0 + c.end * pps, x1 + 8);
        if (z <= a) {
            ImGui::PopID();
            continue;
        }
        const ImVec2 lo{a, y + 3}, hi{z, y + rowH - 3};
        ImGui::SetCursorScreenPos(lo);
        ImGui::InvisibleButton("##clip", {std::max(z - a, 4.0f), hi.y - lo.y});
        const bool hover = ImGui::IsItemHovered(), atEnd = hover && mouse > z - 6;
        dl->AddRectFilled(lo, hi, hover ? IM_COL32(110, 150, 220, 255) : IM_COL32(80, 115, 180, 235), 3.0f);
        dl->AddRectFilled({z - 4, lo.y}, hi, IM_COL32(150, 185, 240, 255), 3.0f); // the end handle
        dl->PushClipRect(lo, {z - 5, hi.y}, true);
        dl->AddText({a + 5, lo.y + 2}, IM_COL32(255, 255, 255, 255), std::format("{}{}", c.clip, c.loop ? " (loop)" : "").c_str());
        dl->PopClipRect();
        ImGui::SetItemTooltip("%s: %.2f - %.2f s (drag to move, its end to trim; right-click: clip, loop, rate)", c.clip.c_str(), c.start, c.end);
        if (ImGui::IsItemActivated()) dragSection_ = i, dragEdge_ = atEnd ? 1 : 0, dragFrom_ = mouse, dragStart_ = c.start, dragEnd_ = c.end;
        if (ImGui::IsItemActive() && dragSection_ == i && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
            const float dt = (mouse - dragFrom_) / pps;
            if (dragEdge_ == 1) c.end = std::max(snap(dragEnd_ + dt), c.start + 1.0f / seq_.fps);
            else c.start = std::max(0.0f, snap(dragStart_ + dt)), c.end = c.start + (dragEnd_ - dragStart_);
            seq_.length = std::max(seq_.length, c.end);
            dirty_ = needApply_ = true;
        }
        if (ImGui::BeginPopupContextItem("##clipMenu")) {
            if (ImGui::BeginMenu("Clip")) {
                clipMenu(ctx, seq::resolve({ctx.scene}, b), binding, &c);
                ImGui::EndMenu();
            }
            if (ImGui::MenuItem("Loop", nullptr, c.loop)) c.loop = !c.loop, dirty_ = needApply_ = true;
            ImGui::SetNextItemWidth(80);
            if (ui::DragFloat("Rate", &c.rate, 0.01f, 0.05f, 10.0f, "%.2f x")) dirty_ = needApply_ = true;
            ImGui::SetNextItemWidth(80);
            if (ui::DragFloat("Offset", &c.offset, 0.01f, 0.0f, 600.0f, "%.2f s")) dirty_ = needApply_ = true;
            ImGui::SetItemTooltip("Seconds into the clip where the section starts");
            ImGui::Separator();
            bool gone = false;
            if (ImGui::MenuItem("Delete")) seq_.clips.erase(seq_.clips.begin() + i), dirty_ = needApply_ = gone = true;
            ImGui::EndPopup();
            if (gone) {
                ImGui::PopID();
                return;
            }
        }
        ImGui::PopID();
    }
}

void Sequencer::poseTools(EditorContext& ctx) {
    if (!pose) return;
    const bool on = pose->enabled;
    if (on) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(60, 120, 190, 255));
    if (ImGui::Button("Pose")) pose->enabled = !pose->enabled;
    if (on) ImGui::PopStyleColor();
    ImGui::SetItemTooltip("Pose the selected rigged character in the viewport (Unreal's Control Rig): click a joint and turn it; every change is keyed "
                          "at the playhead as a BonePose track. Esc lets go, Delete puts the bone back to its clip");
    if (!pose->enabled) return;
    ImGui::SameLine();
    ImGui::Checkbox("Move / IK", &pose->move);
    ImGui::SetItemTooltip("Drag hands and feet (the arm / leg follows, two-bone IK) and move the hips or root, instead of turning bones");
    ImGui::SameLine();
    auto& reg = ctx.scene.registry();
    const entt::entity e = ctx.selection.primary();
    const SkinPose* p = reg.valid(e) ? reg.try_get<SkinPose>(e) : nullptr;
    const bool rigged = p && p->model && p->model->skeleton;
    ImGui::BeginDisabled(!rigged);
    if (ImGui::Button("Key Pose")) // every hand-set bone of the selected character, at the playhead
        if (const BonePose* hand = reg.try_get<BonePose>(e))
            for (const auto& [name, b] : hand->bones) {
                const json r{b.rotation.x, b.rotation.y, b.rotation.z, b.rotation.w};
                keyPose(ctx, e, "bones." + name + ".rotation", r, r);
                if (b.moved) {
                    const json t{b.translation.x, b.translation.y, b.translation.z};
                    keyPose(ctx, e, "bones." + name + ".translation", t, t);
                }
            }
    ImGui::SetItemTooltip("Key every bone you've posed on the selected character, as it is now");
    ImGui::SameLine();
    if (ImGui::Button("Bake...")) {
        if (bakePack_.empty()) bakePack_ = "animations/" + std::filesystem::path(key_).stem().stem().string() + ".glb";
        ImGui::OpenPopup("##bake");
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip(rigged ? "Turn what the selected character does over this sequence (clips, poses) into a clip in an animation pack"
                                 : "Select a rigged character (a glTF with a skin)");
    if (ImGui::BeginPopup("##bake")) {
        char name[128], pack[512];
        std::snprintf(name, sizeof name, "%s", bakeName_.c_str());
        std::snprintf(pack, sizeof pack, "%s", bakePack_.c_str());
        if (ImGui::InputText("Clip", name, sizeof name)) bakeName_ = name;
        if (ImGui::InputText("Pack", pack, sizeof pack)) bakePack_ = pack;
        ImGui::SetItemTooltip("The animation pack (.glb) it goes into: added beside its other clips, or replacing one of the same name");
        ImGui::Checkbox("Root motion", &bakeRootMotion_);
        ImGui::SetItemTooltip("The character's own movement over the sequence (its Transform track) goes into the root bone");
        ImGui::TextDisabled("%.2f s at %.0f fps", seq_.length, seq_.fps);
        if (ImGui::Button("Bake") && rigged) {
            anim::BakeOptions o;
            o.name = bakeName_, o.fps = seq_.fps, o.rootMotion = bakeRootMotion_;
            anim::Clip clip = anim::bake(ctx.scene, e, seq_, o);
            const size_t channels = clip.channels.size();
            const bool ok = anim::addToPack(ctx.scene.assets().path(bakePack_), p->model->skeleton, std::move(clip));
            status_ = ok ? std::format("Baked {} ({} channels) into {}", bakeName_, channels, bakePack_) : "Couldn't write " + bakePack_ + " (a model file? pick a pack)";
            needApply_ = true; // back to the playhead
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void Sequencer::keyChange(EditorContext& ctx, EntityId id, const std::string& component, const std::string& property, const json& before, const json& after) {
    const auto kind = seq::kindOf(component, property, after);
    if (!kind) return;
    auto track = std::ranges::find_if(seq_.tracks, [&](const seq::Track& t) { return t.target.id == id && t.component == component && t.property == property; });
    const bool animated = track != seq_.tracks.end();
    if (!autoKey) {
        if (animated) status_ = component + "." + property + " changed but isn't keyed: it goes back when the playhead moves (Auto-key, or the key button)";
        return;
    }
    if (!animated) {
        const int i = addTrack(ctx, ctx.scene.find(id), component, property);
        if (i < 0) return;
        track = seq_.tracks.begin() + i;
        // It was this before: start there (a key at 0), and that's what the level goes back to.
        std::erase_if(restore_, [&](const Restore& r) { return r.id == id && r.component == component && r.property == property; });
        restore_.push_back({id, component, property, before});
        if (time_ > 0.5f / seq_.fps) key(*track, 0.0f, seq::fromJson(track->kind, before));
    }
    key(*track, time_, seq::fromJson(track->kind, after));
    dirty_ = true;
}

int Sequencer::addTrack(EditorContext& ctx, entt::entity e, const std::string& component, const std::string& property) {
    if (e == entt::null) return -1;
    const auto j = scene_io::componentJson(ctx.scene, e, component);
    const json* v = j ? seq::at(*j, property) : nullptr;
    const auto kind = v ? seq::kindOf(component, property, *v) : std::nullopt;
    if (!kind) return -1;
    const auto* tag = ctx.scene.registry().try_get<Tag>(e);
    seq::Track t;
    t.target = {ctx.scene.idOf(e), {}, tag ? tag->name : std::string{}};
    t.component = component, t.property = property, t.kind = *kind;
    seq::bind(seq_, t.target);
    seq_.tracks.push_back(std::move(t));
    dirty_ = true;
    captureRestore(ctx);
    return static_cast<int>(seq_.tracks.size()) - 1;
}

void Sequencer::applyNow(EditorContext& ctx) {
    seq::apply({ctx.scene}, seq_, time_);
    // Look through the camera cut (piloting it), and let go when there's none.
    const entt::entity cam = lockCamera && !seq_.cuts.empty() ? seq::cutCamera({ctx.scene}, seq_, time_) : entt::null;
    if (cam != entt::null && ctx.piloting != cam && ctx.pilot) ctx.pilot(cam), pilotedByUs_ = cam;
    else if (cam == entt::null && pilotedByUs_ != entt::null && ctx.piloting == pilotedByUs_ && ctx.pilot) ctx.pilot(entt::null), pilotedByUs_ = entt::null;
}

void Sequencer::update(EditorContext& ctx, float dt, bool active) {
    if (!active || key_.empty()) {
        if (previewing_) stopPreview(ctx);
        return;
    }
    if (!previewing_) previewing_ = true, restored_ = false, needApply_ = true, baseline_.clear();
    if (restored_) reapply(ctx);
    detectEdits(ctx);
    captureRestore(ctx);
    if (playing_) {
        time_ += dt;
        if (time_ >= seq_.length) {
            if (loop_) time_ = std::fmod(time_, std::max(seq_.length, 1e-3f));
            else time_ = seq_.length, playing_ = false;
        }
        needApply_ = true;
    }
    if (needApply_) applyNow(ctx), needApply_ = false;
    rebuildBaseline(ctx);
}

void Sequencer::restoreScene(EditorContext& ctx) {
    if (!previewing_ || restored_) return;
    detectEdits(ctx); // edits made since the last frame get keyed before the values go back
    struct Group {
        entt::entity e;
        std::string component;
        json value;
    };
    std::vector<Group> groups;
    for (const Restore& r : restore_) {
        const entt::entity e = ctx.scene.find(r.id);
        if (e == entt::null) continue;
        auto g = std::ranges::find_if(groups, [&](const Group& x) { return x.e == e && x.component == r.component; });
        if (g == groups.end()) {
            auto j = scene_io::componentJson(ctx.scene, e, r.component);
            if (!j) continue;
            groups.push_back({e, r.component, std::move(*j)});
            g = std::prev(groups.end());
        }
        seq::set(g->value, r.property, r.value);
    }
    for (const Group& g : groups) scene_io::setComponentJson(ctx.scene, g.e, g.component, g.value);
    restored_ = true;
}

void Sequencer::reapply(EditorContext& ctx) {
    if (!previewing_ || !restored_) return;
    restored_ = false;
    applyNow(ctx);
    rebuildBaseline(ctx);
}

void Sequencer::sceneReplaced() {
    restore_.clear(), baseline_.clear();
    restored_ = false, needApply_ = true;
}

void Sequencer::stopPreview(EditorContext& ctx) {
    restoreScene(ctx);
    if (pilotedByUs_ != entt::null && ctx.piloting == pilotedByUs_ && ctx.pilot) ctx.pilot(entt::null);
    pilotedByUs_ = entt::null;
    previewing_ = restored_ = playing_ = false;
    restore_.clear(), baseline_.clear();
}

// ---- the panel ---------------------------------------------------------------------------------

void Sequencer::draw(EditorContext& ctx, bool* visible) {
    ImGui::SetNextWindowSize({900, 320}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(dirty_ ? "Sequencer *###Sequencer" : "Sequencer###Sequencer", visible)) {
        focused_ = false;
        ImGui::End();
        return;
    }
    focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (key_.empty()) {
        ImGui::TextDisabled("No sequence open: Content Browser > right-click > New Sequence, or double-click a .sequence.json.");
        if (ImGui::Button("New Sequence")) {
            std::error_code ec;
            std::string key = "sequences/Sequence.sequence.json";
            for (int i = 2; std::filesystem::exists(ctx.scene.assets().path(key), ec); ++i) key = std::format("sequences/Sequence_{}.sequence.json", i);
            open(ctx, key);
            save(ctx);
        }
        ImGui::End();
        return;
    }
    if (focused_ && !ImGui::GetIO().WantTextInput) {
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) save(ctx);
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) playing_ = !playing_;
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !selected_ && selectedTrack_ >= 0 && selectedTrack_ < static_cast<int>(seq_.tracks.size())) {
            seq_.tracks.erase(seq_.tracks.begin() + selectedTrack_); // no key picked: the track (never the entity)
            selectedTrack_ = -1, dirty_ = needApply_ = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && selected_) {
            if (selected_->track < 0 && selected_->key < static_cast<int>(seq_.cuts.size())) seq_.cuts.erase(seq_.cuts.begin() + selected_->key);
            else if (selected_->track >= 0 && selected_->track < static_cast<int>(seq_.tracks.size())) {
                auto& keys = seq_.tracks[static_cast<size_t>(selected_->track)].keys;
                if (selected_->key < static_cast<int>(keys.size())) keys.erase(keys.begin() + selected_->key);
            }
            selected_.reset(), dirty_ = needApply_ = true;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) setTime(0.0f);
        if (ImGui::IsKeyPressed(ImGuiKey_End, false)) setTime(seq_.length);
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) setTime(time_ - 1.0f / seq_.fps);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) setTime(time_ + 1.0f / seq_.fps);
    }
    if (editor::browseKeyPressed()) editor::browseTo(key_);
    toolbar(ctx);
    keyStrip(ctx);
    ImGui::BeginChild("##timeline", {0, 0}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    timeline(ctx);
    ImGui::EndChild();
    ImGui::End();
}

void Sequencer::toolbar(EditorContext& ctx) {
    editor::browseButton(key_, "##browseSequence");
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(std::filesystem::path(key_).filename().string().c_str());
    ImGui::SameLine();
    ImGui::BeginDisabled(!dirty_);
    if (ImGui::Button("Save")) save(ctx);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Ctrl+S");
    ImGui::SameLine(0, 18);
    if (ImGui::Button("|<")) setTime(0.0f);
    ImGui::SameLine();
    if (ImGui::Button(playing_ ? "Pause" : "Play", {ImGui::CalcTextSize("Pause").x + ImGui::GetStyle().FramePadding.x * 2, 0})) playing_ = !playing_;
    ImGui::SetItemTooltip("Space (with the Sequencer focused)");
    ImGui::SameLine();
    if (ImGui::Button(">|")) setTime(seq_.length);
    ImGui::SameLine();
    ImGui::Checkbox("Loop", &loop_);
    ImGui::SameLine(0, 18);
    ImGui::SetNextItemWidth(90);
    float t = time_;
    if (ui::DragFloat("##time", &t, 0.01f, 0.0f, seq_.length, "%.2f s")) setTime(t);
    ImGui::SameLine();
    ImGui::TextDisabled("frame %d", static_cast<int>(std::lround(time_ * seq_.fps)));
    ImGui::SetNextItemWidth(80);
    if (ui::DragFloat("Length", &seq_.length, 0.05f, 0.1f, 3600.0f, "%.2f s")) seq_.length = std::max(seq_.length, 0.1f), dirty_ = true, time_ = std::min(time_, seq_.length);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(60);
    if (ui::DragFloat("FPS", &seq_.fps, 0.5f, 1.0f, 240.0f, "%.0f")) seq_.fps = std::clamp(seq_.fps, 1.0f, 240.0f), dirty_ = true;
    ImGui::SetItemTooltip("The frame grid keys snap to (hold Shift to place them between frames)");
    ImGui::SameLine(0, 18);
    const bool recording = autoKey; // the click flips autoKey: pop what was pushed, not what it is now
    if (recording) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(190, 50, 50, 255));
    if (ImGui::Button("Auto-key")) autoKey = !autoKey;
    if (recording) ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::CalcTextSize("Constant").x + ImGui::GetFrameHeight() * 1.6f);
    static constexpr const char* kInterp[]{"Smooth", "Linear", "Constant"};
    static constexpr seq::Interp kModes[]{seq::Interp::Smooth, seq::Interp::Linear, seq::Interp::Constant};
    int interp = static_cast<int>(std::ranges::find(kModes, newKeys) - std::begin(kModes));
    if (ImGui::Combo("##newKeys", &interp, kInterp, 3)) newKeys = kModes[interp];
    ImGui::SetItemTooltip("How a new track's keys move between each other: Smooth (eases, like Unreal's auto curves), Linear (straight, "
                          "constant speed), Constant (holds, then jumps). Later keys take their neighbour's. Right-click a track or a key to change it");
    ImGui::SetItemTooltip("On: changing the selected things (Inspector, gizmo) or anything animated keys it at the playhead");
    ImGui::SameLine();
    ImGui::Checkbox("Camera cuts", &lockCamera);
    ImGui::SetItemTooltip("The viewport looks through the camera cut track's camera (piloting it)");
    ImGui::SameLine(0, 18);
    if (ImGui::Button("+ Track")) ImGui::OpenPopup("##addTrack");
    addTrackMenu(ctx);
    ImGui::SameLine(0, 18);
    poseTools(ctx);
    if (!status_.empty()) {
        ImGui::SameLine(0, 18);
        ImGui::TextDisabled("%s", status_.c_str());
    }
}

int Sequencer::addEntity(EditorContext& ctx, entt::entity e) {
    const auto* tag = ctx.scene.registry().try_get<Tag>(e);
    const seq::Binding b{ctx.scene.idOf(e), {}, tag ? tag->name : std::string{}};
    const bool had = std::ranges::any_of(seq_.bindings, [&](const seq::Binding& x) { return x.same(b); });
    const int binding = static_cast<int>(seq::bind(seq_, b));
    if (!had)
        for (const char* prop : {"position", "rotation", "scale"})
            if (const int i = addTrack(ctx, e, "Transform", prop); i >= 0)
                if (const auto v = seq::read({ctx.scene}, seq_.tracks[static_cast<size_t>(i)])) key(seq_.tracks[static_cast<size_t>(i)], time_, *v);
    dirty_ = true;
    return binding;
}

void Sequencer::removeEntity(int binding) {
    if (binding < 0 || binding >= static_cast<int>(seq_.bindings.size())) return;
    const seq::Binding b = seq_.bindings[static_cast<size_t>(binding)];
    std::erase_if(seq_.tracks, [&](const seq::Track& t) { return t.target.same(b); });
    seq_.bindings.erase(seq_.bindings.begin() + binding);
    selected_.reset(), selectedTrack_ = -1, dirty_ = needApply_ = true;
}

void Sequencer::propertyMenu(EditorContext& ctx, entt::entity e, const std::string& component) {
    if (e == entt::null || !ctx.scene.registry().valid(e)) return (void)ImGui::TextDisabled("It isn't in the level");
    const json all = scene_io::componentsJson(ctx.scene, e);
    const EntityId id = ctx.scene.idOf(e);
    const auto items = [&](const std::string& comp, const json& j) {
        std::vector<std::pair<std::string, const json*>> props;
        leaves(comp, j, "", props);
        for (const auto& [prop, value] : props) {
            const bool has = std::ranges::any_of(seq_.tracks, [&](const seq::Track& t) { return t.target.id == id && t.component == comp && t.property == prop; });
            if (!ImGui::MenuItem(prop.c_str(), value->dump().substr(0, 32).c_str(), false, !has)) continue;
            if (const int i = addTrack(ctx, e, comp, prop); i >= 0) {
                seq::Track& t = seq_.tracks[static_cast<size_t>(i)];
                if (const auto v = seq::read({ctx.scene}, t)) key(t, time_, *v);
                selectedTrack_ = i;
            }
        }
        return !props.empty();
    };
    if (!component.empty()) {
        if (const auto it = all.find(component); it == all.end() || !items(component, *it)) ImGui::TextDisabled("Nothing here to animate");
        return;
    }
    for (auto it = all.begin(); it != all.end(); ++it) {
        if (skipped(it.key())) continue;
        std::vector<std::pair<std::string, const json*>> props;
        leaves(it.key(), *it, "", props);
        if (props.empty() || !ImGui::BeginMenu(it.key().c_str())) continue;
        items(it.key(), *it);
        ImGui::EndMenu();
    }
}

void Sequencer::addTrackMenu(EditorContext& ctx) {
    if (!ImGui::BeginPopup("##addTrack")) return;
    const entt::entity e = ctx.selection.primary();
    if (e == entt::null || !ctx.scene.registry().valid(e)) {
        ImGui::TextDisabled("Select something in the level to animate it");
        ImGui::EndPopup();
        return;
    }
    const auto* tag = ctx.scene.registry().try_get<Tag>(e);
    const std::string name = tag ? tag->name : std::string("it");
    const bool in = std::ranges::any_of(seq_.bindings, [&](const seq::Binding& b) { return b.id == ctx.scene.idOf(e); });
    if (ImGui::MenuItem(("Add " + name).c_str(), nullptr, false, !in)) {
        const int b = addEntity(ctx, e);
        std::erase(collapsed_, groupKey(b));
    }
    ImGui::SetItemTooltip("Its row, with Transform's tracks keyed here; its row's + adds more");
    ImGui::Separator();
    const bool camera = ctx.scene.registry().all_of<CameraComponent>(e);
    if (ImGui::MenuItem("Camera Cut to it here", nullptr, false, camera)) {
        seq::CameraCut cut{time_, {ctx.scene.idOf(e), {}, tag ? tag->name : std::string{}}};
        std::erase_if(seq_.cuts, [&](const seq::CameraCut& c) { return std::fabs(c.time - time_) < 0.5f / seq_.fps; });
        seq_.cuts.insert(std::ranges::upper_bound(seq_.cuts, time_, {}, &seq::CameraCut::time), cut);
        dirty_ = needApply_ = true;
    }
    if (!camera) ImGui::SetItemTooltip("Select a camera (an entity with a Camera)");
    ImGui::EndPopup();
}

size_t Sequencer::key(seq::Track& t, float time, const seq::Value& v) {
    // A track's first key takes the Sequencer's choice; later ones their neighbour's (how that stretch moves).
    return seq::setKey(t, time, v, 1.0f / seq_.fps, t.keys.empty() && t.kind != seq::Kind::Bool ? std::optional(newKeys) : std::nullopt);
}

void Sequencer::select(EditorContext& ctx, entt::entity e) {
    if (e == entt::null) return;
    ctx.selection.set(e);
    // Its Inspector tab to the front (without taking the focus: the Sequencer's keys stay the Sequencer's).
    if (ImGuiWindow* w = ImGui::FindWindowByName("Inspector"); w && w->DockNode && w->DockNode->TabBar) w->DockNode->TabBar->NextSelectedTabId = w->TabId;
}

std::string Sequencer::groupKey(int binding, const std::string& component) const {
    const seq::Binding& b = seq_.bindings[static_cast<size_t>(binding)];
    return b.id.str() + "/" + b.path + "|" + component;
}

std::vector<Sequencer::Row> Sequencer::rows() const {
    std::vector<Row> out{{Row::Type::Cut}};
    for (int bi = 0; bi < static_cast<int>(seq_.bindings.size()); ++bi) {
        out.push_back({Row::Type::Entity, bi});
        if (std::ranges::contains(collapsed_, groupKey(bi))) continue;
        if (std::ranges::any_of(seq_.clips, [&](const seq::ClipSection& c) { return c.target.same(seq_.bindings[static_cast<size_t>(bi)]); }))
            out.push_back({Row::Type::Animation, bi});
        std::vector<std::string> comps; // in the order their first track was added
        for (const seq::Track& t : seq_.tracks)
            if (t.target.same(seq_.bindings[static_cast<size_t>(bi)]) && !std::ranges::contains(comps, t.component)) comps.push_back(t.component);
        for (const std::string& comp : comps) {
            out.push_back({Row::Type::Component, bi, comp});
            if (std::ranges::contains(collapsed_, groupKey(bi, comp))) continue;
            for (int ti = 0; ti < static_cast<int>(seq_.tracks.size()); ++ti)
                if (const seq::Track& t = seq_.tracks[static_cast<size_t>(ti)]; t.target.same(seq_.bindings[static_cast<size_t>(bi)]) && t.component == comp)
                    out.push_back({Row::Type::Track, bi, comp, ti});
        }
    }
    return out;
}

void Sequencer::keyStrip(EditorContext& ctx) {
    (void)ctx;
    if (!selected_ || selected_->track < 0 || selected_->track >= static_cast<int>(seq_.tracks.size())) return;
    seq::Track& t = seq_.tracks[static_cast<size_t>(selected_->track)];
    if (selected_->key < 0 || selected_->key >= static_cast<int>(t.keys.size())) return;
    seq::Key& k = t.keys[static_cast<size_t>(selected_->key)];
    bool changed = false;
    ImGui::PushID("##key");
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Key");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80);
    float when = k.time;
    if (ui::DragFloat("##t", &when, 0.01f, 0.0f, seq_.length, "%.3f s")) k.time = std::clamp(when, 0.0f, seq_.length), changed = true;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(260);
    switch (t.kind) {
    case seq::Kind::Bool: {
        bool on = k.value.v[0] > 0.5f;
        if (ImGui::Checkbox("##v", &on)) k.value.v[0] = on ? 1.0f : 0.0f, changed = true;
        break;
    }
    case seq::Kind::Float:
    case seq::Kind::Int: changed |= ui::DragFloat("##v", &k.value.v[0], 0.01f); break;
    case seq::Kind::Vec3: changed |= ImGui::DragFloat3("##v", k.value.v.data(), 0.01f); break;
    case seq::Kind::Vec4: changed |= ImGui::DragFloat4("##v", k.value.v.data(), 0.01f); break;
    case seq::Kind::Color: {
        float c[4]{k.value.v[0] / 255, k.value.v[1] / 255, k.value.v[2] / 255, k.value.v[3] / 255};
        if (ImGui::ColorEdit4("##v", c)) {
            for (int i = 0; i < 4; ++i) k.value.v[static_cast<size_t>(i)] = c[i] * 255;
            changed = true;
        }
        break;
    }
    case seq::Kind::Quat: {
        const Vector3 e = Vector3Scale(QuaternionToEuler({k.value.v[0], k.value.v[1], k.value.v[2], k.value.v[3]}), RAD2DEG);
        float deg[3]{e.x, e.y, e.z};
        if (ImGui::DragFloat3("##v", deg, 0.5f, 0, 0, "%.1f deg")) {
            const Quaternion q = QuaternionFromEuler(deg[0] * DEG2RAD, deg[1] * DEG2RAD, deg[2] * DEG2RAD);
            k.value.v = {q.x, q.y, q.z, q.w};
            changed = true;
        }
        break;
    }
    }
    ImGui::SameLine();
    static constexpr const char* kInterps[]{"Constant", "Linear", "Smooth"};
    int interp = static_cast<int>(k.interp);
    ImGui::SetNextItemWidth(100);
    if (ImGui::Combo("##i", &interp, kInterps, 3)) k.interp = static_cast<seq::Interp>(interp), changed = true;
    ImGui::SetItemTooltip("How it gets from this key to the next");
    ImGui::PopID();
    if (changed) {
        const seq::Key edited = k;
        std::ranges::stable_sort(t.keys, {}, &seq::Key::time);
        selected_->key = static_cast<int>(std::ranges::find_if(t.keys, [&](const seq::Key& x) { return x.time == edited.time && x.value == edited.value; }) - t.keys.begin());
        dirty_ = needApply_ = true;
    }
}

void Sequencer::timeline(EditorContext& ctx) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImGuiStyle& style = ImGui::GetStyle();
    const float left = 300.0f, rulerH = 22.0f, rowH = ImGui::GetFrameHeight() + 4.0f, indent = 16.0f;
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float width = std::max(ImGui::GetContentRegionAvail().x, left + 200.0f);
    const float x0 = origin.x + left + 18.0f, x1 = origin.x + width - 12.0f;
    const float pps = (x1 - x0) / std::max(seq_.length, 1e-3f); // pixels per second
    const auto tx = [&](float t) { return x0 + t * pps; };
    const auto xt = [&](float x) { return (x - x0) / pps; };
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const std::vector<Row> list = rows();
    const float bottom = origin.y + rulerH + static_cast<float>(list.size()) * rowH;

    // Ruler: seconds labelled, frames ticked when there's room; drag to scrub.
    dl->AddRectFilled({x0 - 10, origin.y}, {x1 + 10, origin.y + rulerH}, ImGui::GetColorU32(ImGuiCol_FrameBg));
    float step = 0.1f;
    for (const float s : {0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 5.0f, 10.0f, 30.0f, 60.0f})
        if ((step = s) * pps >= 60.0f) break;
    if (pps / seq_.fps >= 6.0f)
        for (int f = 0; f <= static_cast<int>(seq_.length * seq_.fps); ++f) dl->AddLine({tx(f / seq_.fps), origin.y + rulerH - 4}, {tx(f / seq_.fps), origin.y + rulerH}, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    for (float s = 0.0f; s <= seq_.length + 1e-4f; s += step) {
        dl->AddLine({tx(s), origin.y + 8}, {tx(s), origin.y + rulerH}, ImGui::GetColorU32(ImGuiCol_Text));
        dl->AddText({tx(s) + 3, origin.y + 2}, ImGui::GetColorU32(ImGuiCol_TextDisabled), std::format("{:g}", std::round(s * 100.0f) / 100.0f).c_str());
    }
    ImGui::SetCursorScreenPos({x0 - 10, origin.y});
    ImGui::InvisibleButton("##ruler", {x1 - x0 + 20, rulerH});
    if (ImGui::IsItemActive()) setTime(snap(xt(mouse.x))), playing_ = false;

    // A fold arrow for entity / component rows; returns true when it was clicked.
    const auto fold = [&](const std::string& key) {
        const bool closed = std::ranges::contains(collapsed_, key);
        ImGui::PushStyleColor(ImGuiCol_Button, 0);
        const bool clicked = ImGui::ArrowButton("##fold", closed ? ImGuiDir_Right : ImGuiDir_Down);
        ImGui::PopStyleColor();
        if (clicked) closed ? (void)std::erase(collapsed_, key) : collapsed_.push_back(key);
        return clicked;
    };
    bool changedRows = false; // a row went away: stop drawing this frame's (stale) list
    for (size_t row = 0; row < list.size() && !changedRows; ++row) {
        const Row& rw = list[row];
        const float y = origin.y + rulerH + static_cast<float>(row) * rowH;
        const bool cutRow = rw.type == Row::Type::Cut, trackRow = rw.type == Row::Type::Track;
        const int ti = rw.track;
        const seq::Binding* b = rw.binding >= 0 ? &seq_.bindings[static_cast<size_t>(rw.binding)] : nullptr;
        if (rw.type == Row::Type::Entity) {
            const entt::entity e = seq::resolve({ctx.scene}, *b);
            const bool picked = e != entt::null && ctx.selection.contains(e); // selected in the level: its row stands out
            dl->AddRectFilled({origin.x, y}, {x1 + 10, y + rowH}, picked ? ImGui::GetColorU32(ImGuiCol_Header) : ImGui::GetColorU32(ImGuiCol_FrameBg, 0.8f));
        }
        else if (row % 2) dl->AddRectFilled({origin.x, y}, {x1 + 10, y + rowH}, ImGui::GetColorU32(ImGuiCol_TableRowBgAlt));
        if (trackRow && ti == selectedTrack_) dl->AddRectFilled({origin.x, y}, {x1 + 10, y + rowH}, ImGui::GetColorU32(ImGuiCol_Header, 0.5f));
        ImGui::PushID(static_cast<int>(row));
        ImGui::SetCursorScreenPos({origin.x + style.FramePadding.x, y + 2});
        switch (rw.type) {
        case Row::Type::Cut:
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(ImColor(kCutColor), "Camera Cuts");
            ImGui::SetItemTooltip("Select a camera, + Track > Camera Cut to it here");
            break;
        case Row::Type::Entity: {
            fold(groupKey(rw.binding));
            ImGui::SameLine(0, 2);
            ImGui::AlignTextToFramePadding();
            const std::string name = label(ctx, *b);
            ImGui::TextUnformatted(name.c_str());
            if (ImGui::IsItemClicked())
                select(ctx, seq::resolve({ctx.scene}, *b));
            ImGui::SetItemTooltip("%s (click: select it in the level)", name.c_str());
            ImGui::SetCursorScreenPos({origin.x + left - 48, y + 2});
            if (ImGui::SmallButton("+")) ImGui::OpenPopup("##addProp");
            ImGui::SetItemTooltip("Animate another of its properties");
            if (ImGui::BeginPopup("##addProp")) {
                const entt::entity who = seq::resolve({ctx.scene}, *b);
                if (who != entt::null && ctx.scene.registry().all_of<Animator>(who) && ImGui::BeginMenu("Animation")) {
                    clipMenu(ctx, who, rw.binding);
                    ImGui::EndMenu();
                }
                propertyMenu(ctx, who, {});
                ImGui::EndPopup();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) removeEntity(rw.binding), changedRows = true;
            ImGui::SetItemTooltip("Take it (and all its tracks) out of the sequence");
            break;
        }
        case Row::Type::Component: {
            ImGui::SetCursorScreenPos({origin.x + style.FramePadding.x + indent, y + 2});
            fold(groupKey(rw.binding, rw.component));
            ImGui::SameLine(0, 2);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(rw.component.c_str());
            ImGui::SetCursorScreenPos({origin.x + left - 48, y + 2});
            if (ImGui::SmallButton("+")) ImGui::OpenPopup("##addProp");
            ImGui::SetItemTooltip("Animate another %s property", rw.component.c_str());
            if (ImGui::BeginPopup("##addProp")) {
                propertyMenu(ctx, seq::resolve({ctx.scene}, *b), rw.component);
                ImGui::EndPopup();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) {
                std::erase_if(seq_.tracks, [&](const seq::Track& t) { return t.target.same(*b) && t.component == rw.component; });
                selected_.reset(), selectedTrack_ = -1, dirty_ = needApply_ = changedRows = true;
            }
            ImGui::SetItemTooltip("Remove its %s tracks", rw.component.c_str());
            break;
        }
        case Row::Type::Animation: {
            ImGui::SetCursorScreenPos({origin.x + style.FramePadding.x + indent, y + 2});
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted("Animation");
            ImGui::SetCursorScreenPos({origin.x + left - 48, y + 2});
            if (ImGui::SmallButton("+")) ImGui::OpenPopup("##addClip");
            ImGui::SetItemTooltip("Play another clip from the playhead");
            if (ImGui::BeginPopup("##addClip")) {
                clipMenu(ctx, seq::resolve({ctx.scene}, *b), rw.binding);
                ImGui::EndPopup();
            }
            break;
        }
        case Row::Type::Track: {
            seq::Track& t = seq_.tracks[static_cast<size_t>(ti)];
            ImGui::SetCursorScreenPos({origin.x + style.FramePadding.x + indent * 2.5f, y + 2});
            bool on = !t.muted;
            if (ImGui::Checkbox("##on", &on)) t.muted = !on, dirty_ = needApply_ = true;
            ImGui::SetItemTooltip("Off: mute this track");
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(t.property.c_str());
            if (ImGui::IsItemClicked()) {
                selectedTrack_ = ti;
                select(ctx, seq::resolve({ctx.scene}, t.target));
            }
            ImGui::SetItemTooltip("%s  %s.%s", label(ctx, t.target).c_str(), t.component.c_str(), t.property.c_str());
            if (ImGui::BeginPopupContextItem("##trackMenu")) {
                selectedTrack_ = ti;
                ImGui::TextDisabled("All its keys:");
                for (const auto& [name, mode] : {std::pair{"Smooth", seq::Interp::Smooth}, std::pair{"Linear", seq::Interp::Linear}, std::pair{"Constant", seq::Interp::Constant}})
                    if (ImGui::MenuItem(name)) {
                        for (seq::Key& k : t.keys) k.interp = mode;
                        dirty_ = needApply_ = true;
                    }
                ImGui::Separator();
                if (ImGui::MenuItem("Delete track", "Del")) {
                    seq_.tracks.erase(seq_.tracks.begin() + ti);
                    selectedTrack_ = -1, selected_.reset(), dirty_ = needApply_ = changedRows = true;
                }
                ImGui::EndPopup();
            }
            ImGui::SetCursorScreenPos({origin.x + left - 62, y + 2});
            if (ImGui::SmallButton("Key")) {
                if (const auto v = seq::read({ctx.scene}, t)) key(t, time_, *v), dirty_ = true;
            }
            ImGui::SetItemTooltip("Key what it is now at the playhead");
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) {
                seq_.tracks.erase(seq_.tracks.begin() + ti);
                if (selectedTrack_ == ti) selectedTrack_ = -1;
                selected_.reset(), dirty_ = needApply_ = changedRows = true;
            }
            ImGui::SetItemTooltip("Remove the track");
            break;
        }
        }
        if (changedRows) {
            ImGui::PopID();
            break;
        }

        if (rw.type == Row::Type::Animation) { // its clips as bars
            animationRow(ctx, rw.binding, y, rowH, x0, x1, pps);
            ImGui::PopID();
            continue;
        }
        const float cy = y + rowH * 0.5f, r = rowH * 0.3f;
        if (!cutRow && !trackRow) { // a group: its tracks' keys, summed up (click one: the playhead goes there)
            std::vector<float> times;
            for (const seq::Track& t : seq_.tracks)
                if (t.target.same(*b) && (rw.component.empty() || t.component == rw.component))
                    for (const seq::Key& k : t.keys) times.push_back(k.time);
            std::ranges::sort(times);
            times.erase(std::unique(times.begin(), times.end(), [&](float a, float c2) { return std::fabs(a - c2) < 0.5f / seq_.fps; }), times.end());
            ImGui::SetCursorScreenPos({x0 - 8, y});
            ImGui::InvisibleButton("##sum", {x1 - x0 + 16, rowH});
            if (ImGui::IsItemClicked())
                for (const float t : times)
                    if (std::fabs(mouse.x - tx(t)) <= r + 2) setTime(t), playing_ = false;
            for (const float t : times) diamond(dl, {tx(t), cy}, r * 0.8f, IM_COL32(170, 170, 180, 255), seq::Interp::Smooth);
            ImGui::PopID();
            continue;
        }

        // Keys: click to select, drag to move (on the frame grid), double-click to add, right-click for options.
        ImGui::SetCursorScreenPos({x0 - 8, y});
        ImGui::InvisibleButton("##keys", {x1 - x0 + 16, rowH});
        const bool hovered = ImGui::IsItemHovered();
        const auto count = cutRow ? seq_.cuts.size() : seq_.tracks[static_cast<size_t>(ti)].keys.size();
        const auto timeOf = [&](size_t k) { return cutRow ? seq_.cuts[k].time : seq_.tracks[static_cast<size_t>(ti)].keys[k].time; };
        int under = -1;
        for (size_t k = 0; k < count; ++k)
            if (std::fabs(mouse.x - tx(timeOf(k))) <= r + 2 && hovered) under = static_cast<int>(k);
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left) || ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            if (!cutRow && selectedTrack_ != ti) select(ctx, seq::resolve({ctx.scene}, seq_.tracks[static_cast<size_t>(ti)].target));
            if (!cutRow) selectedTrack_ = ti;
            if (under >= 0) selected_ = KeyRef{cutRow ? -1 : ti, under}, draggingKey_ = ImGui::IsItemClicked(ImGuiMouseButton_Left);
            else selected_.reset();
            if (under >= 0) setTime(timeOf(static_cast<size_t>(under)));
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right) && under >= 0) ImGui::OpenPopup("##keyMenu");
        }
        if (hovered && under < 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !cutRow) {
            seq::Track& t = seq_.tracks[static_cast<size_t>(ti)];
            const float when = snap(xt(mouse.x));
            const size_t k = key(t, when, t.keys.empty() ? seq::read({ctx.scene}, t).value_or(seq::Value{}) : seq::sample(t, when));
            selected_ = KeyRef{ti, static_cast<int>(k)}, dirty_ = true;
        }
        if (ImGui::IsItemActive() && draggingKey_ && selected_ && selected_->track == (cutRow ? -1 : ti) && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
            const float when = snap(xt(mouse.x));
            if (cutRow) {
                seq_.cuts[static_cast<size_t>(selected_->key)].time = when;
                const seq::CameraCut moved = seq_.cuts[static_cast<size_t>(selected_->key)];
                std::ranges::stable_sort(seq_.cuts, {}, &seq::CameraCut::time);
                selected_->key = static_cast<int>(std::ranges::find_if(seq_.cuts, [&](const seq::CameraCut& c) { return c.time == moved.time && c.camera.id == moved.camera.id; }) - seq_.cuts.begin());
            } else {
                auto& keys = seq_.tracks[static_cast<size_t>(ti)].keys;
                keys[static_cast<size_t>(selected_->key)].time = when;
                const seq::Key moved = keys[static_cast<size_t>(selected_->key)];
                std::ranges::stable_sort(keys, {}, &seq::Key::time);
                selected_->key = static_cast<int>(std::ranges::find_if(keys, [&](const seq::Key& x) { return x.time == moved.time && x.value == moved.value; }) - keys.begin());
            }
            time_ = when, dirty_ = needApply_ = true;
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) draggingKey_ = false;
        if (ImGui::BeginPopup("##keyMenu")) {
            if (!cutRow && selected_ && selected_->key < static_cast<int>(seq_.tracks[static_cast<size_t>(ti)].keys.size())) {
                seq::Key& k = seq_.tracks[static_cast<size_t>(ti)].keys[static_cast<size_t>(selected_->key)];
                for (const auto& [name, mode] : {std::pair{"Smooth", seq::Interp::Smooth}, std::pair{"Linear", seq::Interp::Linear}, std::pair{"Constant", seq::Interp::Constant}})
                    if (ImGui::MenuItem(name, nullptr, k.interp == mode)) k.interp = mode, dirty_ = needApply_ = true;
                ImGui::Separator();
            }
            if (ImGui::MenuItem("Delete", "Del") && selected_) {
                if (cutRow) seq_.cuts.erase(seq_.cuts.begin() + selected_->key);
                else {
                    auto& keys = seq_.tracks[static_cast<size_t>(ti)].keys;
                    keys.erase(keys.begin() + selected_->key);
                }
                selected_.reset(), dirty_ = needApply_ = true;
            }
            ImGui::EndPopup();
        }
        // Draw them (cuts: a marker and the camera's name until the next cut). The count may have changed in the menu.
        const auto drawn = cutRow ? seq_.cuts.size() : seq_.tracks[static_cast<size_t>(ti)].keys.size();
        for (size_t k = 0; k < drawn; ++k) {
            const bool sel = selected_ && selected_->track == (cutRow ? -1 : ti) && selected_->key == static_cast<int>(k);
            const ImVec2 c{tx(timeOf(k)), cy};
            if (cutRow) {
                const float end = k + 1 < drawn ? tx(seq_.cuts[k + 1].time) : x1;
                dl->AddRectFilled({c.x, y + 3}, {end, y + rowH - 3}, IM_COL32(60, 90, 140, 160), 3.0f);
                dl->AddLine({c.x, y + 2}, {c.x, y + rowH - 2}, sel ? kKeySelected : kCutColor, 2.0f);
                dl->PushClipRect({c.x, y}, {end, y + rowH}, true);
                dl->AddText({c.x + 5, y + (rowH - ImGui::GetTextLineHeight()) * 0.5f}, IM_COL32_WHITE, label(ctx, seq_.cuts[k].camera).c_str());
                dl->PopClipRect();
            } else {
                diamond(dl, c, r, sel ? kKeySelected : kKeyColor, seq_.tracks[static_cast<size_t>(ti)].keys[k].interp);
            }
        }
        ImGui::PopID();
    }
    // The playhead.
    dl->AddLine({tx(time_), origin.y}, {tx(time_), bottom}, IM_COL32(230, 70, 70, 255), 2.0f);
    dl->AddTriangleFilled({tx(time_) - 6, origin.y}, {tx(time_) + 6, origin.y}, {tx(time_), origin.y + 8}, IM_COL32(230, 70, 70, 255));
    ImGui::SetCursorScreenPos({origin.x, bottom + 4});
    ImGui::Dummy({width, 1});
    if (seq_.bindings.empty())
        ImGui::TextDisabled("Select something, then + Track > Add it (or turn on Auto-key and just change it). Double-click a row to add a key; drag keys to move them.");
}

} // namespace editor
