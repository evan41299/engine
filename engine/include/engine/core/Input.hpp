#pragma once
#include <array>
#include <bitset>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include <entt/core/hashed_string.hpp>
#include <raylib.h>

#include "engine/core/InputMap.hpp"
#include "engine/core/Players.hpp"

namespace eng {

/// One player's input for one fixed step: everything the simulation may read about that player,
/// and nothing else. Steps never read devices directly, so a replay or a network layer can record
/// these (Input::takeStep) and feed them back in (Input::setStep), e.g. a remote player's frames.
struct InputFrame {
    static constexpr int kKeys = 512, kMouse = 8, kPadButtons = 32, kPadAxes = 6;
    static constexpr int kButtons = kKeys + kMouse + kPadButtons;

    std::bitset<kButtons> down;     ///< held at the step
    std::bitset<kButtons> pressed;  ///< went down since the previous step (taps shorter than a step count)
    std::bitset<kButtons> released; ///< went up since the previous step
    std::array<float, kPadAxes> axes{};     ///< the player's gamepad(s), after the dead zone: sticks -1..1, triggers 0..1
    std::array<float, kPadAxes> prevAxes{}; ///< the same at the previous step: half-axes "press" when crossing 0.5
    Vector2 mouseDelta{};                   ///< pixels moved since the previous step (players with the mouse)
};

/// Which devices drive a player.
struct PlayerDevices {
    bool keyboardMouse = false;
    uint8_t gamepads = 0; ///< bit i = gamepad i
    friend bool operator==(PlayerDevices, PlayerDevices) = default;
};

/// Every device, sampled once per frame (Input::update). Pure data, so tests and tools can drive
/// Input::process without hardware.
struct DeviceState {
    static constexpr int kGamepads = 4;
    std::bitset<InputFrame::kKeys + InputFrame::kMouse> keysMouse;
    Vector2 mouseDelta{};
    uint8_t connected = 0; ///< bit i: gamepad i is plugged in
    std::array<std::bitset<InputFrame::kPadButtons>, kGamepads> padButtons{};
    std::array<std::array<float, InputFrame::kPadAxes>, kGamepads> padAxes{}; ///< after dead zone / trigger remap
};

/// Action-mapped input for up to kMaxPlayers local players. Bindings are data (InputMap, from
/// project.json) shared by every player; each player has their own devices and their own InputFrame
/// per step. Every query reads a step's frame, so code at the fixed rate never misses or
/// double-counts a tap. Queries take the player (default: player one); kAnyPlayer reads everyone's
/// input at once (any player pressing "start" presses it).
class Input {
public:
    using Action = entt::id_type; ///< hashed lower-case action name

    // ---- bindings ----
    /// The project's bindings (also drops anything bind() added at runtime).
    void setMap(InputMap map);
    [[nodiscard]] const InputMap& map() const noexcept { return map_; }
    /// Adds a binding for this run (scripts' input.bind); false if it was already there.
    bool bind(std::string_view action, Control c);

    // ---- players and devices ----
    /// How many local players (1..kMaxPlayers), numbered from 0. Devices are then assigned
    /// automatically, and reassigned as gamepads are plugged in or out (autoAssign), until
    /// setDevices takes over.
    void setPlayers(int count);
    /// Players playing now. After someone leaves the numbers don't move up: player 3 stays player 3
    /// with a gap at 2 (the next to join fills it), so players() can be less than slots().
    [[nodiscard]] int players() const noexcept;
    [[nodiscard]] int slots() const noexcept { return players_; } ///< one past the highest player number playing
    [[nodiscard]] bool playing(PlayerId player) const noexcept { return player < kMaxPlayers && (active_ >> player & 1u); }
    [[nodiscard]] uint8_t playingMask() const noexcept { return active_; } ///< bit p: player p is playing
    /// Gives a player these devices, and stops automatic assignment (autoDevices() resumes it).
    void setDevices(PlayerId player, PlayerDevices devices);
    void autoDevices();
    [[nodiscard]] PlayerDevices devices(PlayerId player) const { return player < kMaxPlayers ? devices_[player] : PlayerDevices{}; }
    [[nodiscard]] int gamepadsConnected() const noexcept;

    /// Joining: while there are fewer than `upTo` players, a device nobody has pressing a join
    /// control adds a player with that device (the "join" action's keys and pad buttons if the
    /// project binds one, else Enter and a pad's Start, A or X). A pad shared with a player who has
    /// other devices too (player one's keyboard) joins as well and moves to the new player, until that
    /// player plays with it: then it's theirs. 0 or 1: no joining.
    void setJoining(int upTo) noexcept { joinUpTo_ = upTo; }
    [[nodiscard]] int joiningUpTo() const noexcept { return joinUpTo_; }
    /// Players who joined since the last call (the game tick spawns them).
    [[nodiscard]] std::vector<PlayerId> takeJoins() { return std::exchange(joins_, {}); }
    /// Leaving (drop out): a player pressing a leave control (the "leave" action's keys and pad
    /// buttons if the project binds one, else Backspace and a pad's Back / Select) stops playing and
    /// frees their devices. The last player can't leave.
    void setLeaving(bool on) noexcept { leaving_ = on; }
    [[nodiscard]] bool leavingAllowed() const noexcept { return leaving_; }
    /// Takes a player out (false: not playing, or the last one). Their number is free for the next join.
    bool removePlayer(PlayerId player);
    /// Adds a player with these devices now, whatever setJoining allows (tools). Their number, or -1 (full).
    int addPlayerNow(PlayerDevices devices);
    /// Players who left since the last call (the game tick removes their characters).
    [[nodiscard]] std::vector<PlayerId> takeLeaves() { return std::exchange(leaves_, {}); }

    /// One player: keyboard, mouse and every gamepad. Several: player one has the keyboard and mouse;
    /// with a gamepad for everyone, player n gets gamepad n (player one keeps the keyboard too),
    /// otherwise players two and up get the gamepads in order.
    [[nodiscard]] static std::array<PlayerDevices, kMaxPlayers> autoAssign(int players, uint8_t connected);
    /// A player's held buttons and axes from the devices they own (several gamepads: any button, strongest axis).
    static void merge(const DeviceState& state, PlayerDevices devices, std::bitset<InputFrame::kButtons>& down,
                      std::array<float, InputFrame::kPadAxes>& axes);

    // ---- frame side (Application) ----
    /// While the UI has keyboard & mouse the game doesn't see them (gamepads never drive the UI: they always reach the game).
    void setBlocked(bool blocked) noexcept { blocked_ = blocked; }
    /// update() logs every gamepad button and every stick / trigger crossing half way (to test a pad).
    void setLogGamepads(bool on) noexcept { logPads_ = on; }
    /// The game gets no gamepad input (the editor has the pads: editing while playing).
    void setGamepadsBlocked(bool on) noexcept { padsBlocked_ = on; }
    [[nodiscard]] bool logGamepads() const noexcept { return logPads_; }
    [[nodiscard]] bool blocked() const noexcept { return blocked_; }
    /// Once per frame: samples every device and gathers each player's presses, releases and mouse
    /// movement for the next step (= process(sample())).
    void update();
    [[nodiscard]] static DeviceState sample();
    void process(const DeviceState& state);

    // ---- step side (whoever runs the game tick) ----
    /// A player's input since the last step (resets their gathering). Record it to replay or send it.
    [[nodiscard]] InputFrame takeStep(PlayerId player = 0);
    /// The frame this step's queries read for a player: takeStep()'s, a recorded one or a remote one.
    void setStep(const InputFrame& frame, PlayerId player = 0);
    /// Every player: setStep(takeStep(p), p).
    void beginStep();
    [[nodiscard]] const InputFrame& step(PlayerId player = 0) const;

    // ---- queries: this step, one player ----
    /// 0..1: the strongest of the action's controls (a key is 0 or 1, a stick half-axis or trigger in between).
    [[nodiscard]] float value(std::string_view action, PlayerId p = 0) const { return value(id(action), p); }
    [[nodiscard]] bool down(std::string_view action, PlayerId p = 0) const { return down(id(action), p); }
    [[nodiscard]] bool pressed(std::string_view action, PlayerId p = 0) const { return pressed(id(action), p); }
    [[nodiscard]] bool released(std::string_view action, PlayerId p = 0) const { return released(id(action), p); }
    [[nodiscard]] float value(Action a, PlayerId p = 0) const;
    [[nodiscard]] bool down(Action a, PlayerId p = 0) const { return value(a, p) >= kThreshold; }
    [[nodiscard]] bool pressed(Action a, PlayerId p = 0) const;
    [[nodiscard]] bool released(Action a, PlayerId p = 0) const;
    /// One control, no binding needed (scripts' input.key).
    [[nodiscard]] float value(Control c, PlayerId p = 0) const;
    [[nodiscard]] bool down(Control c, PlayerId p = 0) const { return value(c, p) >= kThreshold; }

    [[nodiscard]] static Action id(std::string_view action);
    static constexpr float kThreshold = 0.5f; ///< an analog control counts as held from half way
    static constexpr float kDeadZone = 0.2f;  ///< stick travel ignored around the centre

private:
    void rebuild();
    void rebuildShared();
    void detectJoins(const DeviceState& state);
    bool addPlayer(const DeviceState& state, PlayerDevices devices);
    [[nodiscard]] std::pair<std::vector<int>, std::vector<int>> keysAndButtons(std::string_view action, std::vector<int> keys, std::vector<int> buttons) const;
    [[nodiscard]] const std::vector<Control>* controls(Action a) const;

    InputMap map_;
    std::unordered_map<Action, std::vector<Control>> byId_;
    bool blocked_ = false;
    bool logPads_ = false;
    bool padsBlocked_ = false;
    int players_ = 1;
    bool autoDevices_ = true;
    uint8_t connected_ = 0;
    std::array<PlayerDevices, kMaxPlayers> devices_ = autoAssign(1, 0);
    std::array<std::bitset<InputFrame::kButtons>, kMaxPlayers> prevDown_{}; // last frame: pressed/released are its edges
    std::array<InputFrame, kMaxPlayers> gathering_{};                       // since each player's last step
    std::array<InputFrame, kMaxPlayers> step_{};                            // what each player's step sees
    InputFrame shared_;                                                     // every player at once (kAnyPlayer)
    int joinUpTo_ = 0;
    std::vector<PlayerId> joins_;
    uint8_t active_ = 1; // bit p: player p is playing (players_ is one past the highest)
    bool leaving_ = false;
    std::vector<PlayerId> leaves_;
    DeviceState prev_; // last frame's devices: joins happen on a press, not while held
    uint8_t claimed_ = 0; // pads used since setPlayers: a join press on one shared with the keyboard player no longer splits it off
};

} // namespace eng
