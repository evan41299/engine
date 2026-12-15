#include "engine/assets/AssetManager.hpp"
#include "engine/core/Platform.hpp"

namespace eng {

namespace {

constexpr std::string_view kBuiltin = "builtin:";
constexpr std::string_view kEngine = "engine:";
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
    return {};
}

AssetManager::AssetManager(std::filesystem::path root) : root_(std::move(root)) {}

AssetManager::~AssetManager() { setRoot({}); }

void AssetManager::setRoot(std::filesystem::path root) {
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
