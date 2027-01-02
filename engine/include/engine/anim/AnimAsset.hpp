#pragma once
// Skeletons and clips from model files (glTF 2.0: .glb / .gltf): a rigged mesh's skeleton and whatever clips
// it carries, or a file of clips only (an animation pack). Cached by asset key, re-read when the file changes.
#include <filesystem>
#include <memory>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "engine/anim/Skeleton.hpp"

namespace eng {
class AssetManager;
}

namespace eng::anim {

struct Asset {
    std::shared_ptr<const Skeleton> skeleton; // null: no skin in the file
    std::vector<Clip> clips;
    [[nodiscard]] const Clip* clip(std::string_view name) const; // by name, case ignored; null: none
};

/// A mesh to write: flat arrays, 3 floats a position/normal, 2 a texcoord; 4 joints (skeleton bone indices) and
/// 4 weights a vertex when skinned.
struct MeshData {
    std::vector<float> positions, normals, texcoords;
    std::vector<uint8_t> joints;
    std::vector<float> weights;
    std::vector<uint32_t> indices; // empty: every three vertices a triangle
    int material = -1;
};
struct MaterialData {
    std::string name;
    float baseColor[4]{1, 1, 1, 1};
    float metallic = 0.0f, roughness = 0.8f;
    bool doubleSided = false;
    std::filesystem::path image; // its base color picture, packed into the file
};
/// What save() writes: meshes (skinned to `skeleton` when they have joints), the skeleton, clips on it.
struct SaveData {
    std::vector<MeshData> meshes;
    std::vector<MaterialData> materials;
    std::shared_ptr<const Skeleton> skeleton;
    std::vector<Clip> clips;
};
/// Writes a .glb (rigged model, animation pack, or both): what load() reads back.
bool save(const std::filesystem::path& file, const SaveData& data);

/// The file's first skin and all of its animations. Empty for a file that isn't glTF.
[[nodiscard]] Asset load(const std::filesystem::path& file);
/// load() by asset key, kept while the file is unchanged. Null: missing, or not a glTF.
[[nodiscard]] std::shared_ptr<const Asset> cached(const AssetManager& assets, std::string_view key);

} // namespace eng::anim
