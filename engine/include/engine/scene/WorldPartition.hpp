#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <entt/entity/fwd.hpp>
#include <raylib.h>

namespace eng {

class Scene;

/// World partition streaming during Play (World Settings > Partition): the level is a grid of cells
/// (the terrain's tiles). A cell with no streaming source (players, else cameras) within the load
/// range has its content put away: saved to memory and destroyed. It comes back, as it was saved,
/// with the same EntityIds (references find it again), when a source nears. Scripts on it start
/// fresh, like a new spawn.
///
/// What streams: top-level entities with a mesh or a physics body. Never: Streaming{alwaysLoaded},
/// owned entities (players' characters and their things), PlayerStarts, cameras, pooled entities,
/// and logic-only entities (a script without a mesh or body: game managers).
class WorldPartition {
public:
    struct Cell {
        int x = 0, z = 0;
        bool operator==(const Cell&) const = default;
    };
    struct CellHash {
        size_t operator()(Cell c) const noexcept { return std::hash<uint64_t>{}(static_cast<uint64_t>(static_cast<uint32_t>(c.x)) << 32 | static_cast<uint32_t>(c.z)); }
    };

    explicit WorldPartition(Scene& scene) : scene_(scene) {}

    /// Starts streaming with the level's settings (does nothing when the partition is off).
    void start();
    /// Puts cells away and brings them back around these points. Cheap between its sweeps (4 a second).
    /// `force`: sweep now, with no per-frame budget (tests, teleports).
    void update(std::span<const Vector3> sources, float dt, bool force = false);
    /// Brings every cell back (the level whole again) and stops.
    void stop();

    [[nodiscard]] bool active() const noexcept { return active_; }
    [[nodiscard]] Cell cellAt(Vector3 p) const noexcept;
    /// Cells with content put away right now.
    [[nodiscard]] std::vector<Cell> unloadedCells() const;
    [[nodiscard]] size_t storedEntities() const noexcept { return storedEntities_; }
    /// Would this entity stream (see the class comment)?
    [[nodiscard]] static bool streams(const entt::registry& reg, entt::entity e);

private:
    void unload(Cell c, std::vector<entt::entity>& roots);
    void load(Cell c);

    Scene& scene_;
    bool active_ = false;
    float cellSize_ = 256.0f, loadRange_ = 512.0f, keepRange_ = 640.0f;
    int perSweep_ = 2;
    float clock_ = 0.0f;
    struct Stored {
        std::vector<std::string> blobs; // entitiesToJson documents, oldest first
        size_t entities = 0;
    };
    std::unordered_map<Cell, Stored, CellHash> stored_;
    size_t storedEntities_ = 0;
};

} // namespace eng
