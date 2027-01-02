#include "engine/assets/AssetManager.hpp"
#include "engine/gfx/Gfx.hpp"
#include "engine/assets/Gltf.hpp"
#include "engine/assets/ModelImport.hpp"
#include "engine/plugin/Plugins.hpp"

#include <algorithm>
#include <fstream>

#include <nlohmann/json.hpp>
#include <vector>

#include <raymath.h>
#include <iterator>

#include "engine/core/Platform.hpp"

namespace eng {

namespace {

constexpr std::string_view kBuiltin = "builtin:";
constexpr std::string_view kEngine = "engine:";
constexpr std::string_view kPlugin = "plugin:"; // plugin:<Name>/<path in its content/>
constexpr std::string_view kSwaggi = "swaggi:";

/// `file` relative to `dir` with forward slashes, or "" if it's not inside.
std::string inside(const std::filesystem::path& dir, const std::filesystem::path& file) {
    if (dir.empty()) return {};
    std::error_code ec;
    const auto rel = std::filesystem::relative(std::filesystem::weakly_canonical(file, ec),
                                               std::filesystem::weakly_canonical(dir, ec), ec);
    if (ec || rel.empty() || *rel.begin() == "..") return {};
    return utf8Generic(rel);
}

/// Triangles with flat normals, wound to face away from `inside` (a point within the convex piece they bound).
struct MeshBuilder {
    std::vector<float> pos, nor, uv;
    void tri(Vector3 a, Vector3 b, Vector3 c, Vector3 inside) {
        Vector3 n = Vector3Normalize(Vector3CrossProduct(Vector3Subtract(b, a), Vector3Subtract(c, a)));
        const Vector3 mid = Vector3Scale(Vector3Add(Vector3Add(a, b), c), 1.0f / 3.0f);
        if (Vector3DotProduct(n, Vector3Subtract(mid, inside)) < 0.0f) std::swap(b, c), n = Vector3Negate(n);
        for (const Vector3& v : {a, b, c}) {
            pos.insert(pos.end(), {v.x, v.y, v.z});
            nor.insert(nor.end(), {n.x, n.y, n.z});
            // Box projection on the face's main axis: textures tile at 1 per meter on every side.
            const float ax = std::abs(n.x), ay = std::abs(n.y);
            const Vector2 t = ax >= ay && ax >= std::abs(n.z) ? Vector2{v.z, v.y} : ay >= std::abs(n.z) ? Vector2{v.x, v.z} : Vector2{v.x, v.y};
            uv.insert(uv.end(), {t.x + 0.5f, t.y + 0.5f});
        }
    }
    void quad(Vector3 a, Vector3 b, Vector3 c, Vector3 d, Vector3 inside) { tri(a, b, c, inside), tri(a, c, d, inside); }
    void box(Vector3 lo, Vector3 hi) {
        const Vector3 in = Vector3Scale(Vector3Add(lo, hi), 0.5f);
        const auto P = [&](int x, int y, int z) { return Vector3{x ? hi.x : lo.x, y ? hi.y : lo.y, z ? hi.z : lo.z}; };
        quad(P(0, 0, 0), P(1, 0, 0), P(1, 0, 1), P(0, 0, 1), in), quad(P(0, 1, 0), P(1, 1, 0), P(1, 1, 1), P(0, 1, 1), in);
        quad(P(0, 0, 0), P(0, 1, 0), P(0, 1, 1), P(0, 0, 1), in), quad(P(1, 0, 0), P(1, 1, 0), P(1, 1, 1), P(1, 0, 1), in);
        quad(P(0, 0, 0), P(1, 0, 0), P(1, 1, 0), P(0, 1, 0), in), quad(P(0, 0, 1), P(1, 0, 1), P(1, 1, 1), P(0, 1, 1), in);
    }
    Mesh upload() {
        Mesh m{};
        m.vertexCount = static_cast<int>(pos.size() / 3);
        m.triangleCount = m.vertexCount / 3;
        const auto copy = [](const std::vector<float>& v) {
            auto* p = static_cast<float*>(MemAlloc(static_cast<unsigned>(v.size() * sizeof(float))));
            std::copy(v.begin(), v.end(), p);
            return p;
        };
        m.vertices = copy(pos), m.normals = copy(nor), m.texcoords = copy(uv);
        gfx::uploadMesh(m, false);
        return m;
    }
};

/// A ramp filling the unit cube: low at +Z, high at -Z (the back).
Mesh wedgeMesh() {
    MeshBuilder b;
    const Vector3 in{0.0f, -0.2f, -0.2f};
    const Vector3 a{-0.5f, -0.5f, 0.5f}, bb{0.5f, -0.5f, 0.5f}, c{0.5f, -0.5f, -0.5f}, d{-0.5f, -0.5f, -0.5f}, e{0.5f, 0.5f, -0.5f}, f{-0.5f, 0.5f, -0.5f};
    b.quad(a, bb, c, d, in); // bottom
    b.quad(d, c, e, f, in);  // back
    b.quad(a, bb, e, f, in); // slope
    b.tri(a, d, f, in), b.tri(bb, c, e, in);
    return b.upload();
}

/// Four steps rising toward -Z, filling the unit cube.
Mesh stairsMesh(int steps = 4) {
    MeshBuilder b;
    for (int i = 0; i < steps; ++i) {
        const float z1 = 0.5f - static_cast<float>(i) / steps, z0 = 0.5f - static_cast<float>(i + 1) / steps;
        b.box({-0.5f, -0.5f, z0}, {0.5f, -0.5f + static_cast<float>(i + 1) / steps, z1});
    }
    return b.upload();
}

/// A 1 x 1 quad in its XY plane facing +Z (sprites: camera-facing materials turn it). Two extra
/// vertices no triangle uses stretch its bounds to a cube, so culling holds whichever way it turns.
Mesh quadMesh() {
    Mesh m{};
    m.vertexCount = 6;
    m.triangleCount = 2;
    const float pos[18] = {-0.5f, -0.5f, 0, 0.5f, -0.5f, 0, 0.5f, 0.5f, 0, -0.5f, 0.5f, 0, 0, 0, -0.5f, 0, 0, 0.5f};
    const float nor[18] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    const float uv[12] = {0, 1, 1, 1, 1, 0, 0, 0, 0.5f, 0.5f, 0.5f, 0.5f}; // raylib's v runs down the picture
    const unsigned short idx[6] = {0, 1, 2, 0, 2, 3};
    m.vertices = static_cast<float*>(MemAlloc(sizeof pos)), std::copy(pos, pos + 18, m.vertices);
    m.normals = static_cast<float*>(MemAlloc(sizeof nor)), std::copy(nor, nor + 18, m.normals);
    m.texcoords = static_cast<float*>(MemAlloc(sizeof uv)), std::copy(uv, uv + 12, m.texcoords);
    m.indices = static_cast<unsigned short*>(MemAlloc(sizeof idx)), std::copy(idx, idx + 6, m.indices);
    gfx::uploadMesh(m, false);
    return m;
}

Model loadBuiltin(std::string_view name) {
    const auto centered = [](Mesh m) { // raylib builds these from y = 0 up: center them like the cube
        Model model = LoadModelFromMesh(m);
        model.transform = MatrixTranslate(0.0f, -0.5f, 0.0f);
        return model;
    };
    if (name == "cylinder") return centered(GenMeshCylinder(0.5f, 1.0f, 24));
    if (name == "cone") return centered(GenMeshCone(0.5f, 1.0f, 24));
    if (name == "wedge") return LoadModelFromMesh(wedgeMesh());
    if (name == "stairs") return LoadModelFromMesh(stairsMesh());
    if (name == "quad") return LoadModelFromMesh(quadMesh());
    if (name == "sphere") return LoadModelFromMesh(GenMeshSphere(0.5f, 24, 24));
    if (name == "plane") return LoadModelFromMesh(GenMeshPlane(1.0f, 1.0f, 1, 1));
    if (name != "cube") TraceLog(LOG_WARNING, "ASSETS: unknown builtin '%.*s', using cube", int(name.size()), name.data());
    return LoadModelFromMesh(GenMeshCube(1.0f, 1.0f, 1.0f));
}

} // namespace

std::filesystem::path engineContentDir() {
    static const std::filesystem::path dir = [] {
        std::error_code ec;
        const std::filesystem::path beside = std::filesystem::path(GetApplicationDirectory()) / "content";
        return std::filesystem::is_directory(beside, ec) ? beside : std::filesystem::path(ENGINE_CONTENT_DIR);
    }();
    return dir;
}

std::filesystem::path swaggiShaderDir() {
    static const std::filesystem::path dir = [] {
        std::error_code ec;
        const std::filesystem::path shipped = engineContentDir() / "swaggi";
        return std::filesystem::is_directory(shipped, ec) ? shipped : std::filesystem::path(ENGINE_SWAGGI_SHADERS);
    }();
    return dir;
}

std::filesystem::path AssetManager::path(std::string_view key) const {
    if (key.starts_with(kBuiltin) || key.empty()) return {};
    if (key.starts_with(kEngine)) return engineContentDir() / key.substr(kEngine.size());
    if (key.starts_with(kSwaggi)) return swaggiShaderDir() / key.substr(kSwaggi.size());
    if (key.starts_with(kPlugin)) {
        const std::string_view rest = key.substr(kPlugin.size());
        const size_t slash = rest.find('/');
        const std::filesystem::path dir = plugins::manager().contentDir(rest.substr(0, slash));
        return dir.empty() || slash == std::string_view::npos ? std::filesystem::path{} : dir / rest.substr(slash + 1);
    }
    std::string onDisk;
    auto file = caseFix_.resolve(root_, key, &onDisk);
    if (!onDisk.empty())
        TraceLog(LOG_WARNING, "ASSETS: '%.*s' is spelled '%s' on disk; loading it, but fix the reference (case matters on Linux)",
                 int(key.size()), key.data(), onDisk.c_str());
    return file;
}

std::string AssetManager::keyOf(const std::filesystem::path& file) const {
    if (auto rel = inside(root_, file); !rel.empty()) return rel;
    if (auto rel = inside(swaggiShaderDir(), file); !rel.empty()) return std::string(kSwaggi) + rel;
    if (auto rel = inside(engineContentDir(), file); !rel.empty()) return std::string(kEngine) + rel;
    for (const plugins::Descriptor& d : plugins::manager().plugins())
        if (auto rel = inside(d.content(), file); !rel.empty()) return std::string(kPlugin) + d.name + "/" + rel;
    return {};
}

AssetManager::AssetManager(std::filesystem::path root) : root_(std::move(root)) {}

AssetManager::~AssetManager() { setRoot({}); }

void AssetManager::setRoot(std::filesystem::path root) {
    lods_.clear(); // before the models their LOD0s point at
    models_.clear([](Model& m) { UnloadModel(m); });
    textures_.clear([](Texture2D& t) { UnloadTexture(t); });
    root_ = std::move(root);
    caseFix_.clear();
    ++generation_;
}

ModelHandle AssetManager::model(std::string_view key) {
    return models_.acquire(key, [this](std::string_view k) {
        if (k.starts_with(kBuiltin)) return loadBuiltin(k.substr(kBuiltin.size()));
        const std::filesystem::path path = this->path(k);
        if (const std::string why = gltf::problem(path); !why.empty()) { // raylib crashes on a glTF without its buffers
            TraceLog(LOG_ERROR, "ASSETS: can't load '%s': %s. Using a cube", eng::utf8(path).c_str(), why.c_str());
            return loadBuiltin("cube");
        }
        Model m = LoadModel(eng::utf8(path).c_str());
        if (const ModelImport turn = ModelImport::read(path); !turn.identity()) m.transform = MatrixMultiply(m.transform, turn.matrix()); // its sidecar
        if (m.meshCount > 0 && m.meshes[0].vertexCount > 0) return m;
        UnloadModel(m); // missing/corrupt file: keep the handle valid with a visible fallback
        TraceLog(LOG_WARNING, "ASSETS: failed to load '%s', using cube", eng::utf8(path).c_str());
        return loadBuiltin("cube");
    });
}

ModelHandle AssetManager::replaceModel(std::string_view key, Model model) {
    const ModelHandle h = this->model(key);
    if (Model* slot = models_.slot(h)) {
        UnloadModel(*slot);
        *slot = model;
    }
    lods_.erase(h.id);
    ++modelRevision_;
    return h;
}

ModelHandle AssetManager::addModel(std::string_view key, Model model) {
    bool fresh = false;
    const ModelHandle h = models_.acquire(key, [&](std::string_view) { return fresh = true, model; });
    if (!fresh) {
        if (Model* slot = models_.slot(h)) UnloadModel(*slot), *slot = model;
        ++modelRevision_;
    }
    lods_.erase(h.id);
    lods_.emplace(h.id, buildLodChain(*get(h), {.levels = 0}, {}, 0));
    return h;
}

const LodChain& AssetManager::lods(ModelHandle h) const {
    if (const auto it = lods_.find(h.id); it != lods_.end()) return it->second;
    static const LodChain kNone;
    const Model* model = get(h);
    if (!model) return kNone;
    const std::string_view key = this->key(h);
    lod::Settings settings;
    bool enabled = true;
    std::filesystem::path cache;
    uint64_t hash = 0;
    if (!key.starts_with(kBuiltin)) {
        const std::filesystem::path file = path(key);
        settings = lodSettingsFor(file, enabled);
        // Cached by what the chain depends on: the file's bytes and the settings.
        std::ifstream in(file, std::ios::binary);
        const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        hash = lod::hashBytes(bytes);
        hash = lod::hashBytes({reinterpret_cast<const unsigned char*>(&settings), sizeof settings}, hash);
        if (!root_.empty())
            cache = root_.parent_path() / ".engine" / "cache" / "lod" / (std::to_string(hash) + ".lod");
    }
    LodChain chain;
    if (enabled) {
        chain = buildLodChain(*model, settings, cache, hash);
    } else { // LOD0 only
        chain = buildLodChain(*model, {.levels = 0}, {}, 0);
    }
    if (chain.count() > 1) TraceLog(LOG_INFO, "LOD: '%.*s' %d levels (%d -> %d triangles)", static_cast<int>(key.size()), key.data(), chain.count(), chain.triangles.front(), chain.triangles.back());
    return lods_.emplace(h.id, std::move(chain)).first->second;
}

namespace {

/// Mipmapped and smooth, or (pixel art, per its sidecar) sharp.
void finishTexture(Texture2D& t, bool point) {
    if (t.id == 0) return;
    if (point) return SetTextureFilter(t, TEXTURE_FILTER_POINT);
    if (t.mipmaps == 1) GenTextureMipmaps(&t);
    SetTextureFilter(t, TEXTURE_FILTER_TRILINEAR);
}

} // namespace

bool AssetManager::pointFiltered(const std::filesystem::path& picture) {
    std::filesystem::path side = picture;
    side += ".texture.json";
    std::ifstream in(side);
    if (!in) return false;
    const nlohmann::json j = nlohmann::json::parse(in, nullptr, false);
    return j.is_object() && j.value("filter", std::string{}) == "point";
}

TextureHandle AssetManager::texture(std::string_view key) {
    return textures_.acquire(key, [this](std::string_view k) {
        const std::filesystem::path path = this->path(k);
        Texture2D t = LoadTexture(eng::utf8(path).c_str());
        finishTexture(t, pointFiltered(path));
        return t;
    });
}

TextureHandle AssetManager::replaceTexture(std::string_view key, const Image& image) {
    const TextureHandle h = texture(key);
    Texture2D* slot = textures_.slot(h);
    if (!slot || !image.data) return h;
    Image copy = ImageCopy(image);
    ImageFormat(&copy, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
    const bool point = pointFiltered(path(key));
    if (slot->id && slot->width == copy.width && slot->height == copy.height && slot->format == copy.format && (point ? slot->mipmaps == 1 : true)) {
        UpdateTexture(*slot, copy.data); // same texture: materials holding it see the change
        if (!point && slot->mipmaps > 1) GenTextureMipmaps(slot);
        SetTextureFilter(*slot, point ? TEXTURE_FILTER_POINT : TEXTURE_FILTER_TRILINEAR);
    } else {
        if (slot->id) UnloadTexture(*slot);
        *slot = LoadTextureFromImage(copy);
        finishTexture(*slot, point);
        ++textureRevision_;
    }
    UnloadImage(copy);
    return h;
}

} // namespace eng
