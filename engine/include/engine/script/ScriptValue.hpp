#pragma once
#include <cstdint>
#include <string>
#include <variant>

#include <raylib.h>

#include "engine/scene/EntityId.hpp"

namespace eng {

/// A value for a script `arg`: Swag's bool, int, float, string or color, or an entity (`arg Door door`).
using ScriptValue = std::variant<bool, int64_t, double, std::string, Color, EntityRef>;

/// One `arg` of a script, as the inspector shows it:
///     arg speed = 6.0        // @range(0,20) How fast the player runs
/// `@range(min,max)` makes a slider, `@label(Text)` renames it; the rest of the comment is the tooltip.
struct ScriptArgInfo {
    std::string name;
    ScriptValue value; // the default written in the script (its type is the arg's type)
    std::string entityType; // an entity arg's type: "Door" (entities running door.swag), or "Entity" (any)
    std::string label;
    std::string tooltip;
    float min = 0, max = 0;
    [[nodiscard]] bool hasRange() const noexcept { return max > min; }
};

} // namespace eng
