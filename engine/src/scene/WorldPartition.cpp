#include "engine/scene/WorldPartition.hpp"

#include <algorithm>
#include <cmath>

#include "engine/core/Profiler.hpp"
#include "engine/scene/Components.hpp"
#include "engine/scene/Hierarchy.hpp"
#include "engine/scene/Scene.hpp"
#include "engine/scene/SceneSerializer.hpp"

namespace eng {

namespace {
constexpr float kSweepInterval = 0.25f; // seconds between sweeps
} // namespace

bool WorldPartition::streams(const entt::registry& reg, entt::entity e) {
    if (!reg.valid(e) || reg.all_of<Parent>(e) || !reg.any_of<MeshRenderer, RigidBody>(e)) return false;
    for (const entt::entity x : hierarchy::subtree(reg, e)) {
        if (reg.any_of<Owner, PlayerStart, CameraComponent, Pooled, Inactive>(x)) return false;
        if (const auto* s = reg.try_get<Streaming>(x); s && s->alwaysLoaded) return false;
    }
    return true;
}

void WorldPartition::start() {
    stored_.clear();
    storedEntities_ = 0;
    const PartitionSettings& p = scene_.world().partition;
    active_ = p.enabled;
    cellSize_ = std::max(p.cellSize, 1.0f);
    loadRange_ = std::max(p.loadRange, 0.0f);
    keepRange_ = loadRange_ + std::max(p.unloadMargin, 0.0f);
    perSweep_ = std::max(p.cellsPerFrame, 1);
    clock_ = kSweepInterval; // first update sweeps
}

WorldPartition::Cell WorldPartition::cellAt(Vector3 p) const noexcept {
    return {static_cast<int>(std::floor(p.x / cellSize_)), static_cast<int>(std::floor(p.z / cellSize_))};
}

std::vector<WorldPartition::Cell> WorldPartition::unloadedCells() const {
    std::vector<Cell> out;
    out.reserve(stored_.size());
    for (const auto& [c, s] : stored_) out.push_back(c);
    return out;
}

void WorldPartition::update(std::span<const Vector3> sources, float dt, bool force) {
    if (!active_ || sources.empty()) return; // no one to stream around: leave everything as it is
    clock_ += dt;
    if (!force && clock_ < kSweepInterval) return;
    clock_ = 0.0f;
    ENG_PROFILE("World Partition");

    // Ground distance from a cell to the nearest source (0 inside it).
    const auto distance = [&](Cell c) {
        float best = 1e30f;
        for (const Vector3& s : sources) {
            const float dx = std::max({c.x * cellSize_ - s.x, s.x - (c.x + 1) * cellSize_, 0.0f});
            const float dz = std::max({c.z * cellSize_ - s.z, s.z - (c.z + 1) * cellSize_, 0.0f});
            best = std::min(best, std::sqrt(dx * dx + dz * dz));
        }
        return best;
    };
    const size_t budget = force ? SIZE_MAX : static_cast<size_t>(perSweep_);

    // Put away: streaming entities in cells beyond the keep range (where they are now: things move).
    auto& reg = scene_.registry();
    std::unordered_map<Cell, std::vector<entt::entity>, CellHash> leaving;
    for (auto [e, t] : reg.view<const TransformComponent>(entt::exclude<Parent>).each()) {
        const Cell c = cellAt(t.position);
        if (distance(c) > keepRange_ && streams(reg, e)) leaving[c].push_back(e);
    }
    std::vector<std::pair<float, Cell>> order;
    for (const auto& [c, list] : leaving) order.emplace_back(-distance(c), c); // farthest first
    std::ranges::sort(order, {}, [](const auto& p) { return p.first; });
    for (size_t i = 0; i < std::min(order.size(), budget); ++i) unload(order[i].second, leaving[order[i].second]);

    // Bring back: put-away cells within the load range, nearest first.
    order.clear();
    for (const auto& [c, s] : stored_)
        if (const float d = distance(c); d <= loadRange_) order.emplace_back(d, c);
    std::ranges::sort(order, {}, [](const auto& p) { return p.first; });
    for (size_t i = 0; i < std::min(order.size(), budget); ++i) load(order[i].second);
}

void WorldPartition::unload(Cell c, std::vector<entt::entity>& roots) {
    Stored& s = stored_[c];
    size_t count = 0;
    for (const entt::entity e : roots) count += hierarchy::subtree(scene_.registry(), e).size();
    s.blobs.push_back(scene_io::entitiesToJson(scene_, roots, -1));
    s.entities += count;
    storedEntities_ += count;
    for (const entt::entity e : roots) scene_.destroy(e);
}

void WorldPartition::load(Cell c) {
    const auto it = stored_.find(c);
    if (it == stored_.end()) return;
    for (const std::string& blob : it->second.blobs) (void)scene_io::restore(scene_, blob);
    storedEntities_ -= it->second.entities;
    stored_.erase(it);
}

void WorldPartition::stop() {
    if (!active_) return;
    while (!stored_.empty()) load(stored_.begin()->first);
    active_ = false;
}

} // namespace eng
