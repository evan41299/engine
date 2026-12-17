#pragma once
#include <algorithm>
#include <filesystem>
#include <vector>

#include <raylib.h>

#include "engine/render/LodBuild.hpp"

namespace eng {

/// A model's LOD chain: LOD0 is the model itself, then simplified copies (LodBuild). Levels are full
/// raylib Models, so anything that takes a Model (bounds, shadows, GI) takes a level. Meshes too small
/// to simplify are shared with the level before (same GPU buffers), not copied.
struct LodChain {
    std::vector<Model> levels;    // [0] = the source model (not owned)
    std::vector<float> errors;    // per level: how far its surface strays from LOD0, in model units (0 for LOD0)
    std::vector<int> triangles;   // per level
    std::vector<Mesh> owned;      // the generated meshes (freed with the chain)

    [[nodiscard]] int count() const noexcept { return static_cast<int>(levels.size()); }
    [[nodiscard]] const Model& level(int i) const noexcept { return levels[static_cast<size_t>(std::clamp(i, 0, count() - 1))]; }

    LodChain() = default;
    LodChain(const LodChain&) = delete;
    LodChain& operator=(const LodChain&) = delete;
    LodChain(LodChain&& o) noexcept { *this = std::move(o); }
    LodChain& operator=(LodChain&& o) noexcept;
    ~LodChain() { release(); }

private:
    void release() noexcept;
};

/// Build settings for a model file: the defaults, or `<file>.lod.json` beside it
/// ({"enabled": false} turns LODs off for it; "levels", "reduction", "error", "minTriangles").
[[nodiscard]] lod::Settings lodSettingsFor(const std::filesystem::path& modelFile, bool& enabled);

/// The chain for `model`: read from `cacheFile` when it matches `key` (file contents + settings),
/// else built and written there. Empty cacheFile: always built, never cached (built-in shapes).
[[nodiscard]] LodChain buildLodChain(const Model& model, const lod::Settings& settings, const std::filesystem::path& cacheFile, uint64_t key);

/// A raylib mesh as plain arrays (CPU copies raylib keeps after upload), and back (uploaded).
[[nodiscard]] lod::MeshData toMeshData(const Mesh& mesh);
[[nodiscard]] Mesh toMesh(const lod::MeshData& data);

} // namespace eng
