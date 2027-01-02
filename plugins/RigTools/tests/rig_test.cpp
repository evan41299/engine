// Auto-rigging with no GPU: the Demo's dummy mesh (read straight from its .glb) rigged again from guessed markers,
// compared with its hand-made rig, skinned by bone heat, written and played.
#include <cmath>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>

#include <raylib.h>
#include <raymath.h>

#include <engine/anim/AnimAsset.hpp>
#include <engine/anim/Mannequin.hpp>
#include <engine/assets/Gltf.hpp>

#include <nlohmann/json.hpp>

#include <rigtools/AutoRig.hpp>

using namespace eng;
using namespace rigtools;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("[%s] %s\n", ok ? "PASS" : "FAIL", what);
    failures += !ok;
}

const std::string kModels = std::string(RIG_DEMO_ASSETS) + "/models/";

/// The file's first mesh as a raylib Model in CPU memory only (no GPU upload), plus each vertex's first joint.
struct CpuModel {
    Model model{};
    std::vector<float> positions, normals;
    std::vector<unsigned short> indices;
    std::vector<int> joint;
    Mesh mesh{};
};
CpuModel readMesh(const std::filesystem::path& file) {
    CpuModel c;
    const gltf::Document doc = gltf::load(file);
    const auto& prim = (*doc.json)["meshes"][0]["primitives"][0];
    const gltf::Floats pos = gltf::read(doc, prim["attributes"]["POSITION"].get<int>()), nrm = gltf::read(doc, prim["attributes"]["NORMAL"].get<int>()),
                       idx = gltf::read(doc, prim["indices"].get<int>()), joints = gltf::read(doc, prim["attributes"]["JOINTS_0"].get<int>());
    c.positions = pos.values, c.normals = nrm.values;
    for (const float i : idx.values) c.indices.push_back(static_cast<unsigned short>(i));
    for (size_t v = 0; v < joints.count(); ++v) c.joint.push_back(static_cast<int>(joints.values[v * 4]));
    c.mesh.vertexCount = static_cast<int>(pos.count());
    c.mesh.triangleCount = static_cast<int>(c.indices.size() / 3);
    c.mesh.vertices = c.positions.data(), c.mesh.normals = c.normals.data(), c.mesh.indices = c.indices.data();
    c.model.meshCount = 1, c.model.meshes = &c.mesh, c.model.transform = MatrixIdentity();
    return c;
}

/// Each triangle split in four, `times` over (a dense mesh, as real characters are).
CpuModel subdivided(const CpuModel& in, int times) {
    CpuModel c;
    std::vector<Vector3> tris;
    for (size_t i = 0; i < in.indices.size(); ++i) {
        const size_t v = in.indices[i];
        tris.push_back({in.positions[v * 3], in.positions[v * 3 + 1], in.positions[v * 3 + 2]});
    }
    for (int t = 0; t < times; ++t) {
        std::vector<Vector3> next;
        for (size_t i = 0; i + 2 < tris.size(); i += 3) {
            const Vector3 a = tris[i], b = tris[i + 1], d = tris[i + 2];
            const Vector3 ab = Vector3Lerp(a, b, 0.5f), bd = Vector3Lerp(b, d, 0.5f), da = Vector3Lerp(d, a, 0.5f);
            next.insert(next.end(), {a, ab, da, ab, b, bd, da, bd, d, ab, bd, da});
        }
        tris.swap(next);
    }
    for (size_t i = 0; i < tris.size(); ++i) {
        c.positions.insert(c.positions.end(), {tris[i].x, tris[i].y, tris[i].z});
        const Vector3 a = tris[i / 3 * 3], b = tris[i / 3 * 3 + 1], d = tris[i / 3 * 3 + 2];
        const Vector3 n = Vector3Normalize(Vector3CrossProduct(Vector3Subtract(b, a), Vector3Subtract(d, a)));
        c.normals.insert(c.normals.end(), {n.x, n.y, n.z});
    }
    c.mesh.vertexCount = static_cast<int>(tris.size());
    c.mesh.triangleCount = c.mesh.vertexCount / 3;
    c.mesh.vertices = c.positions.data(), c.mesh.normals = c.normals.data();
    c.model.meshCount = 1, c.model.meshes = &c.mesh, c.model.transform = MatrixIdentity();
    return c;
}

Vector3 jointAt(const anim::Skeleton& s, std::string_view name) {
    std::vector<Matrix> m(s.size());
    anim::modelSpace(s, s.bind, m);
    const int i = s.find(name);
    return i < 0 ? Vector3{} : Vector3{m[static_cast<size_t>(i)].m12, m[static_cast<size_t>(i)].m13, m[static_cast<size_t>(i)].m14};
}

} // namespace

int main() {
    const CpuModel dummy = readMesh(kModels + "Dummy.glb");
    const anim::Asset original = anim::load(kModels + "Dummy.glb");
    const Surface s = weld(dummy.model);
    std::printf("     %d vertices welded to %zu points, %zu triangles, %.2f m tall\n", dummy.mesh.vertexCount, s.points.size(), s.triangles.size() / 3, s.height());
    check(!s.points.empty() && s.points.size() < static_cast<size_t>(dummy.mesh.vertexCount) && s.triangles.size() / 3 == static_cast<size_t>(dummy.mesh.triangleCount),
          "weld merges vertices at the same place (split for flat normals), keeping every triangle");

    const Markers m = guess(s);
    const auto near = [&](Marker mk, std::string_view bone, float tol) {
        const float d = Vector3Distance(m[mk], jointAt(*original.skeleton, bone));
        std::printf("     %-11s %.3f m from the dummy's %s\n", markerName(mk), d, std::string(bone).c_str());
        return d < tol;
    };
    const bool arms = near(Marker::LeftWrist, "hand_l", 0.1f) & near(Marker::RightWrist, "hand_r", 0.1f) & near(Marker::LeftElbow, "lowerarm_l", 0.1f);
    const bool legs = near(Marker::LeftKnee, "calf_l", 0.08f) & near(Marker::RightKnee, "calf_r", 0.08f);
    check(m.complete() && arms && legs, "guess() finds wrists, elbows and knees from the body's shape");
    check(mirrorOf(Marker::LeftWrist) == Marker::RightWrist && !mirrorOf(Marker::Chin) && std::abs(mirrored(s, m[Marker::LeftKnee]).x - m[Marker::RightKnee].x) < 0.03f,
          "markers mirror across the body");

    const auto sk = skeleton(s, m);
    check(sk && sk->size() == 89 && anim::checkMannequin(*sk).compatible() && anim::checkMannequin(*sk).extra.empty(), "skeleton() builds the mannequin's 89 bones");
    float worst = 0;
    std::string worstBone;
    for (const char* b : {"pelvis", "head", "upperarm_l", "lowerarm_l", "hand_l", "hand_r", "thigh_l", "calf_l", "foot_l", "calf_r"}) {
        const float d = Vector3Distance(jointAt(*sk, b), jointAt(*original.skeleton, b));
        if (d > worst) worst = d, worstBone = b;
    }
    std::printf("     joints within %.3f m of the hand-made rig's (worst: %s)\n", worst, worstBone.c_str());
    check(worst < 0.12f, "...inside the body where the hand-made rig has them");

    const auto t0 = std::chrono::steady_clock::now();
    const Weights w = skin(s, *sk);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    size_t agree = 0, summed = 0;
    for (int v = 0; v < dummy.mesh.vertexCount; ++v) {
        const uint32_t p = s.remap[0][static_cast<size_t>(v)];
        const auto& jw = w.weights[p];
        summed += std::abs(jw[0] + jw[1] + jw[2] + jw[3] - 1.0f) < 1e-3f;
        const std::string mine = sk->names[w.joints[p][0]], theirs = original.skeleton->names[static_cast<size_t>(dummy.joint[static_cast<size_t>(v)])];
        const int mi = original.skeleton->find(mine), ti = original.skeleton->find(theirs);
        const bool related = mine == theirs || original.skeleton->parents[static_cast<size_t>(ti)] == mi || (mi >= 0 && original.skeleton->parents[static_cast<size_t>(mi)] == ti);
        agree += related;
    }
    const double share = static_cast<double>(agree) / dummy.mesh.vertexCount;
    std::printf("     skinned in %.0f ms: %.0f%% of vertices led by the hand-made rig's bone (or its parent/child)\n", ms, share * 100);
    check(summed == static_cast<size_t>(dummy.mesh.vertexCount), "every vertex's weights sum to one");
    check(share > 0.8, "bone heat gives each part to its bone");

    const auto dir = std::filesystem::temp_directory_path() / "eng_rig_test";
    std::filesystem::create_directories(dir);
    const anim::SaveData data = rigged(dummy.model, s, sk, w, kModels + "Dummy.glb", dir);
    check(anim::save(dir / "Rigged.glb", data), "the rigged model saves (.glb)");
    const anim::Asset back = anim::load(dir / "Rigged.glb");
    const gltf::Document doc = gltf::load(dir / "Rigged.glb");
    const auto& prim = (*doc.json)["meshes"][0]["primitives"][0];
    check(back.skeleton && back.skeleton->size() == 89 && prim["attributes"].contains("JOINTS_0") && prim["attributes"].contains("WEIGHTS_0") &&
              gltf::read(doc, prim["attributes"]["POSITION"].get<int>()).count() == static_cast<size_t>(dummy.mesh.vertexCount),
          "...and loads back: its skeleton, every vertex with joints and weights");
    std::vector<Matrix> rest(back.skeleton->size()), pal(back.skeleton->size());
    anim::modelSpace(*back.skeleton, back.skeleton->bind, rest);
    anim::palette(*back.skeleton, rest, pal);
    bool identity = true;
    for (const Matrix& p : pal) identity &= std::abs(p.m0 - 1) < 1e-4f && std::abs(p.m12) < 1e-4f && std::abs(p.m13) < 1e-4f;
    check(identity, "at rest it's the mesh as modelled");
    // The dummy's Walk on the new rig (retargeted through the dummy's skeleton): the left foot goes forward.
    const anim::Clip* walk = original.clip("Walk");
    anim::Pose pose = back.skeleton->bind;
    anim::sample(*walk, anim::bind(*walk, *back.skeleton, anim::Retarget::Skeleton), 0.25f, pose);
    std::vector<Matrix> posed(back.skeleton->size());
    anim::modelSpace(*back.skeleton, pose, posed);
    const int foot = back.skeleton->find("foot_l");
    check(posed[static_cast<size_t>(foot)].m14 > rest[static_cast<size_t>(foot)].m14 + 0.15f, "mannequin clips play on it (the dummy's Walk steps its left foot forward)");

    { // A dense body: how long bone heat takes on a real character's vertex count.
        const CpuModel dense = subdivided(dummy, 4);
        const Surface ds = weld(dense.model);
        const auto t1 = std::chrono::steady_clock::now();
        const Weights dw = skin(ds, *skeleton(ds, guess(ds)));
        const double dms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
        std::printf("     dense: %zu points skinned in %.0f ms\n", ds.points.size(), dms);
        check(dw.weights.size() == ds.points.size() && dms < 30000, "a dense mesh skins in reasonable time");
    }

    Markers saved = m;
    check(saved.save(dir / "Dummy.glb.rig.json", "models/Rigged.glb"), "markers save beside the model");
    std::string output;
    const auto loaded = Markers::load(dir / "Dummy.glb.rig.json", &output);
    check(loaded && loaded->complete() && output == "models/Rigged.glb" && Vector3Distance((*loaded)[Marker::LeftKnee], m[Marker::LeftKnee]) < 1e-4f, "...and load back");
    std::filesystem::remove_all(dir);
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
