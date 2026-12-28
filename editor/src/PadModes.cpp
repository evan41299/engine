#include "PadModes.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>

#include <raymath.h>

#include "CoopHistory.hpp"
#include "ViewportTools.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"
#include "engine/scene/SceneSerializer.hpp"

namespace editor {

using namespace eng;

namespace {
constexpr float kSteps[]{0.01f, 0.1f, 0.25f, 0.5f, 1.0f};
constexpr const char* kStepNames[]{"1 cm", "10 cm", "25 cm", "50 cm", "1 m"};
constexpr float kSnapAngle = 15.0f;
constexpr float kTapTime = 0.25f; // a trigger let go before this: a tap
constexpr Color kTints[]{WHITE, {230, 70, 60, 255}, {240, 150, 50, 255}, {240, 215, 70, 255}, {90, 190, 90, 255}, {70, 190, 210, 255},
                         {70, 110, 220, 255}, {160, 90, 200, 255}, {140, 140, 140, 255}, {40, 40, 45, 255}};
constexpr const char* kTintNames[]{"white", "red", "orange", "yellow", "green", "cyan", "blue", "purple", "grey", "black"};
constexpr Color kLightColours[]{{255, 190, 130, 255}, {255, 245, 235, 255}, {175, 205, 255, 255}};
constexpr const char* kLightColourNames[]{"warm", "neutral", "cool"};

/// The level axis (+-X or +-Z) nearest a horizontal direction.
Vector3 levelAxis(Vector3 d) {
    return std::abs(d.x) >= std::abs(d.z) ? Vector3{d.x >= 0.0f ? 1.0f : -1.0f, 0, 0} : Vector3{0, 0, d.z >= 0.0f ? 1.0f : -1.0f};
}

entt::entity valid(const Scene& s, entt::entity e) { return e != entt::null && s.registry().valid(e) ? e : entt::null; }

std::string nameOf(const Scene& s, entt::entity e) {
    const auto* tag = s.registry().try_get<Tag>(e);
    return tag ? tag->name : std::string("it");
}
} // namespace

const char* padModeName(PadMode m) noexcept {
    switch (m) {
    case PadMode::Build: return "Build";
    case PadMode::Precise: return "Precise";
    case PadMode::Paint: return "Paint";
    case PadMode::Light: return "Light";
    case PadMode::Terrain: return "Terrain";
    case PadMode::Shape: return "Shape";
    }
    return "";
}

bool holdRing(float& held, bool down, float dt, ImDrawList& dl, ImVec2 at, ImU32 color) {
    if (!down) return held = 0.0f, false;
    if (held < 0.0f) return false; // done: waiting for B to come up
    held += dt;
    const float t = std::min(held / kHoldDelete, 1.0f);
    if (held > 0.08f) { // a ring filling round the crosshair
        dl.PathArcTo(at, 22.0f, -1.5707963f, -1.5707963f + t * 6.2831853f, 32);
        dl.PathStroke(color, 0, 4.0f);
    }
    if (t < 1.0f) return false;
    held = -1.0f;
    return true;
}

entt::entity duplicateEntity(Scene& scene, entt::entity e) {
    auto& reg = scene.registry();
    const entt::entity copy = scene_io::instantiate(scene, scene_io::entityToJson(scene, e));
    if (const entt::entity parent = hierarchy::parentOf(reg, e); parent != entt::null) reg.emplace<Parent>(copy, parent); // local pose copied as-is
    return copy;
}

void PadModes::setMode(PadMode m, PadTarget* t) {
    if (t) flush(*t);
    mode_ = m, wheel_ = false, scaling_ = false, painted_ = entt::null, rtHeld_ = ltHeld_ = -1.0f;
    if (!t) return;
    switch (m) {
    case PadMode::Build: t->say("Build"); break;
    case PadMode::Precise: t->say(t->selected != entt::null ? "Precise: the left stick nudges it" : "Precise: pick something (A)"); break;
    case PadMode::Paint: t->say("Paint: A paints with " + (materials(t->scene)[static_cast<size_t>(material_)].empty() ? std::string("the default material") : materials(t->scene)[static_cast<size_t>(material_)])); break;
    case PadMode::Light: t->say("Light: A selects or places a light"); break;
    case PadMode::Terrain: t->say("Terrain: coming soon"); break;
    case PadMode::Shape: t->say("Shape (modeling): coming soon"); break;
    }
}

bool PadModes::wheel(EditorGamepad& in, PadTarget& t, ImVec2 c) {
    if (!wheel_) {
        if (!in.pressed(GAMEPAD_BUTTON_RIGHT_THUMB)) return false;
        wheel_ = true, hover_ = static_cast<int>(mode_);
        return true;
    }
    const Vector2 s = in.rightStick();
    if (EditorGamepad::len(s) > 0.5f) { // the slice it points at (Build at the top, clockwise)
        const float a = std::atan2(s.x, -s.y); // 0 up, clockwise
        hover_ = (static_cast<int>(std::lround(a / (6.2831853f / kPadModeCount))) + kPadModeCount) % kPadModeCount;
    }
    if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN) || in.pressed(GAMEPAD_BUTTON_RIGHT_THUMB)) setMode(static_cast<PadMode>(hover_), &t);
    else if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT)) wheel_ = false;
    if (!wheel_) return true;
    ImDrawList& dl = t.draw;
    constexpr float r0 = 46.0f, r1 = 118.0f;
    dl.AddCircleFilled(c, r1 + 6.0f, IM_COL32(10, 12, 16, 200), 48);
    for (int i = 0; i < kPadModeCount; ++i) {
        const float mid = -1.5707963f + static_cast<float>(i) * 6.2831853f / kPadModeCount, half = 3.14159265f / kPadModeCount - 0.03f;
        const bool on = i == hover_, soon = i >= static_cast<int>(PadMode::Terrain);
        dl.PathArcTo(c, r1, mid - half, mid + half, 12);
        dl.PathArcTo(c, r0, mid + half, mid - half, 8);
        dl.PathFillConvex(on ? t.color : IM_COL32(45, 50, 60, 230));
        const char* name = padModeName(static_cast<PadMode>(i));
        const ImVec2 ts = ImGui::CalcTextSize(name), at{c.x + std::cos(mid) * (r0 + r1) * 0.5f - ts.x / 2.0f, c.y + std::sin(mid) * (r0 + r1) * 0.5f - ts.y / 2.0f};
        dl.AddText(at, on ? IM_COL32(15, 15, 20, 255) : soon ? IM_COL32(140, 140, 150, 255) : IM_COL32(235, 235, 240, 255), name);
    }
    const char* hint = "A pick   B close";
    const ImVec2 hs = ImGui::CalcTextSize(hint);
    dl.AddText({c.x - hs.x / 2.0f, c.y - hs.y / 2.0f}, IM_COL32(200, 200, 210, 255), hint);
    return true;
}

bool PadModes::holdsLeftStick(bool hasSelection) const noexcept { return mode_ == PadMode::Precise && hasSelection && rtHeld_ < kTapTime; }

void PadModes::begin(PadTarget& t, entt::entity e, const char* label) {
    if (gestureOn_ && gesture_ == e && gestureLabel_ == label) return;
    flush(t);
    gesture_ = e, gestureLabel_ = label, gestureOn_ = true;
    gestureBefore_ = e != entt::null ? CoopHistory::capture(t.scene, e) : std::string{};
}

void PadModes::flush(PadTarget& t) {
    if (!gestureOn_) return;
    gestureOn_ = false;
    if (gesture_ == entt::null || t.scene.registry().valid(gesture_)) t.edited(gesture_, gestureBefore_, gestureLabel_ + (gesture_ != entt::null ? " " + nameOf(t.scene, gesture_) : ""));
}

bool PadModes::update(EditorGamepad& in, PadTarget& t, float dt) {
    if (mode_ == PadMode::Build) return false;
    t.selected = valid(t.scene, t.selected);
    switch (mode_) {
    case PadMode::Precise: precise(in, t, dt); break;
    case PadMode::Paint: paint(in, t, dt); break;
    case PadMode::Light: light(in, t, dt); break;
    default: // to come: say so on a button
        for (const int b : {GAMEPAD_BUTTON_RIGHT_FACE_DOWN, GAMEPAD_BUTTON_RIGHT_FACE_LEFT, GAMEPAD_BUTTON_RIGHT_FACE_UP})
            if (in.pressed(b)) t.say(std::string(padModeName(mode_)) + " mode is coming soon (R3: another mode)");
        if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT)) setMode(PadMode::Build, &t);
        break;
    }
    return true;
}

void PadModes::precise(EditorGamepad& in, PadTarget& t, float dt) {
    auto& reg = t.scene.registry();
    // B: held deletes it, a tap goes back to Build
    const float bWas = bHeld_;
    if (holdRing(bHeld_, in.down(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT), dt, t.draw, t.crosshair, IM_COL32(235, 80, 70, 255))) {
        if (const entt::entity e = t.selected != entt::null ? t.selected : t.aimed(false); e != entt::null && t.free(e)) flush(t), t.remove(e), t.selected = entt::null;
        return;
    }
    if (!in.down(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT) && bWas > 0.0f) return setMode(PadMode::Build, &t);
    if (bHeld_ != 0.0f) return;
    const entt::entity e = t.selected;
    if (e == entt::null || !t.free(e)) {
        if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN))
            if (const entt::entity a = t.aimed(false); a != entt::null) t.selected = a, t.say("Precise: " + nameOf(t.scene, a) + "   the left stick nudges it");
        return;
    }
    const float step = kSteps[step_];
    const Vector3 f = Vector3Subtract(t.view.target, t.view.position);
    const Vector3 forward = levelAxis({f.x, 0, f.z}), right = levelAxis({-f.z, 0, f.x});
    const auto move = [&](Vector3 by, const char* label) {
        begin(t, e, label);
        hierarchy::setWorldPosition(reg, e, Vector3Add(hierarchy::worldPose(reg, e).position, by));
    };
    const auto turn = [&](float degrees) {
        begin(t, e, "Turn");
        const auto pose = hierarchy::worldPose(reg, e);
        hierarchy::setWorldPose(reg, e, pose.position, QuaternionMultiply(QuaternionFromAxisAngle({0, 1, 0}, degrees * DEG2RAD), pose.rotation));
        flush(t);
    };
    // RT: a tap turns it, held flies (the left stick back to the camera); LT: a tap turns it the other way
    if (in.pressed(EditorGamepad::RT)) rtHeld_ = 0.0f;
    if (rtHeld_ >= 0.0f) {
        if (in.down(EditorGamepad::RT)) rtHeld_ += dt;
        else (rtHeld_ < kTapTime ? turn(kSnapAngle) : void()), rtHeld_ = -1.0f;
    }
    if (in.pressed(EditorGamepad::LT)) turn(-kSnapAngle);
    // The left stick: a step at a time along the level axis nearest the view (held: again and again), or scaling
    const Vector2 s = in.leftStick();
    if (rtHeld_ < kTapTime && EditorGamepad::len(s) > 0.5f) {
        const bool first = repeat_ <= -1.0f;
        repeat_ = first ? 0.3f : repeat_ - dt;
        if (first || repeat_ <= 0.0f) {
            if (!first) repeat_ = 0.09f;
            if (scaling_) {
                begin(t, e, "Scale");
                auto& tr = reg.get<TransformComponent>(e);
                const float k = std::abs(s.y) >= std::abs(s.x) ? (s.y < 0.0f ? 1.1f : 1.0f / 1.1f) : (s.x > 0.0f ? 1.1f : 1.0f / 1.1f);
                tr.scale = Vector3Scale(tr.scale, k);
            } else {
                lastStep_ = std::abs(s.x) > std::abs(s.y) ? Vector3Scale(right, s.x > 0.0f ? step : -step) : Vector3Scale(forward, s.y < 0.0f ? step : -step);
                move(lastStep_, "Nudge");
            }
        }
    } else if (repeat_ > -1.0f) {
        repeat_ = -1.0f;
        flush(t); // let go: one undo step for the whole nudge
    }
    if (in.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP) || in.pressed(GAMEPAD_BUTTON_LEFT_FACE_DOWN))
        move({0, in.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP) ? step : -step, 0}, "Raise"), flush(t);
    if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) {
        step_ = (step_ + 1) % static_cast<int>(std::size(kSteps));
        t.say(std::string("Step ") + kStepNames[step_]);
    }
    if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_UP)) {
        scaling_ = !scaling_;
        t.say(scaling_ ? "The left stick scales it (Y: back to moving)" : "The left stick nudges it");
    }
    if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_LEFT)) { // X: a copy a step over (again: a row, an array)
        flush(t);
        const Vector3 by = Vector3Length(lastStep_) > 1e-6f ? Vector3Scale(Vector3Normalize(lastStep_), step) : Vector3Scale(right, step);
        const entt::entity copy = duplicateEntity(t.scene, e);
        hierarchy::setWorldPosition(reg, copy, Vector3Add(hierarchy::worldPose(reg, copy).position, by));
        t.edited(copy, {}, "Duplicate " + nameOf(t.scene, e));
        t.selected = copy;
        t.say("Copy, " + std::string(kStepNames[step_]) + " over   (X again: another)");
    }
}

const std::vector<std::string>& PadModes::materials(const Scene& scene) {
    if (listed_) return materials_;
    listed_ = true;
    materials_ = {""}; // the default (MasterLit)
    std::error_code ec;
    const auto& root = scene.assets().root();
    for (auto it = std::filesystem::recursive_directory_iterator(root, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (it->is_regular_file(ec) && (name.ends_with(".mat.json") || name.ends_with(".material.glsl")))
            materials_.push_back(std::filesystem::relative(it->path(), root, ec).generic_string());
    }
    std::sort(materials_.begin() + 1, materials_.end());
    return materials_;
}

void PadModes::paint(EditorGamepad& in, PadTarget& t, float dt) {
    auto& reg = t.scene.registry();
    const auto& mats = materials(t.scene);
    material_ = std::clamp(material_, 0, static_cast<int>(mats.size()) - 1);
    const auto label = [&] { return mats[static_cast<size_t>(material_)].empty() ? std::string("default material") : mats[static_cast<size_t>(material_)]; };
    // B: held resets what's aimed at to the default look, a tap goes back to Build
    const float bWas = bHeld_;
    if (holdRing(bHeld_, in.down(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT), dt, t.draw, t.crosshair, IM_COL32(235, 180, 70, 255))) {
        if (const entt::entity e = t.aimed(whole_); e != entt::null && t.free(e)) {
            begin(t, e, "Reset look");
            for (const entt::entity x : hierarchy::subtree(reg, e))
                if (auto* mr = reg.try_get<MeshRenderer>(x); mr && (whole_ || x == e)) mr->material.clear(), mr->tint = WHITE;
            flush(t);
            t.say("Back to the default look");
        }
        return;
    }
    if (!in.down(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT) && bWas > 0.0f) return setMode(PadMode::Build, &t);
    if (bHeld_ != 0.0f) return;
    if (in.pressed(EditorGamepad::LT) || in.pressed(EditorGamepad::RT)) {
        const int n = static_cast<int>(mats.size());
        material_ = (material_ + (in.pressed(EditorGamepad::RT) ? 1 : n - 1)) % n;
        t.say("Material: " + label());
    }
    if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_LEFT)) {
        tint_ = (tint_ + 1) % static_cast<int>(std::size(kTints));
        t.say(std::string("Tint: ") + kTintNames[tint_]);
    }
    if (in.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP) || in.pressed(GAMEPAD_BUTTON_LEFT_FACE_DOWN)) {
        whole_ = in.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP);
        t.say(whole_ ? "Paints the whole thing" : "Paints the part");
    }
    if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_UP)) { // Y: the eyedropper
        if (const entt::entity e = t.aimed(false); e != entt::null)
            if (const auto* mr = reg.try_get<MeshRenderer>(e)) {
                const auto it = std::ranges::find(mats, mr->material);
                if (it == mats.end()) materials_.push_back(mr->material), material_ = static_cast<int>(materials_.size()) - 1;
                else material_ = static_cast<int>(it - mats.begin());
                tint_ = 0;
                for (int i = 0; i < static_cast<int>(std::size(kTints)); ++i)
                    if (ColorToInt(kTints[i]) == ColorToInt(mr->tint)) tint_ = i;
                t.say("Took " + label() + ", " + kTintNames[tint_]);
            }
    }
    // A: paint what's aimed at; held, sweep over more (each its own undo step)
    if (!in.down(GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) return void(painted_ = entt::null);
    const entt::entity e = t.aimed(whole_);
    if (e == entt::null || e == painted_ || !t.free(e)) return;
    painted_ = e;
    begin(t, e, "Paint");
    for (const entt::entity x : hierarchy::subtree(reg, e))
        if (auto* mr = reg.try_get<MeshRenderer>(x); mr && (whole_ || x == e)) mr->material = mats[static_cast<size_t>(material_)], mr->tint = kTints[tint_];
    flush(t);
}

void PadModes::light(EditorGamepad& in, PadTarget& t, float dt) {
    auto& reg = t.scene.registry();
    Light* l = t.selected != entt::null ? reg.try_get<Light>(t.selected) : nullptr;
    if (!l) t.selected = entt::null;
    // B: held deletes the light, a tap lets go of it (none: back to Build)
    const float bWas = bHeld_;
    if (holdRing(bHeld_, in.down(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT), dt, t.draw, t.crosshair, IM_COL32(235, 80, 70, 255))) {
        if (t.selected != entt::null && t.free(t.selected)) flush(t), t.remove(t.selected), t.selected = entt::null;
        return;
    }
    if (!in.down(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT) && bWas > 0.0f) return t.selected != entt::null ? void(t.selected = entt::null) : setMode(PadMode::Build, &t);
    if (bHeld_ != 0.0f) return;
    if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) { // A: the light aimed at, else a new one where it's aimed
        flush(t);
        const entt::entity a = t.aimed(false);
        if (a != entt::null && reg.all_of<Light>(a)) {
            t.selected = a;
            t.say("Light: RT / LT brighter / dimmer, X colour, D-pad range");
        } else {
            const Ray ray = GetScreenToWorldRayEx({t.viewSize.x / 2.0f, t.viewSize.y / 2.0f}, t.view, static_cast<int>(t.viewSize.x), static_cast<int>(t.viewSize.y));
            Vector3 at = Vector3Add(ray.position, Vector3Scale(ray.direction, 6.0f)), normal{0, 1, 0}; // nothing there: 6 m ahead
            if (const auto hit = viewport::raycastSurface(t.scene, ray)) at = hit->point, normal = hit->normal;
            const entt::entity e = t.scene.create("Light");
            reg.get<TransformComponent>(e).position = Vector3Add(at, Vector3Scale(normal, 0.6f));
            Light& nl = reg.emplace<Light>(e);
            nl.color = kLightColours[colour_];
            t.edited(e, {}, "Place light");
            t.selected = e;
            t.say("A new light: RT / LT brighter / dimmer, X colour, D-pad range");
        }
        return;
    }
    const float change = (in.down(EditorGamepad::RT) ? 1.0f : 0.0f) - (in.down(EditorGamepad::LT) ? 1.0f : 0.0f);
    if (change != 0.0f) {
        if (l && t.free(t.selected)) {
            begin(t, t.selected, "Brightness");
            l->intensity = std::clamp(l->intensity * std::exp(change * 1.6f * dt), 0.05f, 500.0f);
        } else if (!l) { // no light: the time of day
            begin(t, entt::null, "Time of day");
            auto& sky = t.scene.world().sky;
            sky.timeOfDay = std::fmod(sky.timeOfDay + change * 2.0f * dt + 24.0f, 24.0f);
        }
    } else {
        flush(t);
    }
    if (!l || !t.free(t.selected)) return;
    if (in.pressed(GAMEPAD_BUTTON_RIGHT_FACE_LEFT)) {
        colour_ = (colour_ + 1) % static_cast<int>(std::size(kLightColours));
        begin(t, t.selected, "Light colour");
        l->color = kLightColours[colour_];
        flush(t);
        t.say(std::string("Colour: ") + kLightColourNames[colour_]);
    }
    if (in.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP) || in.pressed(GAMEPAD_BUTTON_LEFT_FACE_DOWN)) {
        begin(t, t.selected, "Light range");
        l->range = std::clamp(l->range * (in.pressed(GAMEPAD_BUTTON_LEFT_FACE_UP) ? 1.25f : 0.8f), 0.5f, 200.0f);
        flush(t);
        t.say("Range " + std::to_string(static_cast<int>(std::lround(l->range))) + " m");
    }
}

void PadModes::drawChip(ImDrawList& dl, ImVec2 top, ImU32 color) const {
    std::string text = padModeName(mode_);
    switch (mode_) {
    case PadMode::Build: text += "   A pick / move   X copy   hold B delete   LT menu"; break;
    case PadMode::Precise:
        text += std::string("   step ") + kStepNames[step_] + (scaling_ ? "   stick: scale" : "   stick: nudge") + "   LT/RT turn   A step   X copy   Y scale";
        break;
    case PadMode::Paint: text += std::string("   tint ") + kTintNames[tint_] + (whole_ ? "   whole thing" : "   part") + "   A paint   Y take   X tint   LT/RT material"; break;
    case PadMode::Light: text += "   A select / place   RT/LT brightness   X colour   D-pad range"; break;
    default: text += "   (coming soon)"; break;
    }
    text += "   R3 modes";
    const ImVec2 ts = ImGui::CalcTextSize(text.c_str()), p{top.x - ts.x / 2.0f, top.y + 8.0f};
    dl.AddRectFilled({p.x - 10, p.y - 4}, {p.x + ts.x + 10, p.y + ts.y + 4}, IM_COL32(10, 12, 16, 170), 6.0f);
    dl.AddRectFilled({p.x - 10, p.y - 4}, {p.x - 6, p.y + ts.y + 4}, color, 2.0f);
    dl.AddText(p, IM_COL32(235, 235, 240, 255), text.c_str());
}

} // namespace editor
