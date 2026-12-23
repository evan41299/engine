#pragma once
#include <set>
#include <string>
#include <vector>

#include <entt/entity/entity.hpp>
#include <nlohmann/json.hpp>

#include <engine/scene/EntityId.hpp>

namespace eng {
class Scene;
class ScriptSystem;
}

namespace editor {

/// The co-op "tweak card": one entity's components and their settings, edited with a controller
/// (Y on something). Works from each component's saved JSON, so every component, the engine's and
/// the game's C++ ones, shows up without UI code of its own: numbers adjust with the stick (faster the
/// longer it's held), toggles and choices (enum names) flip with A, the D-pad steps. Rotation shows as
/// degrees; a Script shows its script's `arg`s; "Add component" lists what it doesn't have yet.
class CoopCard {
public:
    struct Row {
        enum class Kind { Component, Number, Integer, Toggle, Choice, Text, Angle, AddMenu, Add, Delete };
        Kind kind = Kind::Text;
        std::string label;     // "position y", "Light"
        std::string component; // its component
        nlohmann::json::json_pointer path; // the value in componentsJson (Angle: the rotation)
        int axis = 0;          // Angle: 0 pitch, 1 yaw, 2 roll
        std::vector<std::string> choices;
        std::string value;     // as shown
        int depth = 0;
        std::string arg;       // a script arg's name (Script rows)
        int channel = -1;      // a color arg's r, g, b, a
    };
    struct Input {
        int move = 0;        // D-pad up / down: -1 / +1
        int step = 0;        // D-pad left / right: a step down / up
        float adjust = 0.0f; // the stick, -1..1: numbers change while it's held
        bool press = false;  // A: open / close a component, flip a toggle, next choice, add, delete
        bool back = false;   // B: out of the add list, else close
        float dt = 0.0f;
    };
    enum class Outcome { None, Changed, Delete, Close };

    void open(eng::Scene& scene, entt::entity e, eng::ScriptSystem* scripts = nullptr); // scripts: Script args
    void close() noexcept { open_ = false; }
    [[nodiscard]] bool isOpen() const noexcept { return open_; }
    [[nodiscard]] eng::EntityId id() const noexcept { return id_; }
    [[nodiscard]] const std::string& before() const noexcept { return before_; } // the entity as it was when opened (undo)
    [[nodiscard]] const std::string& title() const noexcept { return title_; }
    [[nodiscard]] int cursor() const noexcept { return adding_ ? addCursor_ : cursor_; }
    [[nodiscard]] bool adding() const noexcept { return adding_; }

    /// The rows as the entity is now (it may be moving: Simulate).
    [[nodiscard]] std::vector<Row> rows(eng::Scene& scene) const;
    Outcome update(eng::Scene& scene, const Input& in);

    /// Components that can be added, by name, and whether `e` has each.
    struct Addable {
        std::string name;
        bool (*has)(eng::Scene&, entt::entity, const std::string&);
        void (*add)(eng::Scene&, entt::entity, const std::string&);
    };
    [[nodiscard]] static std::vector<Addable> addables();

    /// Enum names for a field: the engine's own components and game components' FieldInfo::names.
    [[nodiscard]] static std::vector<std::string> choicesFor(eng::Scene& scene, entt::entity e, const std::string& component, const std::string& key);

private:
    bool open_ = false;
    eng::EntityId id_;
    std::string before_, title_;
    std::set<std::string> expanded_;
    int cursor_ = 0, addCursor_ = 0;
    bool adding_ = false;
    float carry_ = 0.0f; // integers: the stick's fraction so far
    float held_ = 0.0f;  // how long the stick has been held on this row: the faster it changes
    eng::ScriptSystem* scripts_ = nullptr;
    void scriptRows(eng::Scene& scene, entt::entity e, std::vector<Row>& out) const;
    bool editArg(eng::Scene& scene, entt::entity e, const Row& r, float a, int step, bool press);
};

} // namespace editor
