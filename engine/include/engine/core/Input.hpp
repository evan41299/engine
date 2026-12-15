#pragma once
#include <array>
#include <bitset>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <entt/core/hashed_string.hpp>
#include <raylib.h>

#include "engine/core/InputMap.hpp"

namespace eng {

/// One fixed step's input: everything the simulation may read, and nothing else. Steps never read
/// devices directly, so a replay or a network layer can record these (Input::takeStep) and feed
/// them back in (Input::setStep), and two machines given the same frames see the same game.
struct InputFrame {
    static constexpr int kKeys = 512, kMouse = 8, kPadButtons = 32, kPadAxes = 6;
    static constexpr int kButtons = kKeys + kMouse + kPadButtons;

    std::bitset<kButtons> down;     ///< held at the step
    std::bitset<kButtons> pressed;  ///< went down since the previous step (taps shorter than a step count)
    std::bitset<kButtons> released; ///< went up since the previous step
    std::array<float, kPadAxes> axes{};     ///< gamepad 0, after the dead zone: sticks -1..1, triggers 0..1
    std::array<float, kPadAxes> prevAxes{}; ///< the same at the previous step: half-axes "press" when crossing 0.5
    Vector2 mouseDelta{};                   ///< pixels moved since the previous step
};

/// Action-mapped input. Bindings are data (InputMap, from project.json). The frame side samples the
/// devices once per frame; the step side hands each fixed step one InputFrame, and every query reads
/// that frame, so code at the fixed rate never misses or double-counts a tap.
class Input {
public:
    using Action = entt::id_type; ///< hashed lower-case action name

    // ---- bindings ----
    /// The project's bindings (also drops anything bind() added at runtime).
    void setMap(InputMap map);
    [[nodiscard]] const InputMap& map() const noexcept { return map_; }
    /// Adds a binding for this run (scripts' input.bind); false if it was already there.
    bool bind(std::string_view action, Control c);

    // ---- frame side (Application) ----
    /// While the UI has focus the game sees no input.
    void setBlocked(bool blocked) noexcept { blocked_ = blocked; }
    [[nodiscard]] bool blocked() const noexcept { return blocked_; }
    /// Once per frame: samples keyboard, mouse and gamepad 0 and gathers presses, releases and mouse
    /// movement for the next step.
    void update();

    // ---- step side (whoever runs at the fixed rate) ----
    /// What happened since the last step (resets the gathering). Record it to replay or send it.
    [[nodiscard]] InputFrame takeStep();
    /// The frame this step's queries read: takeStep()'s, a recorded one or one from the network.
    void setStep(const InputFrame& frame) noexcept { step_ = frame; }
    void beginStep() { setStep(takeStep()); }
    [[nodiscard]] const InputFrame& step() const noexcept { return step_; }

    // ---- queries: this step ----
    /// 0..1: the strongest of the action's controls (a key is 0 or 1, a stick half-axis or trigger in between).
    [[nodiscard]] float value(std::string_view action) const { return value(id(action)); }
    [[nodiscard]] bool down(std::string_view action) const { return down(id(action)); }
    [[nodiscard]] bool pressed(std::string_view action) const { return pressed(id(action)); }
    [[nodiscard]] bool released(std::string_view action) const { return released(id(action)); }
    [[nodiscard]] float value(Action a) const;
    [[nodiscard]] bool down(Action a) const { return value(a) >= kThreshold; }
    [[nodiscard]] bool pressed(Action a) const;
    [[nodiscard]] bool released(Action a) const;
    /// One control, no binding needed (scripts' input.key).
    [[nodiscard]] float value(Control c) const;
    [[nodiscard]] bool down(Control c) const { return value(c) >= kThreshold; }

    [[nodiscard]] static Action id(std::string_view action);
    static constexpr float kThreshold = 0.5f; ///< an analog control counts as held from half way
    static constexpr float kDeadZone = 0.2f;  ///< stick travel ignored around the centre

private:
    void rebuild();
    [[nodiscard]] const std::vector<Control>* controls(Action a) const;

    InputMap map_;
    std::unordered_map<Action, std::vector<Control>> byId_;
    bool blocked_ = false;
    std::bitset<InputFrame::kButtons> prevDown_; // last frame's raw state: pressed/released are its edges
    InputFrame gathering_;                       // since the last step
    InputFrame step_;                            // what this step sees
};

} // namespace eng
