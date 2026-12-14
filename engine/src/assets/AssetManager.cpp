#include "engine/assets/AssetManager.hpp"

namespace eng {

namespace {

constexpr std::string_view kBuiltin = "builtin:";

Model loadBuiltin(std::string_view name) {
    if (name == "sphere") return LoadModelFromMesh(GenMeshSphere(0.5f, 24, 24));
    if (name == "plane") return LoadModelFromMesh(GenMeshPlane(1.0f, 1.0f, 1, 1));
    if (name != "cube") TraceLog(LOG_WARNING, "ASSETS: unknown builtin '%.*s', using cube", int(name.size()), name.data());
    return LoadModelFromMesh(GenMeshCube(1.0f, 1.0f, 1.0f));
}

} // namespace

AssetManager::AssetManager(std::filesystem::path root) : root_(std::move(root)) {}

AssetManager::~AssetManager() { setRoot({}); }

void AssetManager::setRoot(std::filesystem::path root) {
    models_.clear([](Model& m) { UnloadModel(m); });
    textures_.clear([](Texture2D& t) { UnloadTexture(t); });
    root_ = std::move(root);
}

ModelHandle AssetManager::model(std::string_view key) {
    return models_.acquire(key, [this](std::string_view k) {
        if (k.starts_with(kBuiltin)) return loadBuiltin(k.substr(kBuiltin.size()));
        const std::string path = (root_ / k).string();
        Model m = LoadModel(path.c_str());
        if (m.meshCount > 0 && m.meshes[0].vertexCount > 0) return m;
        UnloadModel(m); // missing/corrupt file: keep the handle valid with a visible fallback
        TraceLog(LOG_WARNING, "ASSETS: failed to load '%s', using cube", path.c_str());
        return loadBuiltin("cube");
    });
}

TextureHandle AssetManager::texture(std::string_view key) {
    return textures_.acquire(key, [this](std::string_view k) {
        const std::string path = (root_ / k).string();
        return LoadTexture(path.c_str());
    });
}

} // namespace eng
