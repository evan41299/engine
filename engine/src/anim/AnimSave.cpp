// Writes glTF 2.0 binaries (.glb): rigged meshes, skeletons and clips (anim::save).
#include <cstring>
#include <fstream>

#include <nlohmann/json.hpp>
#include <raymath.h>

#include "engine/anim/AnimAsset.hpp"
#include "engine/core/Platform.hpp"

namespace eng::anim {
namespace {

using json = nlohmann::json;

class Glb {
public:
    json doc = json::object();

    /// Appends `count` elements of `components` values (T: float, uint8_t, uint16_t, uint32_t) as an accessor.
    template <class T>
    int accessor(const T* data, size_t count, int components, const char* type, bool bounds = false, int target = 0) {
        align();
        const size_t start = bin_.size(), bytes = count * static_cast<size_t>(components) * sizeof(T);
        bin_.resize(start + bytes);
        if (bytes) std::memcpy(bin_.data() + start, data, bytes);
        json view{{"buffer", 0}, {"byteOffset", start}, {"byteLength", bytes}};
        if (target) view["target"] = target;
        doc["bufferViews"].push_back(view);
        constexpr int kType = std::is_same_v<T, float> ? 5126 : std::is_same_v<T, uint8_t> ? 5121 : std::is_same_v<T, uint16_t> ? 5123 : 5125;
        json a{{"bufferView", doc["bufferViews"].size() - 1}, {"componentType", kType}, {"count", count}, {"type", type}};
        if (bounds && count) {
            json lo = json::array(), hi = json::array();
            for (int c = 0; c < components; ++c) {
                float mn = static_cast<float>(data[c]), mx = mn;
                for (size_t i = 1; i < count; ++i) {
                    const float v = static_cast<float>(data[i * static_cast<size_t>(components) + static_cast<size_t>(c)]);
                    mn = std::min(mn, v), mx = std::max(mx, v);
                }
                lo.push_back(mn), hi.push_back(mx);
            }
            a["min"] = lo, a["max"] = hi;
        }
        doc["accessors"].push_back(a);
        return static_cast<int>(doc["accessors"].size() - 1);
    }
    int image(const std::filesystem::path& file) {
        std::ifstream in(file, std::ios::binary);
        const std::string bytes{std::istreambuf_iterator<char>(in), {}};
        if (bytes.empty()) return -1;
        align();
        const size_t start = bin_.size();
        bin_.insert(bin_.end(), bytes.begin(), bytes.end());
        doc["bufferViews"].push_back({{"buffer", 0}, {"byteOffset", start}, {"byteLength", bytes.size()}});
        std::string ext = utf8(file.extension());
        for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        doc["images"].push_back({{"bufferView", doc["bufferViews"].size() - 1}, {"mimeType", ext == ".jpg" || ext == ".jpeg" ? "image/jpeg" : "image/png"}});
        doc["textures"].push_back({{"source", doc["images"].size() - 1}});
        return static_cast<int>(doc["textures"].size() - 1);
    }
    bool write(const std::filesystem::path& file) {
        doc["asset"] = {{"version", "2.0"}, {"generator", "engine anim::save"}};
        doc["buffers"] = json::array({{{"byteLength", bin_.size()}}});
        std::string js = doc.dump();
        js.append((4 - js.size() % 4) % 4, ' ');
        align();
        std::ofstream out(file, std::ios::binary);
        const auto u32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
        u32(0x46546C67), u32(2), u32(static_cast<uint32_t>(12 + 8 + js.size() + 8 + bin_.size()));
        u32(static_cast<uint32_t>(js.size())), u32(0x4E4F534A), out.write(js.data(), static_cast<std::streamsize>(js.size()));
        u32(static_cast<uint32_t>(bin_.size())), u32(0x004E4942), out.write(reinterpret_cast<const char*>(bin_.data()), static_cast<std::streamsize>(bin_.size()));
        return static_cast<bool>(out);
    }

private:
    std::vector<uint8_t> bin_;
    void align() { bin_.resize((bin_.size() + 3) & ~size_t{3}, 0); }
};

json vec(Vector3 v) { return json::array({v.x, v.y, v.z}); }
bool isIdentity(const Matrix& m) {
    const Matrix id = MatrixIdentity();
    return std::memcmp(&m, &id, sizeof m) == 0;
}

} // namespace

bool save(const std::filesystem::path& file, const SaveData& d) {
    Glb g;
    json& doc = g.doc;
    doc["nodes"] = json::array();
    json sceneNodes = json::array();
    std::vector<int> boneNode;
    if (d.skeleton && !d.skeleton->names.empty()) {
        const Skeleton& s = *d.skeleton;
        int armature = -1;
        if (!isIdentity(s.above)) { // what sat above the roots
            Vector3 t, sc;
            Quaternion r;
            MatrixDecompose(s.above, &t, &r, &sc);
            doc["nodes"].push_back({{"name", "Armature"}, {"translation", vec(t)}, {"rotation", {r.x, r.y, r.z, r.w}}, {"scale", vec(sc)}});
            armature = 0;
            sceneNodes.push_back(0);
        }
        const int first = static_cast<int>(doc["nodes"].size());
        for (size_t i = 0; i < s.size(); ++i) {
            const Xform& x = s.bind[i];
            boneNode.push_back(first + static_cast<int>(i));
            doc["nodes"].push_back({{"name", s.names[i]}, {"translation", vec(x.t)}, {"rotation", {x.r.x, x.r.y, x.r.z, x.r.w}}, {"scale", vec(x.s)}});
        }
        for (size_t i = 0; i < s.size(); ++i) {
            const int p = s.parents[i];
            if (p >= 0) doc["nodes"][static_cast<size_t>(boneNode[static_cast<size_t>(p)])]["children"].push_back(boneNode[i]);
            else if (armature >= 0) doc["nodes"][static_cast<size_t>(armature)]["children"].push_back(boneNode[i]);
            else sceneNodes.push_back(boneNode[i]);
        }
        std::vector<float> ibm;
        for (const Matrix& m : s.inverseBind) // column by column
            ibm.insert(ibm.end(), {m.m0, m.m1, m.m2, m.m3, m.m4, m.m5, m.m6, m.m7, m.m8, m.m9, m.m10, m.m11, m.m12, m.m13, m.m14, m.m15});
        doc["skins"] = json::array({{{"name", "Skeleton"}, {"joints", boneNode}, {"inverseBindMatrices", g.accessor(ibm.data(), s.size(), 16, "MAT4")}}});
    }
    for (const MaterialData& m : d.materials) {
        json pbr{{"baseColorFactor", {m.baseColor[0], m.baseColor[1], m.baseColor[2], m.baseColor[3]}}, {"metallicFactor", m.metallic}, {"roughnessFactor", m.roughness}};
        if (!m.image.empty())
            if (const int t = g.image(m.image); t >= 0) pbr["baseColorTexture"] = {{"index", t}};
        doc["materials"].push_back({{"name", m.name}, {"pbrMetallicRoughness", pbr}, {"doubleSided", m.doubleSided}});
    }
    for (size_t mi = 0; mi < d.meshes.size(); ++mi) {
        const MeshData& m = d.meshes[mi];
        const size_t n = m.positions.size() / 3;
        json attrs{{"POSITION", g.accessor(m.positions.data(), n, 3, "VEC3", true, 34962)}};
        if (m.normals.size() == n * 3) attrs["NORMAL"] = g.accessor(m.normals.data(), n, 3, "VEC3", false, 34962);
        if (m.texcoords.size() == n * 2) attrs["TEXCOORD_0"] = g.accessor(m.texcoords.data(), n, 2, "VEC2", false, 34962);
        const bool skinned = !boneNode.empty() && m.joints.size() == n * 4 && m.weights.size() == n * 4;
        if (skinned) {
            attrs["JOINTS_0"] = g.accessor(m.joints.data(), n, 4, "VEC4", false, 34962);
            attrs["WEIGHTS_0"] = g.accessor(m.weights.data(), n, 4, "VEC4", false, 34962);
        }
        json prim{{"attributes", attrs}};
        if (!m.indices.empty()) {
            if (n <= 65535) {
                const std::vector<uint16_t> small(m.indices.begin(), m.indices.end());
                prim["indices"] = g.accessor(small.data(), small.size(), 1, "SCALAR", false, 34963);
            } else {
                prim["indices"] = g.accessor(m.indices.data(), m.indices.size(), 1, "SCALAR", false, 34963);
            }
        }
        if (m.material >= 0 && static_cast<size_t>(m.material) < d.materials.size()) prim["material"] = m.material;
        doc["meshes"].push_back({{"name", "Mesh" + std::to_string(mi)}, {"primitives", json::array({prim})}});
        json node{{"name", "Mesh" + std::to_string(mi)}, {"mesh", mi}};
        if (skinned) node["skin"] = 0;
        doc["nodes"].push_back(node);
        sceneNodes.push_back(doc["nodes"].size() - 1);
    }
    for (const Clip& c : d.clips) {
        json samplers = json::array(), channels = json::array();
        for (const Channel& ch : c.channels) {
            const int bone = d.skeleton ? d.skeleton->find(ch.bone) : -1;
            if (bone < 0 || ch.times.empty()) continue;
            const int comps = ch.path == Path::Rotation ? 4 : 3;
            std::vector<float> values;
            values.reserve(ch.values.size() * static_cast<size_t>(comps));
            for (const Vector4& v : ch.values) values.insert(values.end(), {v.x, v.y, v.z}), comps == 4 ? values.push_back(v.w) : void();
            const int in = g.accessor(ch.times.data(), ch.times.size(), 1, "SCALAR", true);
            const int out = g.accessor(values.data(), ch.values.size(), comps, comps == 4 ? "VEC4" : "VEC3");
            samplers.push_back({{"input", in}, {"output", out}, {"interpolation", ch.interp == Interp::Step ? "STEP" : ch.interp == Interp::Cubic ? "CUBICSPLINE" : "LINEAR"}});
            channels.push_back({{"sampler", samplers.size() - 1},
                                {"target", {{"node", boneNode[static_cast<size_t>(bone)]}, {"path", ch.path == Path::Rotation ? "rotation" : ch.path == Path::Translation ? "translation" : "scale"}}}});
        }
        if (!channels.empty()) doc["animations"].push_back({{"name", c.name}, {"samplers", samplers}, {"channels", channels}});
    }
    doc["scenes"] = json::array({{{"nodes", sceneNodes}}});
    doc["scene"] = 0;
    return g.write(file);
}

} // namespace eng::anim
