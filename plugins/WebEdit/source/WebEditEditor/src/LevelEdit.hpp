#pragma once
// Web Edit's level side: the hierarchy and an entity's components for the page, and edits to them as a
// co-op player makes them (their own undo, hands off what a controller holds). Main thread only.
//
//   tree                       {entities: [{id, name, parent, depth, held}]}: depth first, as the Hierarchy
//   entity  id                 {id, name, components: {Name: json}, order, addable, choices, held, undo,
//   redo} set     id component path value done   one value (a dotted path in the component's JSON); a drag's
//                              changes are one undo step: it ends with done, or after a pause
//   add / remove  id component
//   undo / redo                theirs only
//
// Every action takes "name": who's asking (their undo history).
#include <engine/scene/EntityId.hpp>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

struct EditorContext;

namespace webedit {

class LevelEdit {
  public:
    [[nodiscard]] nlohmann::json handle(EditorContext& ctx, const std::string& action,
                                        const nlohmann::json& args);
    /// Every frame: drags that paused long enough become undo steps.
    void tick(EditorContext& ctx, double now);
    static constexpr int kFirstMember = 100; // co-op pads are 0-3
    static constexpr double kPause = 1.2;    // seconds without a change: the drag is over

  private:
    struct Pending {
        int member = 0;
        eng::EntityId id;
        std::string before, label;
        double last = 0.0;
    };
    int member(const std::string& name);
    void finish(EditorContext& ctx, int member); // their open drag, if any, becomes a step
    [[nodiscard]] nlohmann::json entity(EditorContext& ctx, eng::EntityId id, int member) const;
    [[nodiscard]] const nlohmann::json& scripts(EditorContext& ctx) const; // the project's .swag files (for Script.path), cached 10 s

    std::map<std::string, int> members_;
    std::vector<Pending> pending_;
    double now_ = 0.0;
    mutable nlohmann::json scripts_;
    mutable double scriptsAt_ = -100.0;
};

} // namespace webedit
