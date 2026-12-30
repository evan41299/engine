#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

#include <raylib.h>

#include "engine/scene/Components.hpp"

namespace eng {

// EntityRef (a field that points at another entity) is in engine/scene/EntityId.hpp.

/// How a field shows in the Inspector. All optional: `f("speed", speed, {.min = 0, .max = 20, .tip = "m/s"})`.
struct FieldInfo {
    float min = 0, max = 0;                 ///< a slider when max > min
    float speed = 0;                        ///< drag speed (0 = a sensible default)
    const char* tip = nullptr;              ///< tooltip
    std::span<const char* const> names {};  ///< for enums: the value names, in order ("walk", "run")
    const char* hint = nullptr;             ///< a string's special editor: "call:<ref field>" picks a function of that entity;
                                            ///< "asset:<.ending>" picks a project file whose name ends so (browse to, drag in)
};

class Fields;

/// A list field, type-erased (Fields::list): a std::vector of structs that have fields() themselves.
struct ListAccess {
    size_t (*size)(const void* list);
    void* (*at)(void* list, size_t i);
    void (*resize)(void* list, size_t n);
    void (*erase)(void* list, size_t i);
    void (*fields)(void* element, Fields& f);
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
    /// A list of structs. The default visits every element's fields (so a visitor that only cares about
    /// one type, like the reference remapper, reaches into lists for free).
    virtual void list(const char* /*name*/, void* v, const ListAccess& a, const FieldInfo& /*info*/) {
        for (size_t i = 0, n = a.size(v); i < n; ++i) a.fields(a.at(v, i), *this);
    }

    /// The call components make. Enums go through int32 (give `.names` to save them by name).
    template <class T>
    void operator()(const char* name, T& v, const FieldInfo& info = {}) {
        if constexpr (requires(T& t) { t.begin()->fields(*this); t.resize(0); }) { // std::vector<Struct>: a list
            using E = typename T::value_type;
            static constexpr ListAccess access{
                [](const void* l) { return static_cast<const T*>(l)->size(); },
                [](void* l, size_t i) -> void* { return &(*static_cast<T*>(l))[i]; },
                [](void* l, size_t n) { static_cast<T*>(l)->resize(n); },
                [](void* l, size_t i) { static_cast<T*>(l)->erase(static_cast<T*>(l)->begin() + static_cast<std::ptrdiff_t>(i)); },
                [](void* e, Fields& f) { static_cast<E*>(e)->fields(f); }};
            list(name, &v, access, info);
        } else if constexpr (std::is_enum_v<T>) {
            auto i = static_cast<int32_t>(v);
            field(name, i, info);
            v = static_cast<T>(i);
        } else {
            field(name, v, info);
        }
    }
};

} // namespace eng
