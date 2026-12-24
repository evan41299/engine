#include "engine/render/Lods.hpp"
#include "engine/gfx/Gfx.hpp"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

#include <nlohmann/json.hpp>
#include <raymath.h>

#include "engine/core/Platform.hpp"

namespace eng {

LodChain& LodChain::operator=(LodChain&& o) noexcept {
    if (this != &o) {
        release();
        levels = std::move(o.levels);
        errors = std::move(o.errors);
        triangles = std::move(o.triangles);
        owned = std::move(o.owned);
        o.levels.clear();
        o.owned.clear();
    }
    return *this;
}

void LodChain::release() noexcept {
    for (Mesh& m : owned) UnloadMesh(m);
    for (size_t i = 1; i < levels.size(); ++i) MemFree(levels[i].meshes); // shallow copies: the meshes are in `owned` (or LOD0's)
    owned.clear();
    levels.clear();
}

lod::MeshData toMeshData(const Mesh& m) {
    lod::MeshData d;
    const auto n = static_cast<size_t>(m.vertexCount);
    const auto take = [n](auto* src, size_t per, auto& dst) {
        if (src) dst.assign(src, src + n * per);
    };
    take(m.vertices, 3, d.positions);
    take(m.normals, 3, d.normals);
    take(m.texcoords, 2, d.texcoords);
    take(m.texcoords2, 2, d.texcoords2);
    take(m.tangents, 4, d.tangents);
    take(m.colors, 4, d.colors);
    if (m.indices) d.indices.assign(m.indices, m.indices + static_cast<size_t>(m.triangleCount) * 3);
    return d;
}

Mesh toMesh(const lod::MeshData& d) {
    Mesh m{};
    m.vertexCount = static_cast<int>(d.vertexCount());
    m.triangleCount = static_cast<int>(d.triangleCount());
    const auto give = [](const auto& src, auto*& dst) {
        if (src.empty()) return;
        using T = std::remove_reference_t<decltype(*dst)>;
        dst = static_cast<T*>(MemAlloc(static_cast<unsigned>(src.size() * sizeof(T)))); // raylib frees these (UnloadMesh)
        std::memcpy(dst, src.data(), src.size() * sizeof(T));
    };
    give(d.positions, m.vertices);
    give(d.normals, m.normals);
    give(d.texcoords, m.texcoords);
    give(d.texcoords2, m.texcoords2);
    give(d.tangents, m.tangents);
    give(d.colors, m.colors);
    if (!d.indices.empty()) {
        m.indices = static_cast<unsigned short*>(MemAlloc(static_cast<unsigned>(d.indices.size() * sizeof(unsigned short))));
        for (size_t i = 0; i < d.indices.size(); ++i) m.indices[i] = static_cast<unsigned short>(d.indices[i]);
    }
    gfx::uploadMesh(m, false);
    return m;
}

lod::Settings lodSettingsFor(const std::filesystem::path& modelFile, bool& enabled) {
    lod::Settings s;
    enabled = true;
    std::filesystem::path side = modelFile;
    side += ".lod.json";
    std::ifstream in(side);
    if (!in) return s;
    const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    if (!j.is_object()) return s;
    enabled = j.value("enabled", true);
    s.levels = std::clamp(j.value("levels", s.levels), 0, 6);
    s.reduction = std::clamp(j.value("reduction", s.reduction), 0.1f, 0.9f);
    s.error = std::clamp(j.value("error", s.error), 0.0001f, 0.5f);
    s.minTriangles = std::max(j.value("minTriangles", s.minTriangles), 4);
    return s;
}

namespace {

// The cache file: "LODC", key, mesh count, then per mesh a LodBuild blob (length-prefixed).
constexpr uint32_t kChainMagic = 0x43444F4C; // "LODC"

bool readCache(const std::filesystem::path& file, uint64_t key, size_t meshes, std::vector<std::vector<lod::Level>>& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    size_t at = 0;
    const auto get = [&](auto& v) {
        if (at + sizeof(v) > bytes.size()) return false;
        std::memcpy(&v, bytes.data() + at, sizeof(v));
        at += sizeof(v);
        return true;
    };
    uint32_t magic = 0, count = 0;
    uint64_t stored = 0;
    if (!get(magic) || magic != kChainMagic || !get(stored) || stored != key || !get(count) || count != meshes) return false;
    out.assign(meshes, {});
    for (auto& levels : out) {
        uint64_t len = 0;
        if (!get(len) || len > bytes.size() - at || !lod::deserialize(std::span(bytes).subspan(at, len), levels)) return false;
        at += len;
    }
    return at == bytes.size();
}

void writeCache(const std::filesystem::path& file, uint64_t key, const std::vector<std::vector<lod::Level>>& chains) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::vector<unsigned char> out;
    const auto put = [&](const auto& v) {
        const auto* p = reinterpret_cast<const unsigned char*>(&v);
        out.insert(out.end(), p, p + sizeof(v));
    };
    put(kChainMagic), put(key), put(static_cast<uint32_t>(chains.size()));
    for (const auto& levels : chains) {
        const auto blob = lod::serialize(levels);
        put(static_cast<uint64_t>(blob.size()));
        out.insert(out.end(), blob.begin(), blob.end());
    }
    const std::filesystem::path temp = file.string() + ".tmp"; // a crash mid-write never leaves half a cache file
    std::ofstream(temp, std::ios::binary).write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    std::filesystem::rename(temp, file, ec);
}

float extentOf(const lod::MeshData& m) {
    if (m.positions.empty()) return 0.0f;
    Vector3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (size_t i = 0; i < m.positions.size(); i += 3) {
        const Vector3 p{m.positions[i], m.positions[i + 1], m.positions[i + 2]};
        lo = Vector3Min(lo, p), hi = Vector3Max(hi, p);
    }
    const Vector3 size = Vector3Subtract(hi, lo);
    return std::max({size.x, size.y, size.z}); // meshoptimizer's errors are relative to this
}

} // namespace

LodChain buildLodChain(const Model& model, const lod::Settings& settings, const std::filesystem::path& cacheFile, uint64_t key) {
    LodChain chain;
    chain.levels.push_back(model);
    chain.errors.push_back(0.0f);
    int tris0 = 0;
    for (int i = 0; i < model.meshCount; ++i) tris0 += model.meshes[i].triangleCount;
    chain.triangles.push_back(tris0);

    // Per mesh: its levels (skinned meshes keep LOD0: bone weights aren't carried yet).
    const auto meshCount = static_cast<size_t>(model.meshCount);
    std::vector<std::vector<lod::Level>> perMesh;
    if (cacheFile.empty() || !readCache(cacheFile, key, meshCount, perMesh)) {
        perMesh.assign(meshCount, {});
        for (size_t i = 0; i < meshCount; ++i) {
            const Mesh& m = model.meshes[i];
            if (m.boneIds || !m.vertices) continue;
            lod::MeshData data = toMeshData(m);
            lod::ensureIndexed(data);
            perMesh[i] = lod::build(data, settings);
        }
        if (!cacheFile.empty()) writeCache(cacheFile, key, perMesh);
    }

    size_t depth = 0;
    for (const auto& levels : perMesh) depth = std::max(depth, levels.size());
    std::vector<int> lastOwned(meshCount, -1); // index into chain.owned of each mesh's latest level
    for (size_t level = 1; level <= depth; ++level) {
        Model m = model;
        m.meshes = static_cast<Mesh*>(MemAlloc(static_cast<unsigned>(meshCount * sizeof(Mesh))));
        float error = 0.0f;
        int tris = 0;
        for (size_t i = 0; i < meshCount; ++i) {
            const auto& levels = perMesh[i];
            if (level <= levels.size()) {
                const lod::Level& l = levels[level - 1];
                chain.owned.push_back(toMesh(l.mesh));
                lastOwned[i] = static_cast<int>(chain.owned.size()) - 1;
                error = std::max(error, l.error * extentOf(l.mesh));
            }
            m.meshes[i] = lastOwned[i] >= 0 ? chain.owned[static_cast<size_t>(lastOwned[i])] : model.meshes[i]; // shallow: shared buffers
            tris += m.meshes[i].triangleCount;
        }
        chain.levels.push_back(m);
        chain.errors.push_back(std::max(error, chain.errors.back())); // never claims to be closer than the level before
        chain.triangles.push_back(tris);
    }
    return chain;
}

} // namespace eng
