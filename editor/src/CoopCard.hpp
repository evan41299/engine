#pragma once
#include <set>
#include <string>
#include <vector>

#include <entt/entity/entity.hpp>
#include <nlohmann/json.hpp>

#include <engine/scene/EntityId.hpp>

namespace eng {
class Scene;
}

namespace editor {

/// The co-op "tweak card": one entity's components and their settings, edited with a controller
/// (Y on something). Works from each component's saved JSON, so every component, the engine's and
/// the game's C++ ones, shows up without UI code of its own: numbers adjust with the stick, toggles
/// and choices (enum names) flip with A, the D-pad steps. Rotation shows as degrees.
class CoopCard {
public:
    struct Row {
        enum class Kind { Component, Number, Integer, Toggle, Choice, Text, Angle, Delete };
        Kind kind = Kind::Text;
        std::string label;     // "position y", "Light"
        std::string component; // its component
        nlohmann::json::json_pointer path; // the value in componentsJson (Angle: the rotation)
        int axis = 0;          // Angle: 0 pitch, 1 yaw, 2 roll
        std::vector<std::string> choices;
        std::string value;     // as shown
        int depth = 0;
    };
    struct Input {
        int move = 0;        // D-pad up / down: -1 / +1
        int step = 0;        // D-pad left / right: a step down / up
        float adjust = 0.0f; // the stick, -1..1: numbers change while it's held
        bool press = false;  // A: open / close a component, flip a toggle, next choice, delete
        float dt = 0.0f;
    };
    enum class Outcome { None, Changed, Delete };

    void open(eng::Scene& scene, entt::entity e);
    void close() noexcept { open_ = false; }
    [[nodiscard]] bool isOpen() const noexcept { return open_; }
    [[nodiscard]] eng::EntityId id() const noexcept { return id_; }
    [[nodiscard]] const std::string& before() const noexcept { return before_; } // the entity as it was when opened (undo)
    [[nodiscard]] const std::string& title() const noexcept { return title_; }
    [[nodiscard]] int cursor() const noexcept { return cursor_; }

    /// The rows as the entity is now (it may be moving: Simulate).
    [[nodiscard]] std::vector<Row> rows(eng::Scene& scene) const;
    Outcome update(eng::Scene& scene, const Input& in);

    /// Enum names for a field: the engine's own components and game components' FieldInfo::names.
    [[nodiscard]] static std::vector<std::string> choicesFor(eng::Scene& scene, entt::entity e, const std::string& component, const std::string& key);

private:
    bool open_ = false;
    eng::EntityId id_;
    std::string before_, title_;
    std::set<std::string> expanded_;
    int cursor_ = 0;
    float carry_ = 0.0f; // integers: the stick's fraction so far
};

} // namespace editor
