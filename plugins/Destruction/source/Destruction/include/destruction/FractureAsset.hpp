#pragma once
// A fracture asset (<name>.fracture.json): which model, cut how, what puff comes out. Small and reusable (every
// crate in a level can point at one); the pieces are made from it when first needed and cached on disk
// (.engine/cache/fracture), so breaking never cuts anything at runtime.
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <engine/assets/AssetManager.hpp>
#include <engine/physics/PhysicsWorld.hpp>

#include "destruction/Fracture.hpp"

namespace eng {

struct FractureAsset {
    static constexpr const char* kExtension = ".fracture.json";
    std::string model;                  // the intact mesh (asset key)
    fracture::Settings settings;
    std::string effect = "Dust";        // played where it breaks: a built-in effect (Dust, Sparks, Poof...) or a prefab
    Color inside{150, 135, 120, 255};   // the cut faces' vertex colour (materials that use vertex colour show it)
    bool dustTint = true;               // the dust takes the cut faces' colour (greyed); off: the cloud effect's own
    float pulverize = -1.0f;            // of the loose pieces near the impact, the share turned to dust; < 0: the project's
    Vector3 scale{1, 1, 1};             // cut as if the model were this size (the entity's scale: a 4 x 2 m wall of a
                                        // unit cube gets bricks, not stretched squares); the pieces fit the model as is

    /// The presets' settings (Wood, Stone, Glass, Brick), keeping the model and seed.
    void applyPreset(std::string_view preset);
    [[nodiscard]] static std::optional<FractureAsset> load(const std::filesystem::path& file);
    bool save(const std::filesystem::path& file) const;
    /// Changes whenever the pieces would (with the model file's own bytes folded in by the library).
    [[nodiscard]] uint64_t hash() const;
    /// The pieces of `mesh` (the model's own space) cut at `scale`.
    [[nodiscard]] fracture::Result cut(const fracture::MeshData& mesh) const;
};
inline constexpr const char* kFracturePresets[] = {"Wood", "Stone", "Glass", "Brick"};

/// A fracture asset's pieces, ready to spawn: geometry, physics shapes, who's glued to whom, and a model each.
struct BuiltFracture {
    fracture::Result geometry;
    std::vector<ModelHandle> models;             // one per piece
    ModelHandle pieces{}; // all of them in one model (kPiecesPerMesh a mesh) for one draw per broken thing; invalid: too big
    std::vector<std::vector<uint16_t>> touching; // per piece: its bonded neighbours
    std::vector<std::shared_ptr<const ConvexHull>> hulls; // per piece: its collision shape, built once (null: flat)
    std::string effect;
    Color inside{150, 135, 120, 255}; // the cut faces' colour (and the dust's, greyed)
    bool dustTint = true;             // the asset's: dust in the cut faces' colour
    float pulverize = -1.0f;          // the asset's (< 0: the project's)
    float volume = 0.0f; // of all the pieces
    float size = 1.0f;   // the whole's diagonal (at `scale`)
    Vector3 scale{1, 1, 1}; // the size it was cut at (distances that decide what breaks are measured there)
    [[nodiscard]] size_t count() const noexcept { return geometry.pieces.size(); }
};

/// The pieces of every fracture asset used, by asset key (and remade when the asset or its model changes).
class FractureLibrary {
public:
    explicit FractureLibrary(AssetManager& assets) : assets_(assets) {}
    /// The asset's pieces (made or read from the cache the first time; models uploaded when a window is open).
    /// Null when the asset or its model can't be read.
    std::shared_ptr<const BuiltFracture> get(const std::string& assetKey);
    /// Pieces for an asset that isn't saved (the Fracture mode's draft): cached under `name` until it changes.
    std::shared_ptr<const BuiltFracture> build(const std::string& name, const FractureAsset& asset);
    /// The same, cutting `source` instead of loading the asset's model (a mesh already in hand: the editor's
    /// selection, tests). Cached under `name` (later get(name) finds it) until the asset's settings change.
    std::shared_ptr<const BuiltFracture> buildFrom(const std::string& name, const FractureAsset& asset, const fracture::MeshData& source);
    /// Forgets `name` (it's made again next time: the asset file changed).
    void forget(const std::string& name) { built_.erase(name); }
    void clear() { built_.clear(); }

private:
    struct Entry {
        uint64_t hash = 0;
        std::filesystem::file_time_type stamp{};
        std::shared_ptr<BuiltFracture> built;
    };
    std::shared_ptr<BuiltFracture> make(const std::string& name, const FractureAsset& asset, uint64_t hash, const fracture::MeshData* source = nullptr);
    AssetManager& assets_;
    std::unordered_map<std::string, Entry> built_;
};

namespace destruction {

struct Group {
    std::vector<uint16_t> pieces;
    bool anchored = false; // holds a base piece of something anchored (stays put: what's left of a wall)
    bool loose = false;    // knocked out by the impact itself
};

/// Where `pieces` (a whole, or a chunk of one) come apart when hit at `point` (the fracture's own space) with
/// `energy` joules: nothing below `strength`; above it the pieces within reach of the impact (spread x its size x
/// sqrt(energy / strength)) are knocked loose one by one and the rest stay in chunks still glued together.
[[nodiscard]] std::vector<Group> breakApart(const BuiltFracture& f, std::span<const uint16_t> pieces, Vector3 point, float energy,
                                            float strength, float spread, bool anchorBase);

} // namespace destruction

} // namespace eng
