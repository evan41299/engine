#include "engine/anim/Bake.hpp"

#include <algorithm>
#include <cmath>

#include <nlohmann/json.hpp>
#include <raymath.h>

#include "engine/anim/AnimAsset.hpp"
#include "engine/anim/Animator.hpp"
#include "engine/assets/Gltf.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"
#include "engine/scene/Sequence.hpp"

namespace eng::anim {
namespace {

Vector4 v4(Vector3 v) { return {v.x, v.y, v.z, 0}; }
Vector4 v4(Quaternion q) { return {q.x, q.y, q.z, q.w}; }

bool same(const Vector4& a, const Vector4& b, float tol) {
    return std::abs(a.x - b.x) <= tol && std::abs(a.y - b.y) <= tol && std::abs(a.z - b.z) <= tol && std::abs(a.w - b.w) <= tol;
}

/// Drops keys their neighbours give back (slerp for rotations).
void reduce(Channel& c, float tol) {
    if (c.times.size() < 3) return;
    std::vector<float> t{c.times.front()};
    std::vector<Vector4> v{c.values.front()};
    for (size_t k = 1; k + 1 < c.times.size(); ++k) {
        const float u = (c.times[k] - t.back()) / (c.times[k + 1] - t.back());
        Vector4 mid;
        if (c.path == Path::Rotation) {
            const Quaternion q = QuaternionSlerp({v.back().x, v.back().y, v.back().z, v.back().w}, {c.values[k + 1].x, c.values[k + 1].y, c.values[k + 1].z, c.values[k + 1].w}, u);
            mid = v4(q);
        } else {
            mid = Vector4Lerp(v.back(), c.values[k + 1], u);
        }
        if (!same(mid, c.values[k], tol)) t.push_back(c.times[k]), v.push_back(c.values[k]);
    }
    t.push_back(c.times.back()), v.push_back(c.values.back());
    c.times.swap(t), c.values.swap(v);
}

} // namespace

Clip bake(Scene& scene, entt::entity e, const seq::Sequence& s, const BakeOptions& o) {
    Clip clip;
    clip.name = o.name;
    auto& reg = scene.registry();
    if (!refresh(scene, e)) return clip;
    const SkinPose& pose = reg.get<SkinPose>(e);
    const std::shared_ptr<const Skeleton> skel = pose.model->skeleton;
    const size_t n = skel->size();
    const float end = o.end < 0 ? s.length : o.end, step = 1.0f / std::max(o.fps, 1.0f);
    const int frames = std::max(1, static_cast<int>(std::ceil((end - o.start) / step - 1e-4f))) + 1;
    std::vector<Channel> rot(n), pos(n);
    for (size_t i = 0; i < n; ++i) {
        rot[i] = {skel->names[i], Path::Rotation, Interp::Linear, {}, {}};
        pos[i] = {skel->names[i], Path::Translation, Interp::Linear, {}, {}};
    }
    const MeshRenderer& mr = reg.get<MeshRenderer>(e);
    const Model* model = scene.assets().get(mr.model);
    Matrix startInverse = MatrixIdentity();
    const int root = [&] {
        for (size_t i = 0; i < n; ++i)
            if (skel->parents[i] < 0) return static_cast<int>(i);
        return -1;
    }();
    for (int f = 0; f < frames; ++f) {
        const float t = std::min(o.start + static_cast<float>(f) * step, end);
        seq::apply({scene}, s, t);
        (void)refresh(scene, e);
        Pose local = pose.local;
        if (o.rootMotion && root >= 0 && model) { // the entity's move since the first frame, in model space, on the root
            const Matrix world = meshMatrix(*model, mr, hierarchy::worldMatrix(reg, e));
            if (f == 0) startInverse = MatrixInvert(world);
            const Matrix moved = MatrixMultiply(world, startInverse);
            Xform& r = local[static_cast<size_t>(root)];
            const Matrix g = MatrixMultiply(MatrixMultiply(MatrixMultiply(toMatrix(r), skel->above), moved), MatrixInvert(skel->above));
            Vector3 tt, sc;
            Quaternion q;
            MatrixDecompose(g, &tt, &q, &sc);
            r.t = tt, r.r = q;
        }
        for (size_t i = 0; i < n; ++i) {
            rot[i].times.push_back(t - o.start), rot[i].values.push_back(v4(local[i].r));
            pos[i].times.push_back(t - o.start), pos[i].values.push_back(v4(local[i].t));
        }
    }
    clip.duration = end - o.start;
    clip.source = skel;
    for (size_t i = 0; i < n; ++i) {
        const Vector4 restR = v4(skel->bind[i].r), restT = v4(skel->bind[i].t);
        for (auto* c : {&rot[i], &pos[i]}) {
            const Vector4 rest = c == &rot[i] ? restR : restT;
            if (std::ranges::all_of(c->values, [&](const Vector4& v) { return same(v, rest, o.tolerance) || (c == &rot[i] && same(Vector4Negate(v), rest, o.tolerance)); }))
                continue; // never leaves the rest pose
            reduce(*c, o.tolerance);
            clip.channels.push_back(std::move(*c));
        }
    }
    return clip;
}

bool addToPack(const std::filesystem::path& file, std::shared_ptr<const Skeleton> skeleton, Clip clip) {
    SaveData d;
    d.skeleton = std::move(skeleton);
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
        if (const gltf::Document doc = gltf::load(file); doc && doc.json->contains("meshes")) return false; // a model, not a pack: don't lose its meshes
        for (Clip& old : load(file).clips)
            if (old.name != clip.name) d.clips.push_back(std::move(old));
    }
    d.clips.push_back(std::move(clip));
    std::filesystem::create_directories(file.parent_path(), ec);
    return save(file, d);
}

} // namespace eng::anim
