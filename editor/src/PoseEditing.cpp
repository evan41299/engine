#include "PoseEditing.hpp"

#include <cmath>

#include <imgui.h>
// after imgui.h
#include <ImGuizmo.h>
#include <nlohmann/json.hpp>
#include <raymath.h>

#include <engine/anim/Animator.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Hierarchy.hpp>
#include <engine/scene/Scene.hpp>

#include "PlayChanges.hpp"
#include "ViewportTools.hpp"

using namespace eng;
using json = nlohmann::json;

namespace {

constexpr float kPickRadius = 9.0f; // pixels

bool shown(std::string_view bone) { return !bone.starts_with("ik_") && bone != "interaction" && bone != "center_of_mass" && bone.find("twist") == std::string_view::npos; }

Quaternion rotationOf(const Matrix& m) {
    Vector3 t, s;
    Quaternion q;
    MatrixDecompose(m, &t, &q, &s);
    return QuaternionNormalize(q);
}
Vector3 originOf(const Matrix& m) { return {m.m12, m.m13, m.m14}; }
json quatJson(Quaternion q) { return {q.x, q.y, q.z, q.w}; }
json vecJson(Vector3 v) { return {v.x, v.y, v.z}; }

/// The two bones above a hand or foot (IK chains), by the mannequin's names.
bool chainOf(const std::string& end, std::string& upper, std::string& lower) {
    const std::string side = end.size() > 2 ? end.substr(end.size() - 2) : "";
    if (end.starts_with("hand_")) return upper = "upperarm" + side, lower = "lowerarm" + side, true;
    if (end.starts_with("foot_")) return upper = "thigh" + side, lower = "calf" + side, true;
    return false;
}

} // namespace

bool PoseEditing::frame(Scene& scene, Selection& selection, const Camera3D& cam, Vector2 origin, Vector2 size, bool hovered) {
    auto& reg = scene.registry();
    const entt::entity e = selection.primary();
    if (e != entity_) entity_ = e, bone_.clear();
    if (!enabled || !reg.valid(e) || !reg.all_of<MeshRenderer>(e) || !anim::refresh(scene, e)) return bone_.clear(), false;
    const SkinPose& pose = reg.get<SkinPose>(e);
    const anim::Skeleton& skel = *pose.model->skeleton;
    const Model* model = scene.assets().get(reg.get<MeshRenderer>(e).model);
    if (!model || pose.bones.size() != skel.size()) return false;
    const Matrix meshWorld = meshMatrix(*model, reg.get<MeshRenderer>(e), hierarchy::worldMatrix(reg, e));
    const int w = static_cast<int>(size.x), h = static_cast<int>(size.y);
    const auto world = [&](size_t i) { return Vector3Transform(originOf(pose.bones[i]), meshWorld); };
    const auto onScreen = [&](Vector3 p) { const Vector2 s = GetWorldToScreenEx(p, cam, w, h); return ImVec2{origin.x + s.x, origin.y + s.y}; };
    const auto inFront = [&](Vector3 p) { return Vector3DotProduct(Vector3Subtract(p, cam.position), Vector3Subtract(cam.target, cam.position)) > 0.0f; };

    // The skeleton over the picture.
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const int picked = bone_.empty() ? -1 : skel.find(bone_);
    for (size_t i = 0; i < skel.size(); ++i) {
        if (!shown(skel.names[i])) continue;
        const Vector3 a = world(i);
        if (!inFront(a)) continue;
        const bool on = static_cast<int>(i) == picked;
        if (const int p = skel.parents[i]; p >= 0 && shown(skel.names[static_cast<size_t>(p)]))
            dl->AddLine(onScreen(world(static_cast<size_t>(p))), onScreen(a), on ? IM_COL32(255, 230, 120, 255) : IM_COL32(120, 220, 255, 190), on ? 3.0f : 1.5f);
        dl->AddCircleFilled(onScreen(a), on ? 5.5f : 3.5f, on ? IM_COL32(255, 230, 120, 255) : IM_COL32(120, 220, 255, 230));
    }

    bool used = false;
    if (picked >= 0) {
        const auto b = static_cast<size_t>(picked);
        std::string upper, lower;
        const bool ik = move && chainOf(bone_, upper, lower) && skel.find(upper) >= 0 && skel.find(lower) >= 0;
        const bool slide = move && (ik || skel.parents[b] < 0 || skel.parents[static_cast<size_t>(skel.parents[b])] < 0); // root, hips: move them
        ImGuizmo::PushID(this);
        ImGuizmo::SetOrthographic(false);
        ImGuizmo::SetDrawlist();
        ImGuizmo::SetRect(origin.x, origin.y, size.x, size.y);
        const float16 view = MatrixToFloatV(GetCameraMatrix(cam));
        const float16 proj = MatrixToFloatV(MatrixPerspective(cam.fovy * DEG2RAD, size.x / size.y, 0.01, 1000.0));
        const Matrix before = MatrixMultiply(pose.bones[b], meshWorld);
        float16 m = MatrixToFloatV(before);
        if (ImGuizmo::Manipulate(view.v, proj.v, slide ? ImGuizmo::TRANSLATE : ImGuizmo::ROTATE, slide ? ImGuizmo::WORLD : ImGuizmo::LOCAL, m.v)) {
            const Matrix toModel = MatrixInvert(meshWorld);
            const Matrix after = MatrixMultiply(Matrix{m.v[0], m.v[4], m.v[8], m.v[12], m.v[1], m.v[5], m.v[9], m.v[13], m.v[2], m.v[6], m.v[10], m.v[14], m.v[3], m.v[7], m.v[11], m.v[15]}, toModel);
            const auto parentRot = [&](int i) { const int p = skel.parents[static_cast<size_t>(i)]; return p < 0 ? rotationOf(skel.above) : rotationOf(pose.bones[static_cast<size_t>(p)]); };
            BonePose& hand = reg.get_or_emplace<BonePose>(e);
            struct Change {
                std::string property;
                json before, after;
            };
            std::vector<Change> changes;
            const auto setRotation = [&](int i, Quaternion global) {
                const std::string& name = skel.names[static_cast<size_t>(i)];
                const Quaternion local = QuaternionNormalize(QuaternionMultiply(QuaternionInvert(parentRot(i)), global));
                const auto it = hand.bones.find(name);
                changes.push_back({"bones." + name + ".rotation", quatJson(it != hand.bones.end() ? it->second.rotation : pose.local[static_cast<size_t>(i)].r), quatJson(local)});
                hand.bones[name].rotation = local;
            };
            if (ik) { // two bones reach for the target; the hand / foot keeps its angle
                const int u = skel.find(upper), l = skel.find(lower);
                const Vector3 a = originOf(pose.bones[static_cast<size_t>(u)]), bj = originOf(pose.bones[static_cast<size_t>(l)]), c = originOf(pose.bones[b]);
                const Vector3 target = originOf(after);
                const float l1 = Vector3Distance(a, bj), l2 = Vector3Distance(bj, c);
                const float d = std::clamp(Vector3Distance(a, target), std::abs(l1 - l2) + 1e-4f, l1 + l2 - 1e-4f);
                const Vector3 toward = Vector3Normalize(Vector3Subtract(target, a));
                Vector3 bend = Vector3Subtract(Vector3Subtract(bj, a), Vector3Scale(toward, Vector3DotProduct(Vector3Subtract(bj, a), toward))); // keep the knee / elbow's side
                if (Vector3Length(bend) < 1e-5f) bend = Vector3CrossProduct(toward, {1, 0, 0});
                bend = Vector3Normalize(bend);
                const float cosA = std::clamp((l1 * l1 + d * d - l2 * l2) / (2 * l1 * d), -1.0f, 1.0f);
                const Vector3 joint = Vector3Add(a, Vector3Scale(Vector3Add(Vector3Scale(toward, cosA), Vector3Scale(bend, std::sqrt(1 - cosA * cosA))), l1));
                const Quaternion turnUpper = QuaternionFromVector3ToVector3(Vector3Normalize(Vector3Subtract(bj, a)), Vector3Normalize(Vector3Subtract(joint, a)));
                const Quaternion gu = QuaternionMultiply(turnUpper, rotationOf(pose.bones[static_cast<size_t>(u)]));
                const Vector3 endNow = Vector3Add(joint, Vector3RotateByQuaternion(Vector3Subtract(c, bj), turnUpper));
                const Quaternion turnLower = QuaternionFromVector3ToVector3(Vector3Normalize(Vector3Subtract(endNow, joint)), Vector3Normalize(Vector3Subtract(target, joint)));
                const Quaternion gl = QuaternionMultiply(turnLower, QuaternionMultiply(turnUpper, rotationOf(pose.bones[static_cast<size_t>(l)])));
                const Quaternion ge = rotationOf(pose.bones[b]);
                setRotation(u, gu);
                const std::string& ln = skel.names[static_cast<size_t>(l)];
                const Quaternion lowerLocal = QuaternionNormalize(QuaternionMultiply(QuaternionInvert(gu), gl));
                const auto li = hand.bones.find(ln);
                changes.push_back({"bones." + ln + ".rotation", quatJson(li != hand.bones.end() ? li->second.rotation : pose.local[static_cast<size_t>(l)].r), quatJson(lowerLocal)});
                hand.bones[ln].rotation = lowerLocal;
                const Quaternion endLocal = QuaternionNormalize(QuaternionMultiply(QuaternionInvert(gl), ge));
                const auto ei = hand.bones.find(bone_);
                changes.push_back({"bones." + bone_ + ".rotation", quatJson(ei != hand.bones.end() ? ei->second.rotation : pose.local[b].r), quatJson(endLocal)});
                hand.bones[bone_].rotation = endLocal;
            } else if (slide) { // hips / root: moved in their parent's space
                const int p = skel.parents[b];
                const Matrix parent = p < 0 ? skel.above : pose.bones[static_cast<size_t>(p)];
                const Vector3 local = Vector3Transform(originOf(after), MatrixInvert(parent));
                BonePose::Bone& bone = hand.bones[bone_];
                const auto it = hand.bones.find(bone_);
                const json was = vecJson(it->second.moved ? it->second.translation : pose.local[b].t);
                if (!bone.moved) bone.rotation = pose.local[b].r; // holds the clip's turn too
                bone.moved = true, bone.translation = local;
                changes.push_back({"bones." + bone_ + ".translation", was, vecJson(local)});
            } else {
                setRotation(picked, rotationOf(after));
            }
            anim::refresh(scene, e);
            editor::noteEdit(e, BonePose::kName);
            if (onPosed)
                for (const Change& c : changes) onPosed(e, c.property, c.before, c.after);
        }
        used = ImGuizmo::IsOver() || ImGuizmo::IsUsing();
        ImGuizmo::PopID();
    }
    if (!hovered || used || !ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::GetIO().KeyAlt) return used;
    // Click near a joint: pick its bone.
    const ImVec2 mouse = ImGui::GetMousePos();
    int nearest = -1;
    float best = kPickRadius;
    for (size_t i = 0; i < skel.size(); ++i) {
        if (!shown(skel.names[i]) || !inFront(world(i))) continue;
        const ImVec2 s = onScreen(world(i));
        if (const float d = std::hypot(s.x - mouse.x, s.y - mouse.y); d < best) best = d, nearest = static_cast<int>(i);
    }
    if (nearest >= 0) return bone_ = skel.names[static_cast<size_t>(nearest)], true;
    if (!bone_.empty()) return bone_.clear(), false; // a click elsewhere: the entity again (the picker sees it too)
    return false;
}

bool PoseEditing::keys(Scene& scene) {
    if (!boneSelected()) return false;
    if (IsKeyPressed(KEY_ESCAPE)) return bone_.clear(), true;
    if (IsKeyPressed(KEY_DELETE)) { // back to the clip's pose
        auto& reg = scene.registry();
        if (BonePose* hand = reg.valid(entity_) ? reg.try_get<BonePose>(entity_) : nullptr) {
            hand->bones.erase(bone_);
            editor::noteEdit(entity_, BonePose::kName);
        }
        return true;
    }
    return false;
}
