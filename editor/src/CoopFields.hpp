#pragma once
// The tweak card's rows for a game (C++) component, from its fields(): typed (ranges, enum names, entity
// refs, "call:" pickers) and with lists (add / remove an element), edited in place on the component.
#include <vector>

#include "CoopCard.hpp"

namespace eng::game {
struct ComponentType;
}

namespace editor::coopfields {

void rows(eng::Scene& scene, entt::entity e, const eng::game::ComponentType& type, const CoopCard::Calls& calls, std::vector<CoopCard::Row>& out);

struct Edit {
    enum class Op { Value, Add, Remove, Set } op = Op::Value;
    float a = 0.0f; // the stick this frame (already scaled by dt and the boost)
    int step = 0;
    bool press = false;
    float* carry = nullptr; // integers: the stick's fraction so far
    eng::EntityRef ref{};   // Set
    int choose = -1;        // a choice row: set it to choice `choose`
};
/// Applies `edit` to the field `row` is about. True if something changed.
bool edit(eng::Scene& scene, entt::entity e, const eng::game::ComponentType& type, const CoopCard::Row& row, const CoopCard::Calls& calls, const Edit& edit);

} // namespace editor::coopfields
