#include "engine/anim/Skeleton.hpp"

#include <algorithm>
#include <cmath>

#include <raymath.h>

namespace eng::anim {

Matrix toMatrix(const Xform& x) {
    Matrix m = QuaternionToMatrix(x.r);
    m.m0 *= x.s.x, m.m1 *= x.s.x, m.m2 *= x.s.x;
    m.m4 *= x.s.y, m.m5 *= x.s.y, m.m6 *= x.s.y;
    m.m8 *= x.s.z, m.m9 *= x.s.z, m.m10 *= x.s.z;
    m.m12 = x.t.x, m.m13 = x.t.y, m.m14 = x.t.z;
    return m;
}

Xform mix(const Xform& a, const Xform& b, float t) {
    return {Vector3Lerp(a.t, b.t, t), QuaternionSlerp(a.r, b.r, t), Vector3Lerp(a.s, b.s, t)}; // raymath's slerp takes the short way
}

int Skeleton::find(std::string_view name) const {
    const auto it = std::ranges::find(names, name);
    return it == names.end() ? -1 : static_cast<int>(it - names.begin());
}

void Skeleton::sortBones() {
    order.clear();
    std::vector<bool> placed(size(), false);
    while (order.size() < size()) {
        const size_t before = order.size();
        for (size_t i = 0; i < size(); ++i)
            if (!placed[i] && (parents[i] < 0 || placed[static_cast<size_t>(parents[i])])) placed[i] = true, order.push_back(static_cast<int>(i));
        if (order.size() == before) { // a loop in the parents: cut it
            for (size_t i = 0; i < size(); ++i)
                if (!placed[i]) parents[i] = -1;
        }
    }
}

namespace {

bool isRootOrPelvis(const Skeleton& s, int bone) {
    const int p = s.parents[static_cast<size_t>(bone)];
    return p < 0 || s.parents[static_cast<size_t>(p)] < 0;
}

/// The hips: the first child of a root (-1: none).
int pelvisOf(const Skeleton& s) {
    for (size_t i = 0; i < s.size(); ++i)
        if (const int p = s.parents[i]; p >= 0 && s.parents[static_cast<size_t>(p)] < 0) return static_cast<int>(i);
    return -1;
}

/// Each bone's world rotation and matrix in the import-turned model space.
struct Globals {
    std::vector<Quaternion> r;
    std::vector<Matrix> m;
};
void globals(const Skeleton& s, const Pose& pose, Globals& g) {
    Vector3 t, sc;
    Quaternion ar;
    MatrixDecompose(s.above, &t, &ar, &sc);
    const Quaternion rootR = QuaternionMultiply(s.facing, ar);
    const Matrix rootM = MatrixMultiply(s.above, QuaternionToMatrix(s.facing));
    g.r.resize(s.size()), g.m.resize(s.size());
    for (const int i : s.order) {
        const auto u = static_cast<size_t>(i);
        const int p = s.parents[u];
        g.r[u] = QuaternionMultiply(p < 0 ? rootR : g.r[static_cast<size_t>(p)], pose[u].r);
        g.m[u] = MatrixMultiply(toMatrix(pose[u]), p < 0 ? rootM : g.m[static_cast<size_t>(p)]);
    }
}

Vector3 origin(const Matrix& m) { return {m.m12, m.m13, m.m14}; }

Quaternion quat(Vector4 v) { return {v.x, v.y, v.z, v.w}; }

/// A channel's value at `time` (rotations normalized).
Vector4 value(const Channel& c, float time) {
    const size_t stride = c.interp == Interp::Cubic ? 3 : 1, mid = c.interp == Interp::Cubic ? 1 : 0;
    const auto at = [&](size_t key, size_t part) { return c.values[key * stride + part]; };
    const size_t n = c.times.size();
    if (time <= c.times.front() || n == 1) return at(0, mid);
    if (time >= c.times.back()) return at(n - 1, mid);
    const size_t k = static_cast<size_t>(std::ranges::upper_bound(c.times, time) - c.times.begin()) - 1; // times[k] <= time < times[k+1]
    const float t0 = c.times[k], dt = c.times[k + 1] - t0, u = dt > 0 ? (time - t0) / dt : 0.0f;
    const Vector4 a = at(k, mid), b = at(k + 1, mid);
    switch (c.interp) {
    case Interp::Step: return a;
    case Interp::Linear:
        if (c.path == Path::Rotation) {
            const Quaternion q = QuaternionSlerp(quat(a), quat(b), u);
            return {q.x, q.y, q.z, q.w};
        }
        return Vector4Lerp(a, b, u);
    case Interp::Cubic: { // Hermite with the glTF tangents (scaled by the key gap)
        const Vector4 outA = at(k, 2), inB = at(k + 1, 0);
        const float u2 = u * u, u3 = u2 * u;
        const float h00 = 2 * u3 - 3 * u2 + 1, h10 = u3 - 2 * u2 + u, h01 = -2 * u3 + 3 * u2, h11 = u3 - u2;
        const Vector4 v = Vector4Add(Vector4Add(Vector4Scale(a, h00), Vector4Scale(outA, h10 * dt)), Vector4Add(Vector4Scale(b, h01), Vector4Scale(inB, h11 * dt)));
        return c.path == Path::Rotation ? Vector4Normalize(v) : v;
    }
    }
    return a;
}

void write(Xform& x, const Channel& c, Vector4 v, float scale) {
    switch (c.path) {
    case Path::Translation: x.t = Vector3Scale({v.x, v.y, v.z}, scale); break;
    case Path::Rotation: x.r = QuaternionNormalize(quat(v)); break;
    case Path::Scale: x.s = {v.x, v.y, v.z}; break;
    }
}

} // namespace

Binding bind(const Clip& clip, const Skeleton& skeleton, Retarget retarget) {
    Binding b;
    b.bones.reserve(clip.channels.size());
    b.scale.assign(clip.channels.size(), 1.0f);
    if (retarget == Retarget::Skeleton && clip.source && !clip.source->names.empty()) { // through the clip's own skeleton
        const Skeleton& src = *clip.source;
        b.source = clip.source, b.target = &skeleton;
        for (const Channel& c : clip.channels) b.onSource.push_back(src.find(c.bone)), b.bones.push_back(skeleton.find(c.bone));
        Globals gs, go;
        globals(src, src.bind, gs);
        globals(skeleton, skeleton.bind, go);
        const size_t n = skeleton.size();
        b.fromSource.assign(n, -1), b.restTurn.assign(n, QuaternionIdentity()), b.restSource.assign(n, {}), b.restOurs.assign(n, {}), b.moves.assign(n, false);
        for (size_t o = 0; o < n; ++o) {
            const int s = src.find(skeleton.names[o]);
            b.fromSource[o] = s;
            b.restOurs[o] = origin(go.m[o]);
            b.moves[o] = isRootOrPelvis(skeleton, static_cast<int>(o));
            if (s < 0) continue;
            b.restTurn[o] = QuaternionMultiply(QuaternionInvert(gs.r[static_cast<size_t>(s)]), go.r[o]);
            b.restSource[o] = origin(gs.m[static_cast<size_t>(s)]);
        }
        const int po = pelvisOf(skeleton), ps = pelvisOf(src);
        if (po >= 0 && ps >= 0 && gs.m[static_cast<size_t>(ps)].m13 > 1e-4f) b.moveScale = go.m[static_cast<size_t>(po)].m13 / gs.m[static_cast<size_t>(ps)].m13;
        return b;
    }
    // Straight onto the bones by name (as recorded, or without a source skeleton: rotations raw, hips scaled by height).
    const int pelvis = pelvisOf(skeleton);
    float ours = 0.0f;
    if (retarget == Retarget::Skeleton && pelvis >= 0) {
        Globals go;
        globals(skeleton, skeleton.bind, go);
        ours = go.m[static_cast<size_t>(pelvis)].m13;
    }
    const float moveScale = ours > 0.0f && clip.pelvisHeight > 0.0f ? ours / clip.pelvisHeight : 1.0f;
    for (size_t i = 0; i < clip.channels.size(); ++i) {
        const Channel& c = clip.channels[i];
        int bone = skeleton.find(c.bone);
        if (bone >= 0 && retarget == Retarget::Skeleton && c.path != Path::Rotation) {
            if (c.path == Path::Scale || !isRootOrPelvis(skeleton, bone)) bone = -1; // keeps its own length
            else b.scale[i] = moveScale;
        }
        b.bones.push_back(bone);
    }
    return b;
}

void sample(const Clip& clip, const Binding& binding, float time, Pose& pose) {
    if (!binding.source) {
        for (size_t ci = 0; ci < clip.channels.size(); ++ci) {
            const int bone = binding.bones[ci];
            const Channel& c = clip.channels[ci];
            if (bone < 0 || c.times.empty() || static_cast<size_t>(bone) >= pose.size()) continue;
            write(pose[static_cast<size_t>(bone)], c, value(c, time), binding.scale[ci]);
        }
        return;
    }
    // Retargeted: play it on its own skeleton, then turn ours to match, bone by bone down the tree.
    const Skeleton& src = *binding.source;
    thread_local Pose there;
    thread_local Globals gs, go;
    there = src.bind;
    for (size_t ci = 0; ci < clip.channels.size(); ++ci)
        if (const int s = binding.onSource[ci]; s >= 0 && !clip.channels[ci].times.empty())
            write(there[static_cast<size_t>(s)], clip.channels[ci], value(clip.channels[ci], time), 1.0f);
    globals(src, there, gs);
    const Skeleton& dst = *binding.target;
    const size_t n = dst.size();
    if (pose.size() < n) return;
    Vector3 t, sc;
    Quaternion ar;
    MatrixDecompose(dst.above, &t, &ar, &sc);
    const Quaternion rootR = QuaternionMultiply(dst.facing, ar);
    const Matrix rootM = MatrixMultiply(dst.above, QuaternionToMatrix(dst.facing));
    go.r.resize(n), go.m.resize(n);
    for (const int i : dst.order) {
        const auto o = static_cast<size_t>(i);
        const int p = dst.parents[o];
        const Quaternion parentR = p < 0 ? rootR : go.r[static_cast<size_t>(p)];
        const Matrix parentM = p < 0 ? rootM : go.m[static_cast<size_t>(p)];
        if (const int s = binding.fromSource[o]; s >= 0) {
            const Quaternion want = QuaternionMultiply(gs.r[static_cast<size_t>(s)], binding.restTurn[o]); // its namesake's turn from rest, on our rest
            pose[o].r = QuaternionNormalize(QuaternionMultiply(QuaternionInvert(parentR), want));
            if (binding.moves[o]) {
                const Vector3 moved = Vector3Scale(Vector3Subtract(origin(gs.m[static_cast<size_t>(s)]), binding.restSource[o]), binding.moveScale);
                pose[o].t = Vector3Transform(Vector3Add(binding.restOurs[o], moved), MatrixInvert(parentM));
            }
        }
        go.r[o] = QuaternionMultiply(parentR, pose[o].r);
        go.m[o] = MatrixMultiply(toMatrix(pose[o]), parentM);
    }
}

void blend(Pose& a, const Pose& b, float t) {
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) a[i] = mix(a[i], b[i], t);
}

void modelSpace(const Skeleton& s, const Pose& pose, std::span<Matrix> out) {
    for (const int i : s.order) {
        const auto u = static_cast<size_t>(i);
        const Matrix local = toMatrix(pose[u]);
        out[u] = MatrixMultiply(local, s.parents[u] < 0 ? s.above : out[static_cast<size_t>(s.parents[u])]); // raymath: local first, then the parent
    }
}

void palette(const Skeleton& s, std::span<const Matrix> model, std::span<Matrix> out) {
    for (size_t i = 0; i < s.size(); ++i) out[i] = MatrixMultiply(s.inverseBind[i], model[i]);
}

} // namespace eng::anim
