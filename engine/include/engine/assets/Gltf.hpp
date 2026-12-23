#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace eng::gltf {

/// The files a .gltf / .glb points at (buffers and images; not data: URIs), as paths relative to its
/// folder, decoded ("my%20tex.png": "my tex.png"). Empty for other files or ones that don't parse.
struct External {
    std::string path;
    bool buffer = false; // geometry: without it the model can't load at all (images only lose their texture)
};
[[nodiscard]] std::vector<External> externalFiles(const std::filesystem::path& file);

/// A glTF's main material (the one most primitives use), its PBR basics: what the editor turns into a
/// MasterLit instance on import.
struct Material {
    std::string name;
    float baseColor[4]{1, 1, 1, 1}; // linear
    float metallic = 1.0f, roughness = 1.0f;
    float emissive[3]{0, 0, 0};     // linear
    bool doubleSided = false;
    std::filesystem::path albedo;   // the base color image (an embedded one written to `imageOut` + its extension), or empty
};
/// Reads it; an image packed in the file is written out as `imageOut`.png / .jpg. Nullopt: no material.
[[nodiscard]] std::optional<Material> mainMaterial(const std::filesystem::path& file, const std::filesystem::path& imageOut);

/// What would stop it loading: "missing car.bin" (a buffer it needs isn't next to it), else "".
[[nodiscard]] std::string problem(const std::filesystem::path& file);

} // namespace eng::gltf
