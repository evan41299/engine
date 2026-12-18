#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace eng {

/// Who an entity is, for good: unique within its scene, saved with it, and kept across save/load,
/// undo, Play and Stop (entt::entity handles are none of these). Prefab instances, pastes and
/// duplicates get fresh ones. Saved as 16 hex digits: JSON numbers lose precision past 2^53.
/// Scripts hold entities by this number too (Swag handle devices), so a reference survives an entity
/// streaming out and back in.
struct EntityId {
    static constexpr const char* kName = "Id";
    uint64_t value = 0; // 0 = none

    [[nodiscard]] explicit operator bool() const noexcept { return value != 0; }
    friend bool operator==(EntityId, EntityId) = default;

    [[nodiscard]] static EntityId generate();                          // random, never 0
    [[nodiscard]] std::string str() const;                             // "00f3a9c4e1b2d607"
    [[nodiscard]] static std::optional<EntityId> parse(std::string_view hex); // inverse of str()
};

/// A value that points at another entity: a C++ component field, or a script's entity arg. Stored as
/// its EntityId, so it survives saves, undo and Play; Scene::find(ref.id) gets the entity. Inside a
/// prefab (or a paste), references to the copied entities are re-pointed at the copies.
struct EntityRef {
    EntityId id;
    [[nodiscard]] explicit operator bool() const noexcept { return static_cast<bool>(id); }
    friend bool operator==(EntityRef, EntityRef) = default;
};

} // namespace eng
