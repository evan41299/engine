#pragma once
#include <cstdint>
#include <unordered_map>

#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/SceneSubsystem.hpp>

#include "terrain/Terrain.hpp"
#include "terrain/TerrainSettings.hpp"

namespace eng {

/// A level's terrain in a Scene: its settings (saved in the scene's "world" under "terrain"), the
/// runtime cache (tiles, meshes) and, while simulating, heightfield collision under whatever moves.
class TerrainSubsystem final : public SceneSubsystem {
public:
    explicit TerrainSubsystem(Scene& scene) : SceneSubsystem(scene) {}
    ~TerrainSubsystem() override;

    /// This level's terrain settings (edit, then the terrain follows on its next use).
    [[nodiscard]] TerrainSettings& settings() noexcept { return settings_; }
    /// The terrain, following the settings as they are now.
    [[nodiscard]] Terrain& terrain() const;
    /// Collision tiles alive right now.
    [[nodiscard]] size_t colliders() const noexcept { return bodies_.size(); }

    const char* settingsKey() const override { return "terrain"; }
    void readSettings(const nlohmann::json& j) override;
    void writeSettings(nlohmann::json& j) const override;
    void resetSettings() override { settings_ = {}; }
    void beforePhysicsStep(float dt) override;
    void stoppedSimulating() override;
    void collectDraws(Vector3 viewer, bool staticMeshes, std::vector<SubsystemDraw>& out) override;
    void appendStaticGeometry(MaterialLibrary& materials, std::vector<StaticMesh>& out) const override;
    uint64_t staticGeometryHash(MaterialLibrary& materials) const override;
    std::optional<float> groundHeight(float x, float z) const override;
    std::optional<Vector3> raycastGround(Vector3 from, Vector3 direction, float maxDistance) const override;

private:
    TerrainSettings settings_;
    mutable Terrain terrain_;
    std::vector<Terrain::ChunkDraw> chunks_;
    struct Body {
        BodyId body = 0;
        uint64_t lastNeeded = 0; // physics step
    };
    std::unordered_map<uint64_t, Body> bodies_; // by tile (x << 32 | z)
    uint64_t bodiesVersion_ = 0;                // the shape those were made from
};

} // namespace eng
