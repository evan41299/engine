#pragma once
#include <filesystem>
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

/// What would stop it loading: "missing car.bin" (a buffer it needs isn't next to it), else "".
[[nodiscard]] std::string problem(const std::filesystem::path& file);

} // namespace eng::gltf
