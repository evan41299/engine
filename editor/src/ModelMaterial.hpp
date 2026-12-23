#pragma once
// An imported glTF's look as a MasterLit instance beside it (<model>.mat.json): its base color (factor
// and image, by UV), metallic, roughness, glow and two-sidedness. Placing the model uses it.
#include <filesystem>
#include <string>
#include <string_view>

namespace editor {

/// The instance key for a model asset key ("models/car.glb": "models/car.mat.json"), making it from the
/// glTF's main material the first time. "" for other models or a glTF without a material.
std::string modelMaterial(const std::filesystem::path& assetsRoot, std::string_view modelKey);

} // namespace editor
