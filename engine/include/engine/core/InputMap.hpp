#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/// What a game's actions are bound to: data, kept in project.json, editable without touching code.
namespace eng {

/// One physical control. Gamepad sticks are split into half-axes ("pad_lx-" = left stick pushed
/// left), so every control gives a strength of 0..1 and an action is simply its strongest control.
struct Control {
    enum class Kind : uint8_t { Key, Mouse, PadButton, PadAxisPos, PadAxisNeg };
    Kind kind = Kind::Key;
    uint16_t code = 0; // raylib KeyboardKey / MouseButton / GamepadButton / GamepadAxis

    friend bool operator==(Control, Control) = default;
};

/// "space", "a", "f5", "mouse1", "pad_a", "pad_lx-", "pad_rt"... (case doesn't matter).
[[nodiscard]] std::optional<Control> parseControl(std::string_view name);
/// The name parseControl reads back.
[[nodiscard]] std::string controlName(Control c);
/// Every control name, for pickers and error messages.
[[nodiscard]] std::span<const std::string_view> controlNames();

struct InputAction {
    std::string name; // lower case: lookups ignore case, like Swag
    std::vector<Control> controls;

    friend bool operator==(const InputAction&, const InputAction&) = default;
};

/// Named actions, sorted by name (bind() keeps them so).
struct InputMap {
    std::vector<InputAction> actions;

    [[nodiscard]] InputAction* find(std::string_view name);
    [[nodiscard]] const InputAction* find(std::string_view name) const;
    /// Adds `c` to the action (creating it); false if it was already bound there.
    bool bind(std::string_view action, Control c);
    friend bool operator==(const InputMap&, const InputMap&) = default;
};

/// "Forward" -> "forward": the form action names are stored and looked up in.
[[nodiscard]] std::string actionName(std::string_view name);

} // namespace eng
