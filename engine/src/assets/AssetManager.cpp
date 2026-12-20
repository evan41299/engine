#include "engine/assets/AssetManager.hpp"
#include "engine/plugin/Plugins.hpp"

#include <fstream>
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

Model loadBuiltin(std::string_view name) {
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
        Model m = LoadModel(eng::utf8(path).c_str());
        if (m.meshCount > 0 && m.meshes[0].vertexCount > 0) return m;
        UnloadModel(m); // missing/corrupt file: keep the handle valid with a visible fallback
        TraceLog(LOG_WARNING, "ASSETS: failed to load '%s', using cube", eng::utf8(path).c_str());
        return loadBuiltin("cube");
    });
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

TextureHandle AssetManager::texture(std::string_view key) {
    return textures_.acquire(key, [this](std::string_view k) {
        const std::filesystem::path path = this->path(k);
        Texture2D t = LoadTexture(eng::utf8(path).c_str());
        if (t.id != 0 && t.mipmaps == 1) {
            GenTextureMipmaps(&t);
            SetTextureFilter(t, TEXTURE_FILTER_TRILINEAR);
        }
        return t;
    });
}

} // namespace eng
