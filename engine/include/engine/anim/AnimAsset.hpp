#pragma once
// Skeletons and clips from model files (glTF 2.0: .glb / .gltf): a rigged mesh's skeleton and whatever clips
// it carries, or a file of clips only (an animation pack). Cached by asset key, re-read when the file changes.
#include <filesystem>
#include <memory>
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

/// The file's first skin and all of its animations. Empty for a file that isn't glTF.
[[nodiscard]] Asset load(const std::filesystem::path& file);
/// load() by asset key, kept while the file is unchanged. Null: missing, or not a glTF.
[[nodiscard]] std::shared_ptr<const Asset> cached(const AssetManager& assets, std::string_view key);

} // namespace eng::anim
