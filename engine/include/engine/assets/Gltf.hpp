#pragma once
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json_fwd.hpp>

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

/// A parsed file: its JSON and its buffers' bytes (a .glb's BIN chunk, .bin files beside it, data: URIs).
struct Document {
    std::shared_ptr<const nlohmann::json> json; // null: not a glTF / didn't parse
    std::vector<std::string> buffers;
    [[nodiscard]] explicit operator bool() const noexcept { return json != nullptr; }
};
[[nodiscard]] Document load(const std::filesystem::path& file);

/// An accessor's elements as floats, `components` per element (normalized integers to 0..1 / -1..1, as the
/// spec says; plain integers as their value). Empty if it's missing or out of its buffer.
struct Floats {
    std::vector<float> values;
    int components = 0;
    [[nodiscard]] size_t count() const noexcept { return components ? values.size() / static_cast<size_t>(components) : 0; }
};
[[nodiscard]] Floats read(const Document& doc, int accessor);

/// What would stop it loading: "missing car.bin" (a buffer it needs isn't next to it), else "".
[[nodiscard]] std::string problem(const std::filesystem::path& file);

} // namespace eng::gltf
