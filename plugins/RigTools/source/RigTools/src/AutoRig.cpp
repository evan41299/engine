#include "rigtools/AutoRig.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fstream>
#include <limits>
#include <string>
#include <thread>
#include <unordered_map>

#include <nlohmann/json.hpp>
#include <raymath.h>

#include <engine/anim/Mannequin.hpp>
#include <engine/assets/Gltf.hpp>
#include <engine/core/Platform.hpp>

namespace rigtools {

using namespace eng;

namespace {

constexpr const char* kNames[kMarkers] = {"Chin", "Groin", "Left Wrist", "Right Wrist", "Left Elbow", "Right Elbow", "Left Knee", "Right Knee"};
constexpr Vector3 kUp{0, 1, 0};

Vector3 lerp(Vector3 a, Vector3 b, float t) { return Vector3Lerp(a, b, t); }

float segmentDistance(Vector3 p, Vector3 a, Vector3 b, Vector3* closest = nullptr) {
    const Vector3 ab = Vector3Subtract(b, a);
    const float len2 = Vector3DotProduct(ab, ab);
    const float t = len2 > 1e-12f ? std::clamp(Vector3DotProduct(Vector3Subtract(p, a), ab) / len2, 0.0f, 1.0f) : 0.0f;
    const Vector3 c = Vector3Add(a, Vector3Scale(ab, t));
    if (closest) *closest = c;
    return Vector3Distance(p, c);
}

} // namespace

const char* markerName(Marker m) { return kNames[static_cast<size_t>(m)]; }

std::optional<Marker> mirrorOf(Marker m) {
    const auto i = static_cast<int>(m);
    if (i < 2) return std::nullopt;
    return static_cast<Marker>(i % 2 == 0 ? i + 1 : i - 1);
}

bool Markers::complete() const { return std::ranges::all_of(placed, [](bool b) { return b; }); }

bool Markers::save(const std::filesystem::path& file, const std::string& output) const {
    nlohmann::json j{{"output", output}, {"markers", nlohmann::json::object()}};
    for (int i = 0; i < kMarkers; ++i)
        if (placed[static_cast<size_t>(i)]) j["markers"][kNames[i]] = {at[static_cast<size_t>(i)].x, at[static_cast<size_t>(i)].y, at[static_cast<size_t>(i)].z};
    std::ofstream out(file);
    out << j.dump(2) << '\n';
    return static_cast<bool>(out);
}

std::optional<Markers> Markers::load(const std::filesystem::path& file, std::string* output) {
    std::ifstream in(file);
    if (!in) return std::nullopt;
    const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    if (!j.is_object()) return std::nullopt;
    Markers m;
    const nlohmann::json list = j.value("markers", nlohmann::json::object());
    for (int i = 0; i < kMarkers; ++i)
        if (const auto it = list.find(kNames[i]); it != list.end() && it->is_array() && it->size() == 3)
            m.set(static_cast<Marker>(i), {(*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>()});
    if (output) *output = j.value("output", std::string{});
    return m;
}

// ---- the surface --------------------------------------------------------------------------------------------

Surface weld(const Model& model) {
    Surface s;
    s.min = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    s.max = Vector3Negate(s.min);
    const Matrix& xf = model.transform;
    const Matrix turn = [&] { Matrix r = xf; r.m12 = r.m13 = r.m14 = 0; return r; }();
    const auto place = [&](const Mesh& m, int v) { return Vector3Transform({m.vertices[v * 3], m.vertices[v * 3 + 1], m.vertices[v * 3 + 2]}, xf); };
    for (int mi = 0; mi < model.meshCount; ++mi) {
        const Mesh& m = model.meshes[mi];
        if (!m.vertices) continue;
        for (int v = 0; v < m.vertexCount; ++v) {
            const Vector3 p = place(m, v);
            s.min = Vector3Min(s.min, p), s.max = Vector3Max(s.max, p);
        }
    }
    const float cell = std::max(Vector3Distance(s.min, s.max), 1e-3f) * 1e-5f;
    std::unordered_map<uint64_t, uint32_t> seen;
    s.remap.resize(static_cast<size_t>(model.meshCount));
    for (int mi = 0; mi < model.meshCount; ++mi) {
        const Mesh& m = model.meshes[mi];
        if (!m.vertices) continue;
        auto& remap = s.remap[static_cast<size_t>(mi)];
        remap.resize(static_cast<size_t>(m.vertexCount));
        for (int v = 0; v < m.vertexCount; ++v) {
            const Vector3 p = place(m, v);
            const auto q = [&](float c) { return static_cast<uint64_t>(static_cast<int64_t>(std::llround(c / cell)) & 0x1FFFFF); };
            const uint64_t key = q(p.x) | q(p.y) << 21 | q(p.z) << 42;
            auto [it, fresh] = seen.try_emplace(key, static_cast<uint32_t>(s.points.size()));
            if (fresh) s.points.push_back(p), s.normals.push_back({});
            remap[static_cast<size_t>(v)] = it->second;
            if (m.normals) s.normals[it->second] = Vector3Add(s.normals[it->second], Vector3Transform({m.normals[v * 3], m.normals[v * 3 + 1], m.normals[v * 3 + 2]}, turn));
        }
        const int tris = m.indices ? m.triangleCount : m.vertexCount / 3;
        for (int t = 0; t < tris; ++t) {
            uint32_t k[3];
            for (int c = 0; c < 3; ++c) k[c] = remap[static_cast<size_t>(m.indices ? m.indices[t * 3 + c] : t * 3 + c)];
            if (k[0] == k[1] || k[1] == k[2] || k[0] == k[2]) continue;
            s.triangles.insert(s.triangles.end(), {k[0], k[1], k[2]});
        }
    }
    for (Vector3& n : s.normals) n = Vector3Normalize(n);
    return s;
}

Vector3 centre(const Surface& s, Vector3 p, Vector3 axis, float radius) {
    axis = Vector3Normalize(axis);
    const float thick = radius * 0.35f;
    Vector3 sum{};
    int n = 0;
    for (const Vector3& q : s.points) {
        const Vector3 d = Vector3Subtract(q, p);
        const float along = Vector3DotProduct(d, axis);
        if (std::abs(along) > thick) continue;
        if (Vector3Length(Vector3Subtract(d, Vector3Scale(axis, along))) > radius) continue;
        sum = Vector3Add(sum, Vector3Subtract(q, Vector3Scale(axis, along))); // onto p's plane
        ++n;
    }
    return n ? Vector3Scale(sum, 1.0f / static_cast<float>(n)) : p;
}

Vector3 mirrored(const Surface& s, Vector3 p) { return {2.0f * s.midX() - p.x, p.y, p.z}; }

Markers guess(const Surface& s) {
    Markers m;
    const float h = s.height(), floor = s.min.y, cx = s.midX();
    const Vector3 mid = centre(s, {cx, floor + 0.48f * h, (s.min.z + s.max.z) * 0.5f}, kUp, 0.15f * h);
    m.set(Marker::Groin, mid);
    m.set(Marker::Chin, centre(s, {mid.x, floor + 0.865f * h, mid.z}, kUp, 0.07f * h));
    for (const float side : {1.0f, -1.0f}) {
        const bool left = side > 0;
        // The arm's tip: the point farthest out to this side, above the hips.
        Vector3 tip = {cx + side * 0.35f * h, floor + 0.6f * h, mid.z};
        float best = -1e9f;
        for (const Vector3& q : s.points)
            if (q.y > floor + 0.35f * h && side * (q.x - cx) > best) best = side * (q.x - cx), tip = q;
        const Vector3 shoulder{mid.x + side * 0.13f * h, floor + 0.82f * h, mid.z};
        const Vector3 toShoulder = Vector3Normalize(Vector3Subtract(shoulder, tip));
        const Vector3 wrist = centre(s, Vector3Add(tip, Vector3Scale(toShoulder, 0.1f * h)), toShoulder, 0.05f * h);
        const Vector3 elbow = centre(s, lerp(shoulder, wrist, 0.52f), toShoulder, 0.06f * h);
        m.set(left ? Marker::LeftWrist : Marker::RightWrist, wrist);
        m.set(left ? Marker::LeftElbow : Marker::RightElbow, elbow);
        // The knee: this side's leg at knee height.
        Vector3 sum{};
        int n = 0;
        for (const Vector3& q : s.points)
            if (std::abs(q.y - (floor + 0.285f * h)) < 0.02f * h && side * (q.x - mid.x) > 0.01f * h && side * (q.x - mid.x) < 0.2f * h) sum = Vector3Add(sum, q), ++n;
        const Vector3 knee = n ? Vector3Scale(sum, 1.0f / static_cast<float>(n)) : Vector3{mid.x + side * 0.09f * h, floor + 0.285f * h, mid.z};
        m.set(left ? Marker::LeftKnee : Marker::RightKnee, knee);
    }
    return m;
}

// ---- the skeleton --------------------------------------------------------------------------------------------

std::shared_ptr<anim::Skeleton> skeleton(const Surface& s, const Markers& mk) {
    const float h = s.height(), floor = s.min.y;
    std::unordered_map<std::string, Vector3> at;
    const Vector3 groin = mk[Marker::Groin], chin = mk[Marker::Chin];
    const Vector3 pelvis = centre(s, {groin.x, groin.y + 0.03f * h, groin.z}, kUp, 0.12f * h);
    const Vector3 neck1 = centre(s, {chin.x, chin.y - 0.05f * h, chin.z}, kUp, 0.06f * h);
    const Vector3 head = centre(s, {chin.x, chin.y + 0.015f * h, chin.z}, kUp, 0.08f * h);
    at["root"] = {pelvis.x, floor, pelvis.z};
    at["pelvis"] = pelvis;
    const float spine[5] = {0.12f, 0.32f, 0.52f, 0.7f, 0.86f};
    for (int i = 0; i < 5; ++i) at["spine_0" + std::to_string(i + 1)] = centre(s, lerp(pelvis, neck1, spine[i]), kUp, 0.11f * h);
    at["neck_01"] = neck1, at["neck_02"] = lerp(neck1, head, 0.45f), at["head"] = head;
    const Vector3 chest = at["spine_05"];
    for (const float side : {1.0f, -1.0f}) {
        const bool left = side > 0;
        const std::string x = left ? "_l" : "_r";
        // Arm: the shoulder from the elbow, as far again as the forearm (a little more), toward shoulder height.
        const Vector3 wristM = mk[left ? Marker::LeftWrist : Marker::RightWrist], elbowM = mk[left ? Marker::LeftElbow : Marker::RightElbow];
        const float fore = std::max(Vector3Distance(wristM, elbowM), 0.05f * h);
        const Vector3 reach = Vector3Normalize(Vector3Subtract(elbowM, wristM));
        Vector3 shoulder = Vector3Add(elbowM, Vector3Scale(reach, fore * 1.05f));
        shoulder.y = std::lerp(shoulder.y, neck1.y - 0.025f * h, 0.5f);
        shoulder = centre(s, shoulder, Vector3Subtract(shoulder, elbowM), 0.06f * h);
        const Vector3 elbow = centre(s, elbowM, Vector3Subtract(wristM, elbowM), 0.05f * h);
        const Vector3 wrist = centre(s, wristM, Vector3Subtract(wristM, elbowM), 0.04f * h);
        at["clavicle" + x] = {chest.x + side * 0.02f * h, shoulder.y + 0.005f * h, chest.z + 0.01f * h};
        at["upperarm" + x] = shoulder, at["lowerarm" + x] = elbow, at["hand" + x] = wrist;
        at["upperarm_twist_01" + x] = lerp(shoulder, elbow, 0.33f), at["upperarm_twist_02" + x] = lerp(shoulder, elbow, 0.66f);
        at["lowerarm_twist_01" + x] = lerp(elbow, wrist, 0.33f), at["lowerarm_twist_02" + x] = lerp(elbow, wrist, 0.66f);
        // Hand: the fingers reach from the wrist to the farthest point beyond it.
        const Vector3 d = Vector3Normalize(Vector3Subtract(wrist, elbow));
        float tip = 0.09f * h;
        for (const Vector3& q : s.points) {
            const Vector3 w = Vector3Subtract(q, wrist);
            const float len = Vector3Length(w), along = Vector3DotProduct(w, d);
            if (len < 0.14f * h && along > 0.5f * len) tip = std::max(tip, along);
        }
        Vector3 across = Vector3CrossProduct(d, kUp);
        across = Vector3Length(across) < 1e-3f ? Vector3{0, 0, 1} : Vector3Scale(Vector3Normalize(across), side); // toward the thumb (+z, A/T pose)
        const float spacing = 0.012f * h;
        const std::pair<const char*, float> fingers[] = {{"index", 1.5f}, {"middle", 0.5f}, {"ring", -0.5f}, {"pinky", -1.5f}};
        for (const auto& [name, off] : fingers) {
            const Vector3 o = Vector3Scale(across, off * spacing);
            const auto f = [&](float t) { return Vector3Add(Vector3Add(wrist, Vector3Scale(d, t * tip)), o); };
            at[std::string(name) + "_metacarpal" + x] = f(0.12f);
            at[std::string(name) + "_01" + x] = f(0.5f), at[std::string(name) + "_02" + x] = f(0.72f), at[std::string(name) + "_03" + x] = f(0.88f);
        }
        const Vector3 thumb1 = Vector3Add(Vector3Add(wrist, Vector3Scale(d, 0.15f * tip)), Vector3Scale(across, 2.2f * spacing));
        const Vector3 thumb2 = Vector3Add(Vector3Add(thumb1, Vector3Scale(d, 0.2f * tip)), Vector3Scale(across, 0.6f * spacing));
        at["thumb_01" + x] = thumb1, at["thumb_02" + x] = thumb2, at["thumb_03" + x] = Vector3Add(thumb2, Vector3Scale(d, 0.2f * tip));
        // Leg: the hip above the knee (a little in), its depth from the body there; the ankle down the thigh-knee line.
        const Vector3 kneeM = mk[left ? Marker::LeftKnee : Marker::RightKnee];
        Vector3 thigh{std::lerp(groin.x, kneeM.x, 0.85f), groin.y - 0.005f * h, groin.z};
        thigh.z = centre(s, thigh, kUp, 0.07f * h).z;
        const Vector3 knee = centre(s, kneeM, Vector3Subtract(thigh, kneeM), 0.06f * h);
        const float ankleY = floor + 0.045f * h;
        const Vector3 down = Vector3Normalize(Vector3Subtract(knee, thigh));
        const float steps = down.y < -1e-3f ? (ankleY - knee.y) / down.y : knee.y - ankleY;
        const Vector3 ankle = centre(s, Vector3Add(knee, Vector3Scale(down, steps)), Vector3Negate(down), 0.045f * h);
        Vector3 toe = {ankle.x, floor, ankle.z + 0.1f * h};
        float front = -1e9f;
        for (const Vector3& q : s.points)
            if (q.y < floor + 0.05f * h && std::abs(q.x - ankle.x) < 0.06f * h && q.z > front) front = q.z, toe = q;
        at["thigh" + x] = thigh, at["calf" + x] = knee, at["foot" + x] = ankle;
        at["ball" + x] = {std::lerp(ankle.x, toe.x, 0.7f), floor + 0.015f * h, std::lerp(ankle.z, toe.z, 0.72f)};
        at["thigh_twist_01" + x] = lerp(thigh, knee, 0.33f), at["thigh_twist_02" + x] = lerp(thigh, knee, 0.66f);
        at["calf_twist_01" + x] = lerp(knee, ankle, 0.33f), at["calf_twist_02" + x] = lerp(knee, ankle, 0.66f);
    }
    at["ik_foot_root"] = at["root"], at["ik_foot_l"] = at["foot_l"], at["ik_foot_r"] = at["foot_r"];
    at["ik_hand_root"] = at["root"], at["ik_hand_gun"] = at["hand_r"], at["ik_hand_l"] = at["hand_l"], at["ik_hand_r"] = at["hand_r"];
    at["interaction"] = at["root"], at["center_of_mass"] = pelvis;

    auto sk = std::make_shared<anim::Skeleton>();
    for (const anim::BoneSpec& b : anim::mannequinBones()) {
        const Vector3 p = at.contains(b.name) ? at[b.name] : at["root"];
        const int parent = *b.parent ? sk->find(b.parent) : -1;
        const Vector3 pp = parent >= 0 ? at[b.parent] : Vector3{};
        sk->names.emplace_back(b.name);
        sk->parents.push_back(parent);
        sk->bind.push_back({Vector3Subtract(p, pp), QuaternionIdentity(), {1, 1, 1}});
        sk->inverseBind.push_back(MatrixTranslate(-p.x, -p.y, -p.z));
    }
    sk->sortBones();
    return sk;
}

// ---- weights: bone heat ----------------------------------------------------------------------------------------

bool deforms(std::string_view bone) {
    return bone != "root" && !bone.starts_with("ik_") && bone != "interaction" && bone != "center_of_mass" && bone.find("twist") == std::string_view::npos;
}

namespace {

/// The symmetric cotangent Laplacian (clamped positive: no negative weights on bad triangles) in rows, and each
/// point's share of the area (a third of its triangles').
struct Laplacian {
    std::vector<std::vector<std::pair<uint32_t, float>>> rows; // off-diagonal weights
    std::vector<float> diag, area;
};

Laplacian laplacian(const Surface& s, float scale) {
    const size_t n = s.points.size();
    Laplacian l;
    std::vector<std::unordered_map<uint32_t, float>> w(n);
    l.area.assign(n, 0.0f);
    for (size_t t = 0; t + 2 < s.triangles.size(); t += 3) {
        const uint32_t k[3] = {s.triangles[t], s.triangles[t + 1], s.triangles[t + 2]};
        const Vector3 p[3] = {Vector3Scale(s.points[k[0]], scale), Vector3Scale(s.points[k[1]], scale), Vector3Scale(s.points[k[2]], scale)};
        const float area = 0.5f * Vector3Length(Vector3CrossProduct(Vector3Subtract(p[1], p[0]), Vector3Subtract(p[2], p[0])));
        for (int c = 0; c < 3; ++c) {
            l.area[k[c]] += area / 3.0f;
            const Vector3 a = Vector3Subtract(p[(c + 1) % 3], p[c]), b = Vector3Subtract(p[(c + 2) % 3], p[c]); // the corner at c faces edge (c+1, c+2)
            const float cross = Vector3Length(Vector3CrossProduct(a, b));
            const float cot = std::clamp(cross > 1e-12f ? Vector3DotProduct(a, b) / cross : 0.0f, 0.01f, 100.0f) * 0.5f;
            const uint32_t i = k[(c + 1) % 3], j = k[(c + 2) % 3];
            w[i][j] += cot, w[j][i] += cot;
        }
    }
    l.rows.resize(n), l.diag.assign(n, 0.0f);
    for (size_t i = 0; i < n; ++i) {
        l.rows[i].assign(w[i].begin(), w[i].end());
        for (const auto& [j, v] : l.rows[i]) l.diag[i] += v;
    }
    return l;
}

struct BoneHeat {
    std::vector<uint32_t> points; // its region
    std::vector<float> weights;
};

/// Solves (L + M H) w = M H p on the region (w = 0 outside) by preconditioned conjugate gradients.
void solve(const Laplacian& lap, const std::vector<float>& heat, const std::vector<uint8_t>& nearest, const std::vector<int32_t>& local, BoneHeat& out) {
    const size_t n = out.points.size();
    std::vector<float> x(n), r(n), z(n), p(n), ap(n), diag(n), b(n);
    for (size_t i = 0; i < n; ++i) {
        const uint32_t g = out.points[i];
        const float mh = lap.area[g] * heat[g];
        diag[i] = lap.diag[g] + mh;
        b[i] = nearest[g] ? mh : 0.0f;
        x[i] = nearest[g] ? 1.0f : 0.0f;
    }
    const auto multiply = [&](const std::vector<float>& v, std::vector<float>& outv) {
        for (size_t i = 0; i < n; ++i) {
            const uint32_t g = out.points[i];
            float sum = diag[i] * v[i];
            for (const auto& [j, w] : lap.rows[g])
                if (const int32_t k = local[j]; k >= 0) sum -= w * v[static_cast<size_t>(k)];
            outv[i] = sum;
        }
    };
    multiply(x, ap);
    float rz = 0, bb = 0;
    for (size_t i = 0; i < n; ++i) r[i] = b[i] - ap[i], z[i] = r[i] / diag[i], p[i] = z[i], rz += r[i] * z[i], bb += b[i] * b[i];
    const float stop = std::max(bb, 1e-20f) * 1e-8f;
    for (int it = 0; it < 400 && rz > 0; ++it) {
        multiply(p, ap);
        float pap = 0;
        for (size_t i = 0; i < n; ++i) pap += p[i] * ap[i];
        if (pap <= 0) break;
        const float alpha = rz / pap;
        float rr = 0, next = 0;
        for (size_t i = 0; i < n; ++i) x[i] += alpha * p[i], r[i] -= alpha * ap[i], rr += r[i] * r[i];
        if (rr < stop) break;
        for (size_t i = 0; i < n; ++i) z[i] = r[i] / diag[i], next += r[i] * z[i];
        const float beta = next / rz;
        rz = next;
        for (size_t i = 0; i < n; ++i) p[i] = z[i] + beta * p[i];
    }
    out.weights = std::move(x);
}

} // namespace

Weights skin(const Surface& s, const anim::Skeleton& sk, const SkinOptions& options) {
    const size_t n = s.points.size();
    Weights out;
    out.joints.assign(n, {0, 0, 0, 0});
    out.weights.assign(n, {1, 0, 0, 0});
    if (n == 0) return out;
    const float scale = 1.0f / std::max(s.height(), 1e-4f); // the body one unit tall: heat and areas don't depend on units
    // Each deforming bone as a segment (from its joint to its children's, else on past its joint).
    std::vector<Matrix> model(sk.size());
    anim::modelSpace(sk, sk.bind, model);
    const auto at = [&](size_t i) { return Vector3Scale({model[i].m12, model[i].m13, model[i].m14}, scale); };
    struct Segment {
        int bone;
        Vector3 a, b;
    };
    std::vector<Segment> segs;
    for (size_t i = 0; i < sk.size(); ++i) {
        if (!deforms(sk.names[i])) continue;
        Vector3 end{};
        int kids = 0;
        for (size_t c = 0; c < sk.size(); ++c)
            if (sk.parents[c] == static_cast<int>(i) && deforms(sk.names[c])) end = Vector3Add(end, at(c)), ++kids;
        const Vector3 a = at(i);
        if (kids) {
            end = Vector3Scale(end, 1.0f / static_cast<float>(kids));
        } else if (sk.names[i] == "head") {
            end = Vector3Add(a, {0, 0.12f, 0});
        } else {
            const int p = sk.parents[i];
            const Vector3 from = p >= 0 ? at(static_cast<size_t>(p)) : Vector3Subtract(a, {0, 0.05f, 0});
            Vector3 dir = Vector3Subtract(a, from);
            if (Vector3Length(dir) < 0.02f) dir = Vector3Length(dir) > 1e-6f ? Vector3Scale(Vector3Normalize(dir), 0.02f) : Vector3{0, 0.02f, 0};
            end = Vector3Add(a, Vector3Scale(dir, 0.6f));
        }
        segs.push_back({static_cast<int>(i), a, end});
    }
    // Heat: from the nearest bone each point can face (a bone behind the surface it's on counts 3x farther).
    std::vector<float> heat(n);
    std::vector<uint8_t> nearestSeg(n);
    std::vector<uint16_t> owner(n);
    for (size_t i = 0; i < n; ++i) {
        const Vector3 p = Vector3Scale(s.points[i], scale);
        float best = 1e9f;
        uint16_t who = 0;
        for (size_t k = 0; k < segs.size(); ++k) {
            Vector3 c;
            float d = segmentDistance(p, segs[k].a, segs[k].b, &c);
            if (Vector3DotProduct(s.normals[i], Vector3Subtract(p, c)) < 0.0f) d *= 3.0f;
            if (d < best) best = d, who = static_cast<uint16_t>(k);
        }
        owner[i] = who;
        heat[i] = options.falloff / std::max(best * best, 1e-6f);
    }
    const Laplacian lap = laplacian(s, scale);
    // Each bone solved over the points near it (weights fade to nothing well inside that).
    std::vector<BoneHeat> results(segs.size());
    const auto work = [&](size_t k) {
        const Segment& seg = segs[k];
        const float reach = Vector3Distance(seg.a, seg.b) + 0.12f;
        BoneHeat& r = results[k];
        std::vector<int32_t> local(n, -1);
        std::vector<uint8_t> mine(n, 0);
        bool any = false;
        for (size_t i = 0; i < n; ++i)
            if (segmentDistance(Vector3Scale(s.points[i], scale), seg.a, seg.b) < reach) {
                local[i] = static_cast<int32_t>(r.points.size());
                r.points.push_back(static_cast<uint32_t>(i));
                mine[i] = owner[i] == k;
                any |= mine[i] != 0;
            }
        if (any) solve(lap, heat, mine, local, r);
        else r.points.clear();
    };
    const unsigned threads = options.threads > 0 ? static_cast<unsigned>(options.threads) : std::max(1u, std::thread::hardware_concurrency());
    {
        std::vector<std::jthread> pool;
        std::atomic<size_t> next{0};
        for (unsigned t = 0; t < std::min<unsigned>(threads, static_cast<unsigned>(segs.size())); ++t)
            pool.emplace_back([&] {
                for (size_t k; (k = next++) < segs.size();) work(k);
            });
    }
    // Each point keeps its four strongest bones.
    std::vector<std::array<std::pair<float, int>, 4>> top(n);
    for (auto& t : top) t.fill({0.0f, -1});
    for (size_t k = 0; k < segs.size(); ++k)
        for (size_t i = 0; i < results[k].points.size(); ++i) {
            const float w = results[k].weights[i];
            auto& t = top[results[k].points[i]];
            if (w <= t[3].first) continue;
            t[3] = {w, segs[k].bone};
            std::ranges::sort(t, std::greater<>{}, &std::pair<float, int>::first);
        }
    for (size_t i = 0; i < n; ++i) {
        float sum = 0;
        for (const auto& [w, b] : top[i])
            if (b >= 0 && w > 0.01f) sum += w;
        if (sum <= 0) { // nothing reached it: its nearest bone
            out.joints[i] = {static_cast<uint8_t>(segs[owner[i]].bone), 0, 0, 0};
            continue;
        }
        for (size_t c = 0; c < 4; ++c) {
            const auto [w, b] = top[i][c];
            const bool keep = b >= 0 && w > 0.01f;
            out.joints[i][c] = keep ? static_cast<uint8_t>(b) : 0;
            out.weights[i][c] = keep ? w / sum : 0.0f;
        }
    }
    return out;
}

// ---- output ------------------------------------------------------------------------------------------------------

anim::SaveData rigged(const Model& model, const Surface& s, std::shared_ptr<const anim::Skeleton> sk, const Weights& w, const std::filesystem::path& sourceFile,
                      const std::filesystem::path& imageDir) {
    anim::SaveData d;
    d.skeleton = std::move(sk);
    anim::MaterialData mat;
    mat.name = "Body";
    if (const auto m = gltf::mainMaterial(sourceFile, imageDir / (utf8(sourceFile.stem()) + "_albedo"))) {
        mat.name = m->name.empty() ? mat.name : m->name;
        std::copy(std::begin(m->baseColor), std::end(m->baseColor), mat.baseColor);
        mat.metallic = m->metallic, mat.roughness = m->roughness, mat.doubleSided = m->doubleSided, mat.image = m->albedo;
    }
    d.materials.push_back(mat);
    const Matrix& xf = model.transform;
    const Matrix turn = [&] { Matrix r = xf; r.m12 = r.m13 = r.m14 = 0; return r; }();
    for (int mi = 0; mi < model.meshCount; ++mi) {
        const Mesh& m = model.meshes[mi];
        if (!m.vertices || static_cast<size_t>(mi) >= s.remap.size()) continue;
        anim::MeshData out;
        out.material = 0;
        for (int v = 0; v < m.vertexCount; ++v) {
            const Vector3 p = Vector3Transform({m.vertices[v * 3], m.vertices[v * 3 + 1], m.vertices[v * 3 + 2]}, xf);
            out.positions.insert(out.positions.end(), {p.x, p.y, p.z});
            if (m.normals) {
                const Vector3 nn = Vector3Normalize(Vector3Transform({m.normals[v * 3], m.normals[v * 3 + 1], m.normals[v * 3 + 2]}, turn));
                out.normals.insert(out.normals.end(), {nn.x, nn.y, nn.z});
            }
            if (m.texcoords) out.texcoords.insert(out.texcoords.end(), {m.texcoords[v * 2], m.texcoords[v * 2 + 1]});
            const uint32_t pt = s.remap[static_cast<size_t>(mi)][static_cast<size_t>(v)];
            out.joints.insert(out.joints.end(), w.joints[pt].begin(), w.joints[pt].end());
            out.weights.insert(out.weights.end(), w.weights[pt].begin(), w.weights[pt].end());
        }
        if (m.indices) out.indices.assign(m.indices, m.indices + m.triangleCount * 3);
        d.meshes.push_back(std::move(out));
    }
    return d;
}

} // namespace rigtools
