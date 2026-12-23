#pragma once
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <entt/entity/entity.hpp>

#include <engine/scene/EntityId.hpp>

namespace eng {
class Scene;
}

namespace editor {

/// One entity (with everything under it) before and after an edit. "" = it wasn't there.
struct EntityEdit {
    eng::EntityId id, parent;
    std::string before, after;
};

/// What one person did in one go (put a crate down, moved it, changed its settings, deleted it).
struct EditStep {
    std::string label;
    std::vector<EntityEdit> edits;
    bool simulated = false; // made while the level ran (Simulate): Stop keeps it
};

/// Undo per person in co-op editing. The editor's own undo snapshots the whole level, so one person's
/// Ctrl+Z would take back everybody's work; here each step only holds the entities it touched, and
/// undo puts just those back. Edits made while simulating stick: Stop puts the level back as it was
/// and then replays them (`endSimulation`), as they were right after each edit (a crate you moved
/// that fell over afterwards comes back where you put it), and undo still takes them back.
class CoopHistory {
public:
    /// The entity's tree as it is now ("" for none): an EntityEdit's before / after.
    [[nodiscard]] static std::string capture(const eng::Scene& scene, entt::entity root);
    [[nodiscard]] static EntityEdit change(const eng::Scene& scene, entt::entity root, std::string before);
    /// Makes the entity (by id) as `state` says: replaces it, makes it, or removes it ("").
    static entt::entity apply(eng::Scene& scene, eng::EntityId id, eng::EntityId parent, const std::string& state);

    /// A step `member` just made (already in the scene). Steps that change nothing are dropped.
    void record(int member, EditStep step);
    /// Puts their last step back / does it again. Edits to entities `blocked` says no to (held by
    /// someone else) are left as they are and the step stays. Returns its label ("" for none).
    std::string undo(int member, eng::Scene& scene, const std::function<bool(eng::EntityId)>& blocked = {});
    std::string redo(int member, eng::Scene& scene, const std::function<bool(eng::EntityId)>& blocked = {});
    [[nodiscard]] size_t undoCount(int member) const;
    [[nodiscard]] size_t redoCount(int member) const;

    void beginSimulation();
    /// The level was just put back as it was before Simulate: everything done to it during it goes
    /// back on. Returns how many entity changes were replayed.
    int endSimulation(eng::Scene& restored);
    [[nodiscard]] bool simulating() const noexcept { return simulating_; }
    void clear();

private:
    struct Stacks {
        std::vector<std::shared_ptr<EditStep>> undo, redo;
    };
    struct Applied { // what happened to an entity while simulating, in order
        std::shared_ptr<EditStep> step;
        size_t index = 0;
        bool made = false; // the step being made (its before gets rebased), not an undo / redo
        std::string state;
    };
    std::string move(int member, eng::Scene& scene, bool undoing, const std::function<bool(eng::EntityId)>& blocked);
    void log(const std::shared_ptr<EditStep>& step, size_t index, bool made, const std::string& state);

    std::map<int, Stacks> members_;
    std::vector<Applied> journal_;
    bool simulating_ = false;
    static constexpr size_t kMaxSteps = 200;
};

} // namespace editor
