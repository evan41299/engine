#include "engine/render/LodBuild.hpp"

#include <algorithm>
#include <cstring>

#include <meshoptimizer.h>

namespace eng::lod {

namespace {

/// Every per-vertex array with its element size, for remapping them all the same way.
template <class F> void eachStream(MeshData& m, F&& f) {
    f(m.positions, 3);
    f(m.normals, 3);
    f(m.texcoords, 2);
    f(m.texcoords2, 2);
    f(m.tangents, 4);
    f(m.colors, 4);
}

/// Keeps only the vertices `indices` uses, in first-use order (better fetch locality), and remaps.
MeshData compact(const MeshData& src, std::vector<uint32_t> indices) {
    const size_t vcount = src.vertexCount();
    std::vector<unsigned int> remap(vcount);
    const size_t used = meshopt_optimizeVertexFetchRemap(remap.data(), indices.data(), indices.size(), vcount);
    MeshData out;
    const auto copy = [&](const auto& in, auto& dst, size_t n) {
        if (in.empty()) return;
        dst.resize(used * n);
        meshopt_remapVertexBuffer(dst.data(), in.data(), vcount, n * sizeof(in[0]), remap.data());
    };
    copy(src.positions, out.positions, 3);
    copy(src.normals, out.normals, 3);
    copy(src.texcoords, out.texcoords, 2);
    copy(src.texcoords2, out.texcoords2, 2);
    copy(src.tangents, out.tangents, 4);
    copy(src.colors, out.colors, 4);
    out.indices.resize(indices.size());
    meshopt_remapIndexBuffer(out.indices.data(), indices.data(), indices.size(), remap.data());
    return out;
}

} // namespace

void ensureIndexed(MeshData& m) {
    if (!m.indices.empty() || m.positions.empty()) return;
    const size_t vcount = m.vertexCount();
    std::vector<meshopt_Stream> streams;
    eachStream(m, [&](auto& v, size_t n) {
        if (!v.empty()) streams.push_back({v.data(), n * sizeof(v[0]), n * sizeof(v[0])});
    });
    std::vector<unsigned int> remap(vcount);
    const size_t unique = meshopt_generateVertexRemapMulti(remap.data(), nullptr, vcount, vcount, streams.data(), streams.size());
    eachStream(m, [&](auto& v, size_t n) {
        if (v.empty()) return;
        auto out = v;
        out.resize(unique * n);
        meshopt_remapVertexBuffer(out.data(), v.data(), vcount, n * sizeof(v[0]), remap.data());
        v = std::move(out);
    });
    m.indices.assign(remap.begin(), remap.end()); // unindexed: vertex i is index i, remapped
}

void optimize(MeshData& m) {
    if (m.indices.empty()) return;
    meshopt_optimizeVertexCache(m.indices.data(), m.indices.data(), m.indices.size(), m.vertexCount());
    m = compact(m, m.indices);
}

std::vector<Level> build(const MeshData& source, const Settings& s) {
    std::vector<Level> out;
    if (source.indices.empty() || static_cast<int>(source.triangleCount()) < s.minTriangles) return out;
    const size_t vcount = source.vertexCount();

    // Normals and UVs steer the simplifier (seams and creases survive); positions alone otherwise.
    constexpr size_t kAttrs = 5;
    std::vector<float> attrs;
    const bool hasNormals = source.normals.size() == vcount * 3, hasUV = source.texcoords.size() == vcount * 2;
    if (hasNormals || hasUV) {
        attrs.resize(vcount * kAttrs, 0.0f);
        for (size_t v = 0; v < vcount; ++v) {
            if (hasNormals) std::memcpy(&attrs[v * kAttrs], &source.normals[v * 3], 3 * sizeof(float));
            if (hasUV) std::memcpy(&attrs[v * kAttrs + 3], &source.texcoords[v * 2], 2 * sizeof(float));
        }
    }
    const float weights[kAttrs] = {hasNormals ? 0.5f : 0.0f, hasNormals ? 0.5f : 0.0f, hasNormals ? 0.5f : 0.0f, hasUV ? 1.0f : 0.0f, hasUV ? 1.0f : 0.0f};

    std::vector<uint32_t> current = source.indices, next(source.indices.size());
    float error = s.error;
    for (int level = 0; level < s.levels; ++level, error *= 2.0f) {
        const size_t target = std::max<size_t>(3, static_cast<size_t>(static_cast<float>(current.size() / 3) * s.reduction) * 3);
        float got = 0.0f;
        const size_t n = attrs.empty()
                             ? meshopt_simplify(next.data(), current.data(), current.size(), source.positions.data(), vcount, 12, target, error, 0, &got)
                             : meshopt_simplifyWithAttributes(next.data(), current.data(), current.size(), source.positions.data(), vcount, 12,
                                                              attrs.data(), kAttrs * sizeof(float), weights, kAttrs, nullptr, target, error, 0, &got);
        if (n == 0 || n > current.size() * 9 / 10) break; // couldn't reduce within the error budget: done
        std::vector<uint32_t> indices(next.begin(), next.begin() + static_cast<std::ptrdiff_t>(n));
        meshopt_optimizeVertexCache(indices.data(), indices.data(), n, vcount);
        Level l{compact(source, indices), got};
        if (static_cast<int>(l.mesh.vertexCount()) > s.maxVertices) break;
        out.push_back(std::move(l));
        current = std::move(indices); // simplify further from this level, not from LOD0 (faster, consistent)
        next.resize(current.size());
    }
    return out;
}

uint64_t hashBytes(std::span<const unsigned char> bytes, uint64_t h) noexcept {
    for (const unsigned char b : bytes) h = (h ^ b) * 1099511628211ULL;
    return h;
}

// ---- cache blobs: "LOD1", level count, then per level: error, then each array as (count, bytes) ----

namespace {
constexpr uint32_t kMagic = 0x31444F4C; // "LOD1": bump when the layout or the builder changes

template <class T> void put(std::vector<unsigned char>& out, const T& v) {
    const auto* p = reinterpret_cast<const unsigned char*>(&v);
    out.insert(out.end(), p, p + sizeof(T));
}
template <class T> void putArray(std::vector<unsigned char>& out, const std::vector<T>& v) {
    put(out, static_cast<uint64_t>(v.size()));
    const auto* p = reinterpret_cast<const unsigned char*>(v.data());
    out.insert(out.end(), p, p + v.size() * sizeof(T));
}
struct Reader {
    std::span<const unsigned char> bytes;
    size_t at = 0;
    template <class T> bool get(T& v) {
        if (at + sizeof(T) > bytes.size()) return false;
        std::memcpy(&v, bytes.data() + at, sizeof(T));
        at += sizeof(T);
        return true;
    }
    template <class T> bool getArray(std::vector<T>& v) {
        uint64_t n = 0;
        if (!get(n) || n > (bytes.size() - at) / sizeof(T)) return false;
        v.resize(n);
        std::memcpy(v.data(), bytes.data() + at, n * sizeof(T));
        at += n * sizeof(T);
        return true;
    }
};
} // namespace

std::vector<unsigned char> serialize(std::span<const Level> levels) {
    std::vector<unsigned char> out;
    put(out, kMagic);
    put(out, static_cast<uint32_t>(levels.size()));
    for (const Level& l : levels) {
        put(out, l.error);
        const MeshData& m = l.mesh;
        putArray(out, m.positions), putArray(out, m.normals), putArray(out, m.texcoords), putArray(out, m.texcoords2);
        putArray(out, m.tangents), putArray(out, m.colors), putArray(out, m.indices);
    }
    return out;
}

bool deserialize(std::span<const unsigned char> bytes, std::vector<Level>& out) {
    out.clear();
    Reader r{bytes};
    uint32_t magic = 0, count = 0;
    if (!r.get(magic) || magic != kMagic || !r.get(count) || count > 16) return false;
    out.resize(count);
    for (Level& l : out) {
        MeshData& m = l.mesh;
        if (!r.get(l.error) || !r.getArray(m.positions) || !r.getArray(m.normals) || !r.getArray(m.texcoords) || !r.getArray(m.texcoords2) ||
            !r.getArray(m.tangents) || !r.getArray(m.colors) || !r.getArray(m.indices))
        {
            out.clear();
            return false;
        }
    }
    if (r.at == bytes.size()) return true;
    out.clear(); // trailing bytes: not ours
    return false;
}

} // namespace eng::lod
