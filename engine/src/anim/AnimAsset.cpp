#include "engine/anim/AnimAsset.hpp"

#include <algorithm>
#include <mutex>
#include <string>
#include <unordered_map>

#include <nlohmann/json.hpp>
#include <raymath.h>

#include "engine/assets/AssetManager.hpp"
#include "engine/assets/Gltf.hpp"
#include "engine/assets/ModelImport.hpp"
#include "engine/core/Platform.hpp"

namespace eng::anim {
namespace {

using json = nlohmann::json;

Vector3 vec3(const json& a, Vector3 fallback) {
    return a.is_array() && a.size() == 3 ? Vector3{a[0].get<float>(), a[1].get<float>(), a[2].get<float>()} : fallback;
}

Matrix matrix(const float* f) { // glTF: column by column
    return {f[0], f[4], f[8], f[12], f[1], f[5], f[9], f[13], f[2], f[6], f[10], f[14], f[3], f[7], f[11], f[15]};
}

Xform local(const json& node) {
    Xform x;
    if (const auto m = node.find("matrix"); m != node.end() && m->is_array() && m->size() == 16) {
        float f[16];
        for (size_t i = 0; i < 16; ++i) f[i] = (*m)[i].get<float>();
        Vector3 t, s;
        Quaternion r;
        MatrixDecompose(matrix(f), &t, &r, &s);
        return {t, r, s};
    }
    x.t = vec3(node.value("translation", json()), x.t);
    x.s = vec3(node.value("scale", json()), x.s);
    if (const auto r = node.find("rotation"); r != node.end() && r->is_array() && r->size() == 4)
        x.r = QuaternionNormalize({(*r)[0].get<float>(), (*r)[1].get<float>(), (*r)[2].get<float>(), (*r)[3].get<float>()});
    return x;
}

bool same(std::string_view a, std::string_view b) {
    return std::ranges::equal(a, b, [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
}

} // namespace

const Clip* Asset::clip(std::string_view name) const {
    const auto it = std::ranges::find_if(clips, [&](const Clip& c) { return same(c.name, name); });
    return it == clips.end() ? nullptr : &*it;
}

Asset load(const std::filesystem::path& file) {
    Asset out;
    const gltf::Document doc = gltf::load(file);
    if (!doc) return out;
    const json& j = *doc.json;
    const json nodes = j.value("nodes", json::array());
    const size_t n = nodes.size();
    std::vector<int> parent(n, -1);
    for (size_t i = 0; i < n; ++i)
        for (const auto& c : nodes[i].value("children", json::array()))
            if (const int k = c.get<int>(); k >= 0 && static_cast<size_t>(k) < n) parent[static_cast<size_t>(k)] = static_cast<int>(i);
    const auto world = [&](int node) { // node in the scene
        Matrix m = MatrixIdentity();
        for (; node >= 0; node = parent[static_cast<size_t>(node)]) m = MatrixMultiply(m, toMatrix(local(nodes[static_cast<size_t>(node)])));
        return m;
    };
    const auto nameOf = [&](size_t node) { return nodes[node].value("name", "node" + std::to_string(node)); };

    std::vector<int> jointOf(n, -1); // node -> bone
    if (const json skins = j.value("skins", json::array()); !skins.empty()) {
        const json& skin = skins[0];
        auto s = std::make_shared<Skeleton>();
        std::vector<int> joints;
        for (const auto& v : skin.value("joints", json::array()))
            if (const int k = v.get<int>(); k >= 0 && static_cast<size_t>(k) < n) jointOf[static_cast<size_t>(k)] = static_cast<int>(joints.size()), joints.push_back(k);
        const gltf::Floats ibm = gltf::read(doc, skin.value("inverseBindMatrices", -1));
        // The skinned mesh's own node: raylib bakes its place into the vertices, so undo that first.
        Matrix meshFix = MatrixIdentity();
        for (size_t i = 0; i < n; ++i)
            if (nodes[i].value("skin", -1) == 0 && nodes[i].contains("mesh")) {
                meshFix = MatrixInvert(world(static_cast<int>(i)));
                break;
            }
        bool aboveSet = false;
        for (size_t b = 0; b < joints.size(); ++b) {
            const auto node = static_cast<size_t>(joints[b]);
            s->names.push_back(nameOf(node));
            int p = parent[node];
            while (p >= 0 && jointOf[static_cast<size_t>(p)] < 0) p = parent[static_cast<size_t>(p)]; // nearest joint above
            s->parents.push_back(p >= 0 ? jointOf[static_cast<size_t>(p)] : -1);
            if (p < 0 && !aboveSet) s->above = world(parent[node]), aboveSet = true;
            s->bind.push_back(local(nodes[node]));
            const Matrix inv = ibm.components == 16 && ibm.count() > b ? matrix(&ibm.values[b * 16]) : MatrixIdentity();
            s->inverseBind.push_back(MatrixMultiply(meshFix, inv));
        }
        s->sortBones();
        s->facing = ModelImport::read(file).rotation(); // compared in the space it's drawn in
        out.skeleton = std::move(s);
    }

    float pelvis = 0.0f;
    if (out.skeleton) { // this file's hip height at rest (for retargeting its clips elsewhere)
        Pose rest = out.skeleton->bind;
        std::vector<Matrix> model(out.skeleton->size());
        modelSpace(*out.skeleton, rest, model);
        for (size_t i = 0; i < out.skeleton->size(); ++i)
            if (const int p = out.skeleton->parents[i]; p >= 0 && out.skeleton->parents[static_cast<size_t>(p)] < 0) {
                pelvis = model[i].m13;
                break;
            }
    }
    for (const auto& a : j.value("animations", json::array())) {
        Clip clip;
        clip.name = a.value("name", "Clip" + std::to_string(out.clips.size()));
        clip.pelvisHeight = pelvis;
        clip.source = out.skeleton;
        const json samplers = a.value("samplers", json::array());
        for (const auto& c : a.value("channels", json::array())) {
            const json target = c.value("target", json::object());
            const int node = target.value("node", -1);
            const std::string path = target.value("path", std::string{});
            const int si = c.value("sampler", -1);
            if (node < 0 || static_cast<size_t>(node) >= n || si < 0 || static_cast<size_t>(si) >= samplers.size()) continue;
            if (out.skeleton && jointOf[static_cast<size_t>(node)] < 0) continue; // an Armature node or a prop: not a bone
            Channel ch;
            ch.bone = nameOf(static_cast<size_t>(node));
            if (path == "translation") ch.path = Path::Translation;
            else if (path == "rotation") ch.path = Path::Rotation;
            else if (path == "scale") ch.path = Path::Scale;
            else continue; // morph weights: not yet
            const json& sm = samplers[static_cast<size_t>(si)];
            const std::string interp = sm.value("interpolation", std::string("LINEAR"));
            ch.interp = interp == "STEP" ? Interp::Step : interp == "CUBICSPLINE" ? Interp::Cubic : Interp::Linear;
            const gltf::Floats in = gltf::read(doc, sm.value("input", -1)), val = gltf::read(doc, sm.value("output", -1));
            const size_t stride = ch.interp == Interp::Cubic ? 3 : 1;
            const int want = ch.path == Path::Rotation ? 4 : 3;
            if (in.components != 1 || val.components != want || val.count() != in.count() * stride || in.values.empty()) continue;
            ch.times = in.values;
            ch.values.reserve(val.count());
            for (size_t k = 0; k < val.count(); ++k) {
                const float* v = &val.values[k * static_cast<size_t>(want)];
                ch.values.push_back({v[0], v[1], v[2], want == 4 ? v[3] : 0.0f});
            }
            clip.duration = std::max(clip.duration, ch.times.back());
            clip.channels.push_back(std::move(ch));
        }
        if (!clip.channels.empty()) out.clips.push_back(std::move(clip));
    }
    return out;
}

std::shared_ptr<const Asset> cached(const AssetManager& assets, std::string_view key) {
    struct Entry {
        std::filesystem::file_time_type stamp;
        std::shared_ptr<const Asset> asset;
    };
    static std::mutex lock;
    static std::unordered_map<std::string, Entry> cache;
    if (key.empty() || key.starts_with("builtin:")) return nullptr;
    const std::filesystem::path file = assets.path(key);
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(file, ec);
    if (ec) return nullptr;
    const std::scoped_lock guard(lock);
    Entry& e = cache[utf8(file)];
    if (!e.asset || e.stamp != stamp) e = {stamp, std::make_shared<const Asset>(load(file))};
    return e.asset;
}

} // namespace eng::anim
