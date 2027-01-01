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

/// Hip height at rest: the first child of a root, in model space.
float pelvisHeight(const Skeleton& s) {
    for (size_t i = 0; i < s.size(); ++i) {
        const int p = s.parents[i];
        if (p >= 0 && s.parents[static_cast<size_t>(p)] < 0) {
            const Matrix m = MatrixMultiply(MatrixMultiply(toMatrix(s.bind[i]), toMatrix(s.bind[static_cast<size_t>(p)])), s.above);
            return m.m13;
        }
    }
    return 0.0f;
}

Vector4 at(const Channel& c, size_t key, size_t stride, size_t part) { return c.values[key * stride + part]; }

Quaternion quat(Vector4 v) { return {v.x, v.y, v.z, v.w}; }

} // namespace

Binding bind(const Clip& clip, const Skeleton& skeleton, Retarget retarget) {
    Binding b;
    b.bones.reserve(clip.channels.size());
    b.scale.assign(clip.channels.size(), 1.0f);
    b.turn.assign(clip.channels.size(), QuaternionIdentity());
    const float ours = retarget == Retarget::Skeleton ? pelvisHeight(skeleton) : 0.0f;
    const float moveScale = ours > 0.0f && clip.pelvisHeight > 0.0f ? ours / clip.pelvisHeight : 1.0f;
    for (size_t i = 0; i < clip.channels.size(); ++i) {
        const Channel& c = clip.channels[i];
        int bone = skeleton.find(c.bone);
        if (bone >= 0 && retarget == Retarget::Skeleton && c.path != Path::Rotation) {
            if (c.path == Path::Scale || !isRootOrPelvis(skeleton, bone)) bone = -1; // keeps its own length
            else b.scale[i] = moveScale;
        }
        if (bone >= 0 && retarget == Retarget::Skeleton && c.path == Path::Rotation && c.hasRest) // the move relative to its rest, onto ours
            b.turn[i] = QuaternionMultiply(QuaternionInvert(c.rest), skeleton.bind[static_cast<size_t>(bone)].r);
        b.bones.push_back(bone);
    }
    return b;
}

void sample(const Clip& clip, const Binding& binding, float time, Pose& pose) {
    for (size_t ci = 0; ci < clip.channels.size(); ++ci) {
        const int bone = binding.bones[ci];
        const Channel& c = clip.channels[ci];
        if (bone < 0 || c.times.empty() || static_cast<size_t>(bone) >= pose.size()) continue;
        const size_t stride = c.interp == Interp::Cubic ? 3 : 1, mid = c.interp == Interp::Cubic ? 1 : 0;
        const size_t n = c.times.size();
        Vector4 v;
        if (time <= c.times.front() || n == 1) {
            v = at(c, 0, stride, mid);
        } else if (time >= c.times.back()) {
            v = at(c, n - 1, stride, mid);
        } else {
            const size_t k = static_cast<size_t>(std::ranges::upper_bound(c.times, time) - c.times.begin()) - 1; // times[k] <= time < times[k+1]
            const float t0 = c.times[k], dt = c.times[k + 1] - t0, u = dt > 0 ? (time - t0) / dt : 0.0f;
            const Vector4 a = at(c, k, stride, mid), b = at(c, k + 1, stride, mid);
            switch (c.interp) {
            case Interp::Step: v = a; break;
            case Interp::Linear:
                v = c.path == Path::Rotation ? [&] {
                    const Quaternion q = QuaternionSlerp(quat(a), quat(b), u);
                    return Vector4{q.x, q.y, q.z, q.w};
                }()
                                             : Vector4Lerp(a, b, u);
                break;
            case Interp::Cubic: { // Hermite with the glTF tangents (scaled by the key gap)
                const Vector4 outA = at(c, k, stride, 2), inB = at(c, k + 1, stride, 0);
                const float u2 = u * u, u3 = u2 * u;
                const float h00 = 2 * u3 - 3 * u2 + 1, h10 = u3 - 2 * u2 + u, h01 = -2 * u3 + 3 * u2, h11 = u3 - u2;
                v = Vector4Add(Vector4Add(Vector4Scale(a, h00), Vector4Scale(outA, h10 * dt)), Vector4Add(Vector4Scale(b, h01), Vector4Scale(inB, h11 * dt)));
                if (c.path == Path::Rotation) v = Vector4Normalize(v);
                break;
            }
            }
        }
        Xform& x = pose[static_cast<size_t>(bone)];
        switch (c.path) {
        case Path::Translation: x.t = Vector3Scale({v.x, v.y, v.z}, binding.scale[ci]); break;
        case Path::Rotation: x.r = QuaternionNormalize(QuaternionMultiply(quat(v), binding.turn[ci])); break;
        case Path::Scale: x.s = {v.x, v.y, v.z}; break;
        }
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
