#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <type_traits>

#include <raylib.h>

#include "engine/scene/Components.hpp"

namespace eng {

/// A component field that points at another entity. Stored as its EntityId, so it survives saves,
/// undo and Play; Scene::find(ref.id) gets the entity. Inside a prefab, references to the prefab's
/// own entities are re-pointed at each instance's copies.
struct EntityRef {
    EntityId id;
    [[nodiscard]] explicit operator bool() const noexcept { return static_cast<bool>(id); }
    friend bool operator==(EntityRef, EntityRef) = default;
};

/// How a field shows in the Inspector. All optional: `f("speed", speed, {.min = 0, .max = 20, .tip = "m/s"})`.
struct FieldInfo {
    float min = 0, max = 0;                 ///< a slider when max > min
    float speed = 0;                        ///< drag speed (0 = a sensible default)
    const char* tip = nullptr;              ///< tooltip
    std::span<const char* const> names {};  ///< for enums: the value names, in order ("walk", "run")
};

/// Visits a component's fields. A game component lists them once:
///
///     struct Health {
///         static constexpr const char* kName = "Health";
///         float hp = 100;
///         EntityRef lastAttacker;
///         void fields(eng::Fields& f) { f("hp", hp, {.min = 0, .max = 100}); f("lastAttacker", lastAttacker); }
///     };
///     ENGINE_COMPONENT(Health);
///
/// and the engine uses that list to save and load it, draw it in the Inspector, let scripts read and
/// write it (me.readField("Health", "hp")) and, later, to send it over the network. Visitors override
/// only the types they handle (add `using Fields::field;`); the rest are skipped.
class Fields {
public:
    virtual ~Fields() = default;
    virtual void field(const char* /*name*/, bool& /*v*/, const FieldInfo& /*info*/) {}
    virtual void field(const char*, int32_t&, const FieldInfo&) {}
    virtual void field(const char*, float&, const FieldInfo&) {}
    virtual void field(const char*, std::string&, const FieldInfo&) {}
    virtual void field(const char*, Vector2&, const FieldInfo&) {}
    virtual void field(const char*, Vector3&, const FieldInfo&) {}
    virtual void field(const char*, Color&, const FieldInfo&) {}
    virtual void field(const char*, EntityRef&, const FieldInfo&) {}

    /// The call components make. Enums go through int32 (give `.names` to save them by name).
    template <class T>
    void operator()(const char* name, T& v, const FieldInfo& info = {}) {
        if constexpr (std::is_enum_v<T>) {
            auto i = static_cast<int32_t>(v);
            field(name, i, info);
            v = static_cast<T>(i);
        } else {
            field(name, v, info);
        }
    }
};

} // namespace eng
