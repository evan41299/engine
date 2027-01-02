#include "destruction/FractureAsset.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

#include <nlohmann/json.hpp>
#include <raymath.h>

#include <engine/render/LodBuild.hpp>
#include <engine/scene/SceneSubsystem.hpp>

namespace eng {

namespace {

using json = nlohmann::json;
constexpr uint32_t kCacheFormat = 1;

// ---- the disk cache: the pieces as they came out (plain arrays) ----

template <class T> void put(std::ofstream& o, const T& v) { o.write(reinterpret_cast<const char*>(&v), sizeof v); }
template <class T> void putVec(std::ofstream& o, const std::vector<T>& v) {
    put(o, static_cast<uint32_t>(v.size()));
    o.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size() * sizeof(T)));
}
template <class T> bool get(std::ifstream& i, T& v) { return static_cast<bool>(i.read(reinterpret_cast<char*>(&v), sizeof v)); }
template <class T> bool getVec(std::ifstream& i, std::vector<T>& v) {
    uint32_t n = 0;
    if (!get(i, n) || n > (1u << 24)) return false;
    v.resize(n);
    return static_cast<bool>(i.read(reinterpret_cast<char*>(v.data()), static_cast<std::streamsize>(n * sizeof(T))));
}

void writeCache(const std::filesystem::path& file, const fracture::Result& r) {
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream o(file, std::ios::binary);
    if (!o) return;
    put(o, kCacheFormat), put(o, r.min), put(o, r.max);
    put(o, static_cast<uint32_t>(r.pieces.size()));
    for (const fracture::Piece& p : r.pieces) {
        putVec(o, p.mesh.vertices), putVec(o, p.mesh.indices), putVec(o, p.hull);
        put(o, p.center), put(o, p.min), put(o, p.max), put(o, p.volume), put(o, p.base);
    }
    putVec(o, r.bonds);
}

std::optional<fracture::Result> readCache(const std::filesystem::path& file) {
    std::ifstream i(file, std::ios::binary);
    uint32_t format = 0, count = 0;
    fracture::Result r;
    if (!i || !get(i, format) || format != kCacheFormat || !get(i, r.min) || !get(i, r.max) || !get(i, count) || count > 4096) return std::nullopt;
    r.pieces.resize(count);
    for (fracture::Piece& p : r.pieces)
        if (!getVec(i, p.mesh.vertices) || !getVec(i, p.mesh.indices) || !getVec(i, p.hull) || !get(i, p.center) || !get(i, p.min) ||
            !get(i, p.max) || !get(i, p.volume) || !get(i, p.base))
            return std::nullopt;
    if (!getVec(i, r.bonds)) return std::nullopt;
    return r;
}

/// A model of these meshes, with or without a GL context (headless: not uploaded, never drawn).
Model modelOf(std::span<const Mesh> meshes) {
    Model m{};
    m.transform = MatrixIdentity();
    m.meshCount = static_cast<int>(meshes.size()), m.materialCount = 1;
    m.meshes = static_cast<Mesh*>(MemAlloc(static_cast<unsigned>(sizeof(Mesh) * meshes.size())));
    std::ranges::copy(meshes, m.meshes);
    m.materials = static_cast<Material*>(MemAlloc(sizeof(Material)));
    if (IsWindowReady()) m.materials[0] = LoadMaterialDefault();
    else m.materials[0].maps = static_cast<MaterialMap*>(MemAlloc(sizeof(MaterialMap) * 12));
    m.meshMaterial = static_cast<int*>(MemAlloc(static_cast<unsigned>(sizeof(int) * meshes.size()))); // zeroed: material 0
    return m;
}
Model modelOf(Mesh mesh) { return modelOf(std::span<const Mesh>(&mesh, 1)); }

/// All the pieces in one model, kPiecesPerMesh a mesh; nullopt if a mesh wouldn't fit (too many vertices).
std::optional<Model> piecesModel(const fracture::Result& g, Color inside) {
    std::vector<Mesh> meshes;
    const std::span<const fracture::Piece> all = g.pieces;
    for (size_t first = 0; first < all.size(); first += kPiecesPerMesh) {
        Mesh m = fracture::toPiecesMesh(all.subspan(first, std::min<size_t>(kPiecesPerMesh, all.size() - first)), inside);
        if (m.vertexCount == 0) {
            for (Mesh& done : meshes) UnloadMesh(done);
            return std::nullopt;
        }
        meshes.push_back(m);
    }
    if (meshes.empty()) return std::nullopt;
    return modelOf(meshes);
}

uint64_t fold(uint64_t h, const void* data, size_t n) { return lod::hashBytes({static_cast<const unsigned char*>(data), n}, h); }

} // namespace

void FractureAsset::applyPreset(std::string_view preset) {
    using fracture::Pattern;
    fracture::Settings& s = settings;
    if (preset == "Wood") s.pattern = Pattern::Splinters, s.pieces = 14, s.grain = 5.0f, effect = "Dust", inside = {196, 160, 110, 255};
    else if (preset == "Stone") s.pattern = Pattern::Uniform, s.pieces = 18, effect = "Dust", inside = {150, 145, 138, 255};
    else if (preset == "Glass") s.pattern = Pattern::Radial, s.pieces = 30, effect = "Sparks", inside = {210, 230, 235, 255};
    else if (preset == "Brick") s.pattern = Pattern::Bricks, s.pieces = 24, s.grain = 2.0f, effect = "Dust", inside = {170, 90, 70, 255};
}

std::optional<FractureAsset> FractureAsset::load(const std::filesystem::path& file) {
    std::ifstream in(file);
    if (!in) return std::nullopt;
    const json j = json::parse(in, nullptr, false);
    if (!j.is_object()) return std::nullopt;
    FractureAsset a;
    a.model = j.value("model", a.model);
    a.settings.pattern = fracture::patternFrom(j.value("pattern", std::string("uniform")));
    a.settings.pieces = std::clamp(j.value("pieces", a.settings.pieces), 2, 256);
    a.settings.seed = j.value("seed", a.settings.seed);
    a.settings.grain = std::clamp(j.value("grain", a.settings.grain), 1.0f, 20.0f);
    if (const auto o = j.find("origin"); o != j.end() && o->is_array() && o->size() == 3) a.settings.origin = {(*o)[0], (*o)[1], (*o)[2]};
    if (const auto o = j.find("scale"); o != j.end() && o->is_array() && o->size() == 3)
        a.scale = Vector3Max({(*o)[0], (*o)[1], (*o)[2]}, {1e-3f, 1e-3f, 1e-3f});
    a.effect = j.value("effect", a.effect);
    if (const auto c = j.find("inside"); c != j.end() && c->is_array() && c->size() >= 3)
        a.inside = {(*c)[0].get<unsigned char>(), (*c)[1].get<unsigned char>(), (*c)[2].get<unsigned char>(), 255};
    a.dustTint = j.value("dustTint", a.dustTint);
    a.pulverize = std::min(j.value("pulverize", a.pulverize), 1.0f);
    return a;
}

bool FractureAsset::save(const std::filesystem::path& file) const {
    const json j{{"model", model},
                 {"pattern", fracture::patternName(settings.pattern)},
                 {"pieces", settings.pieces},
                 {"seed", settings.seed},
                 {"grain", settings.grain},
                 {"origin", {settings.origin.x, settings.origin.y, settings.origin.z}},
                 {"scale", {scale.x, scale.y, scale.z}},
                 {"effect", effect},
                 {"inside", {inside.r, inside.g, inside.b}},
                 {"dustTint", dustTint},
                 {"pulverize", pulverize}};
    std::ofstream out(file);
    return static_cast<bool>(out << j.dump(2) << '\n');
}

uint64_t FractureAsset::hash() const {
    uint64_t h = fold(1469598103934665603ULL, model.data(), model.size());
    const uint32_t parts[] = {static_cast<uint32_t>(settings.pattern), static_cast<uint32_t>(settings.pieces), settings.seed, kCacheFormat,
                              static_cast<uint32_t>(sizeof(fracture::Vertex))};
    h = fold(h, parts, sizeof parts);
    h = fold(h, &settings.grain, sizeof settings.grain);
    h = fold(h, &settings.origin, sizeof settings.origin);
    h = fold(h, &scale, sizeof scale);
    return fold(h, &inside, sizeof inside);
}

fracture::Result FractureAsset::cut(const fracture::MeshData& mesh) const {
    if (Vector3Equals(scale, {1, 1, 1})) return fracture::fracture(mesh, settings);
    fracture::MeshData sized = mesh;
    for (fracture::Vertex& v : sized.vertices) v.p = Vector3Multiply(v.p, scale);
    fracture::Settings s = settings;
    s.origin = Vector3Multiply(s.origin, scale);
    fracture::Result r = fracture::fracture(sized, s);
    // Back to the model's size: planes stay planes; a cut face's normal goes the other way (times the scale).
    const Vector3 inv = Vector3Divide({1, 1, 1}, scale);
    const float k = inv.x * inv.y * inv.z;
    for (fracture::Piece& p : r.pieces) {
        for (fracture::Vertex& v : p.mesh.vertices) {
            v.p = Vector3Multiply(v.p, inv);
            if (v.inside) v.n = Vector3Normalize(Vector3Multiply(v.n, scale));
        }
        for (Vector3& c : p.hull) c = Vector3Multiply(c, inv);
        p.center = Vector3Multiply(p.center, inv), p.min = Vector3Multiply(p.min, inv), p.max = Vector3Multiply(p.max, inv), p.volume *= k;
    }
    for (fracture::Bond& b : r.bonds) b.point = Vector3Multiply(b.point, inv), b.area *= k * std::max({scale.x, scale.y, scale.z});
    r.min = Vector3Multiply(r.min, inv), r.max = Vector3Multiply(r.max, inv);
    return r;
}

// ---- the library ----

std::shared_ptr<BuiltFracture> FractureLibrary::make(const std::string& name, const FractureAsset& asset, uint64_t hash, const fracture::MeshData* source) {
    auto out = std::make_shared<BuiltFracture>();
    const std::filesystem::path cache =
        assets_.root().empty() ? std::filesystem::path{} : assets_.root().parent_path() / ".engine" / "cache" / "fracture" / (std::to_string(hash) + ".bin");
    if (auto cached = cache.empty() || source ? std::nullopt : readCache(cache)) {
        out->geometry = std::move(*cached);
    } else if (source) {
        out->geometry = asset.cut(*source);
    } else {
        const Model* model = assets_.get(assets_.model(asset.model));
        if (!model || model->meshCount == 0) return nullptr;
        out->geometry = asset.cut(fracture::fromModel(*model));
        if (!cache.empty() && !out->geometry.pieces.empty()) writeCache(cache, out->geometry);
    }
    const auto& g = out->geometry;
    out->effect = asset.effect, out->inside = asset.inside, out->dustTint = asset.dustTint, out->pulverize = asset.pulverize;
    out->scale = asset.scale;
    out->size = std::max(Vector3Length(Vector3Multiply(Vector3Subtract(g.max, g.min), asset.scale)), 1e-3f);
    out->hulls.reserve(g.pieces.size());
    for (const fracture::Piece& pc : g.pieces) { // built now, placed (scaled) on bodies as it breaks
        std::vector<Vec3f> points;
        points.reserve(pc.hull.size());
        for (const Vector3 p : pc.hull) points.push_back({p.x, p.y, p.z});
        out->hulls.push_back(ConvexHull::make(points));
    }
    out->touching.resize(g.pieces.size());
    for (const fracture::Bond& b : g.bonds) out->touching[b.a].push_back(b.b), out->touching[b.b].push_back(b.a);
    for (size_t i = 0; i < g.pieces.size(); ++i) {
        out->volume += g.pieces[i].volume;
        out->models.push_back(assets_.addModel("builtin:fracture/" + name + "/" + std::to_string(i), modelOf(fracture::toMesh(g.pieces[i].mesh, asset.inside))));
    }
    if (auto all = piecesModel(g, asset.inside)) out->pieces = assets_.addModel("builtin:fracture/" + name + "/all", *all);
    return out;
}

std::shared_ptr<const BuiltFracture> FractureLibrary::build(const std::string& name, const FractureAsset& asset) {
    uint64_t h = asset.hash();
    std::error_code ec;
    const std::filesystem::path modelFile = assets_.path(asset.model);
    const auto stamp = std::filesystem::last_write_time(modelFile, ec);
    if (!ec) { // the model's bytes count too: edit the mesh, get new pieces
        std::ifstream in(modelFile, std::ios::binary);
        const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        h = lod::hashBytes(bytes, h);
    }
    Entry& e = built_[name];
    if (e.built && e.hash == h) return e.built->dustTint = asset.dustTint, e.built->pulverize = asset.pulverize, e.built; // not in the hash: no re-cut
    e = {h, stamp, make(name, asset, h)};
    return e.built;
}

std::shared_ptr<const BuiltFracture> FractureLibrary::buildFrom(const std::string& name, const FractureAsset& asset, const fracture::MeshData& source) {
    uint64_t h = asset.hash();
    for (const fracture::Vertex& v : source.vertices) h = fold(h, &v.p, sizeof v.p);
    h = fold(h, source.indices.data(), source.indices.size() * sizeof(uint32_t));
    Entry& e = built_[name];
    if (e.built && e.hash == h) return e.built->dustTint = asset.dustTint, e.built->pulverize = asset.pulverize, e.built;
    e = {h, {}, make(name, asset, h, &source)};
    return e.built;
}

std::shared_ptr<const BuiltFracture> FractureLibrary::get(const std::string& assetKey) {
    if (const auto it = built_.find(assetKey); it != built_.end() && it->second.built) return it->second.built; // asset edits: Reload (clear)
    const auto asset = FractureAsset::load(assets_.path(assetKey));
    if (!asset) return nullptr;
    return build(assetKey, *asset);
}

// ---- breaking ----

namespace destruction {

std::vector<Group> breakApart(const BuiltFracture& f, std::span<const uint16_t> pieces, Vector3 point, float energy, float strength,
                              float spread, bool anchorBase) {
    std::vector<Group> out;
    if (pieces.empty() || energy < strength || strength < 0.0f) return out;
    const auto& all = f.geometry.pieces;
    // Pieces whose middle is within reach come loose: half its size times spread at just enough energy, growing with
    // the square root of the rest (twice the energy reaches 1.4 times as far).
    const float reach = std::min(0.5f * f.size * std::max(spread, 0.0f) * std::sqrt(energy / std::max(strength, 1e-3f)), f.size * 2.0f);
    // 0: not in this group; 1: in it; 2: knocked loose; 3: placed in a chunk.
    std::vector<uint8_t> state(all.size(), 0);
    for (const uint16_t p : pieces) state[p] = 1;
    uint16_t nearest = pieces[0];
    float best = INFINITY;
    for (const uint16_t p : pieces) {
        const fracture::Piece& pc = all[p];
        const float d = Vector3Length(Vector3Multiply(Vector3Subtract(point, pc.center), f.scale));
        if (d < best) best = d, nearest = p;
        if (d <= reach) state[p] = 2;
    }
    state[nearest] = 2; // something always comes off
    std::vector<uint16_t> stack;
    for (const uint16_t p : pieces) {
        if (state[p] == 2) {
            out.push_back({{p}, false, true}); // knocked loose: it flies, even off the bottom row
            continue;
        }
        if (state[p] != 1) continue;
        Group g;
        stack.assign(1, p);
        state[p] = 3;
        while (!stack.empty()) {
            const uint16_t q = stack.back();
            stack.pop_back();
            g.pieces.push_back(q);
            g.anchored |= anchorBase && all[q].base;
            for (const uint16_t n : f.touching[q])
                if (state[n] == 1) state[n] = 3, stack.push_back(n);
        }
        out.push_back(std::move(g));
    }
    return out;
}

} // namespace destruction

} // namespace eng
