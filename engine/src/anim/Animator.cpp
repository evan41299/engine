#include "engine/anim/Animator.hpp"

#include <algorithm>
#include <cmath>

#include <raymath.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/core/Profiler.hpp"
#include "engine/game/Fields.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"

namespace eng {

void Animator::fields(Fields& f) {
    static constexpr const char* moveNames[] = {"auto", "as recorded", "keep proportions"};
    f("clip", clip, {.tip = "What plays: a clip in the model's file or in Animations", .hint = "choices:clip"});
    f("animations", animations, {.tip = "A file of more clips (an animation pack, .glb): bones matched by name, so clips made for the Unreal mannequin's skeleton play on any mesh rigged to it",
                                 .hint = "asset:.glb"});
    f("speed", speed, {.min = 0, .max = 4, .tip = "1: as made; 0 freezes it"});
    f("loop", loop, {.tip = "Start over at the end (off: hold the last frame; scripts hear me.animationEnd)"});
    f("playOnStart", playOnStart, {.tip = "Play Clip when Play starts"});
    f("blendTime", blendTime, {.min = 0, .max = 2, .tip = "Seconds to crossfade when the clip changes"});
    f("moves", moves, {.tip = "Clips from another file: Auto keeps this mesh's bone lengths (only rotations, and the hips' moves scaled to its height); "
                              "As recorded takes every move (right when the clip was made on this very skeleton)",
                       .names = moveNames});
    f("lodDistance", lodDistance, {.min = 0, .max = 500, .tip = "Farther than this from every camera or player, the skeleton is posed every 2nd frame, past twice "
                                                                "this every 4th (the clip keeps its time). 0: every frame"});
}

namespace anim {
namespace {

using Layer = SkinPose::Layer;

const Animator kNoAnimator{};

/// Finds the files the entity's clips come from (again only when a key changed).
const Skeleton* resolve(Scene& scene, const Animator& a, const MeshRenderer& mr, SkinPose& p) {
    const AssetManager& assets = scene.assets();
    const std::string_view mk = assets.key(mr.model);
    if (p.modelKey != mk) p.modelKey = mk, p.model = cached(assets, mk), p.now = p.before = {}, p.started = false;
    if (p.extraKey != a.animations) p.extraKey = a.animations, p.extra = a.animations.empty() ? nullptr : cached(assets, a.animations), p.now = p.before = {};
    return p.model ? p.model->skeleton.get() : nullptr;
}

/// A clip by name: the model's own first, then the animations file's.
Layer find(const Animator& a, const SkinPose& p, const Skeleton& skel, std::string_view name) {
    Layer l;
    for (const auto& from : {p.model, p.extra})
        if (from)
            if (const Clip* c = from->clip(name)) {
                const bool own = from == p.model;
                const Retarget r = own || a.moves == Animator::Moves::AsRecorded ? Retarget::Animation : Retarget::Skeleton;
                return {from, c, bind(*c, skel, r), 0.0f};
            }
    return l;
}

/// Moves a layer's time on; true when a clip that doesn't loop just reached its end.
bool advance(Layer& l, float dt, bool loop) {
    if (!l.clip) return false;
    const float len = l.clip->duration;
    l.time += dt;
    if (len <= 0.0f) return l.time = 0.0f, false;
    if (loop) {
        l.time = std::fmod(std::fmod(l.time, len) + len, len);
        return false;
    }
    const bool was = l.time - dt < len;
    l.time = std::clamp(l.time, 0.0f, len);
    return was && l.time >= len;
}

/// Samples the layers (and the hand-set pose over them) into bone matrices.
void pose(const Skeleton& skel, SkinPose& p, const BonePose* hand = nullptr) {
    thread_local Pose before;
    Pose& now = p.local;
    now = skel.bind;
    if (p.now.clip) sample(*p.now.clip, p.now.binding, p.now.time, now);
    if (p.fade < 1.0f && p.before.clip) {
        before = skel.bind;
        sample(*p.before.clip, p.before.binding, p.before.time, before);
        blend(before, now, p.fade);
        now.swap(before);
    }
    if (hand && hand->weight > 0.0f)
        for (const auto& [name, b] : hand->bones)
            if (const int i = skel.find(name); i >= 0) {
                Xform& x = now[static_cast<size_t>(i)];
                x.r = QuaternionSlerp(x.r, QuaternionNormalize(b.rotation), hand->weight);
                if (b.moved) x.t = Vector3Lerp(x.t, b.translation, hand->weight);
            }
    p.bones.resize(skel.size());
    p.palette.resize(skel.size());
    modelSpace(skel, now, p.bones);
    palette(skel, p.bones, p.palette);
    if (p.bones.empty()) return;
    p.min = p.max = {p.bones[0].m12, p.bones[0].m13, p.bones[0].m14};
    for (const Matrix& m : p.bones) p.min = Vector3Min(p.min, {m.m12, m.m13, m.m14}), p.max = Vector3Max(p.max, {m.m12, m.m13, m.m14});
}

void start(const Animator& a, const Skeleton& skel, SkinPose& p, std::string_view name, float blend) {
    Layer next = find(a, p, skel, name);
    if (!next.clip) return;
    const float t = blend < 0.0f ? a.blendTime : blend;
    if (p.now.clip && t > 0.0f) {
        p.before = std::move(p.now);
        p.fade = 0.0f, p.fadeTime = t;
    } else {
        p.before = {}, p.fade = 1.0f;
    }
    p.now = std::move(next);
    p.playing = true, p.ended = false;
}

} // namespace

uint8_t poseInterval(float lodDistance, float distance) noexcept {
    if (lodDistance <= 0.0f || distance <= lodDistance) return 1;
    return distance <= 2.0f * lodDistance ? 2 : 4;
}

void update(Scene& scene, float dt, void (*ended)(void*, entt::entity, const std::string&), void* user, std::span<const Vector3> viewers) {
    ENG_PROFILE("Animation");
    static uint32_t frame = 0; // which far skeletons pose this update: staggered by entity
    ++frame;
    auto& reg = scene.registry();
    std::vector<std::pair<entt::entity, std::string>> finished;
    for (auto [e, a, mr] : reg.view<const Animator, const MeshRenderer>(entt::exclude<Inactive>).each()) {
        SkinPose& p = reg.get_or_emplace<SkinPose>(e);
        const Skeleton* skel = resolve(scene, a, mr, p);
        if (!skel) {
            p.palette.clear();
            continue;
        }
        if (!p.started) {
            p.started = true;
            if (a.playOnStart && !a.clip.empty() && p.requested.empty()) start(a, *skel, p, a.clip, 0.0f);
        }
        bool now = false; // pose this update whatever the distance: a clip just started, a Sequencer holding it
        if (!p.requested.empty()) start(a, *skel, p, std::exchange(p.requested, {}), p.requestedBlend), now = true;
        if (p.sequenceTime >= 0.0f) { // a Sequencer section holds it this frame
            now = true;
            if (!p.now.clip || p.now.clip->name != p.sequenceClip) p.now = find(a, p, *skel, p.sequenceClip);
            p.now.time = p.sequenceTime, p.fade = 1.0f, p.sequenceTime = -1.0f;
        } else if (p.playing) {
            const float step = dt * a.speed;
            if (advance(p.now, step, a.loop)) p.ended = true, finished.emplace_back(e, p.now.clip->name);
            if (p.fade < 1.0f) {
                advance(p.before, step, true);
                p.fade = p.fadeTime > 0.0f ? std::min(1.0f, p.fade + dt / p.fadeTime) : 1.0f;
                if (p.fade >= 1.0f) p.before = {};
            }
        }
        // Far from every viewer: posed every 2nd or 4th update (sampling and the palette are the cost; the clip's time
        // above still moves every update). Never skipped before the first pose, a new clip, or a Sequencer's hold.
        if (!viewers.empty() && !p.palette.empty() && !now) {
            const Vector3 at = hierarchy::worldPose(reg, e).position;
            float near = INFINITY;
            for (const Vector3& v : viewers) near = std::min(near, Vector3Distance(v, at));
            p.interval = poseInterval(a.lodDistance, near);
            if ((frame + entt::to_integral(e)) % p.interval) continue;
        } else p.interval = 1;
        pose(*skel, p, reg.try_get<BonePose>(e));
    }
    for (auto [e, hand, mr] : reg.view<const BonePose, const MeshRenderer>(entt::exclude<Inactive, Animator>).each()) // posed, playing nothing
        (void)refresh(scene, e);
    if (ended)
        for (const auto& [e, clip] : finished) ended(user, e, clip);
}

bool play(Scene& scene, entt::entity e, std::string_view clip, float blend) {
    auto& reg = scene.registry();
    const Animator* a = reg.try_get<Animator>(e);
    const MeshRenderer* mr = reg.try_get<MeshRenderer>(e);
    if (!a || !mr) return false;
    SkinPose& p = reg.get_or_emplace<SkinPose>(e);
    const Skeleton* skel = resolve(scene, *a, *mr, p);
    if (!skel || !find(*a, p, *skel, clip).clip) return false;
    p.started = true; // play() wins over playOnStart
    p.requested = clip, p.requestedBlend = blend;
    return true;
}

void stop(Scene& scene, entt::entity e) {
    if (SkinPose* p = scene.registry().try_get<SkinPose>(e)) p->playing = false;
}

std::vector<std::string> clips(Scene& scene, entt::entity e) {
    std::vector<std::string> out;
    auto& reg = scene.registry();
    const Animator* a = reg.try_get<Animator>(e);
    const MeshRenderer* mr = reg.try_get<MeshRenderer>(e);
    if (!a || !mr) return out;
    SkinPose& p = reg.get_or_emplace<SkinPose>(e);
    resolve(scene, *a, *mr, p);
    for (const auto& from : {p.model, p.extra})
        if (from)
            for (const Clip& c : from->clips)
                if (!std::ranges::contains(out, c.name)) out.push_back(c.name);
    return out;
}

void evaluateClip(Scene& scene, entt::entity target, const std::string& clip, float time) {
    auto& reg = scene.registry();
    const Animator* a = reg.try_get<Animator>(target);
    const MeshRenderer* mr = reg.try_get<MeshRenderer>(target);
    if (!a || !mr) return;
    SkinPose& p = reg.get_or_emplace<SkinPose>(target);
    const Skeleton* skel = resolve(scene, *a, *mr, p);
    if (!skel) return;
    p.sequenceClip = clip, p.sequenceTime = time;
    // Posed right away too: the Sequencer previews in the editor, where update() doesn't run.
    if (!p.now.clip || p.now.clip->name != clip) p.now = find(*a, p, *skel, clip);
    p.now.time = time, p.fade = 1.0f;
    pose(*skel, p, reg.try_get<BonePose>(target));
}

bool refresh(Scene& scene, entt::entity e) {
    auto& reg = scene.registry();
    const MeshRenderer* mr = reg.try_get<MeshRenderer>(e);
    if (!mr) return false;
    const Animator* a = reg.try_get<Animator>(e);
    SkinPose& p = reg.get_or_emplace<SkinPose>(e);
    const Skeleton* skel = resolve(scene, a ? *a : kNoAnimator, *mr, p);
    if (!skel) return p.palette.clear(), false;
    pose(*skel, p, reg.try_get<BonePose>(e));
    return true;
}

void refresh(Scene& scene) {
    auto& reg = scene.registry();
    std::vector<entt::entity> posed;
    for (auto [e, mr] : reg.view<const MeshRenderer>(entt::exclude<Inactive>).each())
        if (reg.any_of<Animator, BonePose>(e)) posed.push_back(e);
    for (const entt::entity e : posed) (void)refresh(scene, e);
    std::vector<entt::entity> stale; // posed once, now neither: back to the plain draw
    for (auto [e, p] : reg.view<SkinPose>().each())
        if (!reg.any_of<Animator, BonePose>(e)) stale.push_back(e);
    reg.remove<SkinPose>(stale.begin(), stale.end());
}

bool boneWorld(Scene& scene, entt::entity e, std::string_view bone, Matrix& out) {
    auto& reg = scene.registry();
    const SkinPose* p = reg.try_get<SkinPose>(e);
    const MeshRenderer* mr = reg.try_get<MeshRenderer>(e);
    if (!p || !mr || !p->model || !p->model->skeleton) return false;
    const int i = p->model->skeleton->find(bone);
    const Model* model = scene.assets().get(mr->model);
    if (i < 0 || static_cast<size_t>(i) >= p->bones.size() || !model) return false;
    out = MatrixMultiply(p->bones[static_cast<size_t>(i)], meshMatrix(*model, *mr, hierarchy::worldMatrix(reg, e)));
    return true;
}

} // namespace anim
} // namespace eng
