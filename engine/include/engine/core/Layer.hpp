#pragma once

namespace eng {

class Application;

/// Game, editor and tools are layers pushed onto the Application.
///
/// The simulation rule: game state (anything a save, a replay or another player must agree on)
/// changes only in onFixedUpdate, and reads input only from Input::step() (call Input::beginStep()
/// first if this layer owns the tick). onUpdate and onRender may read game state but only change
/// what's on screen: cameras, effects, UI. Then a step's result depends on its InputFrame alone,
/// not on how frames fell, which is what replays, rollback and lockstep networking need.
class Layer {
public:
    virtual ~Layer() = default;
    virtual void onAttach(Application&) {}
    virtual void onDetach() {}
    virtual void onFixedUpdate(float /*dt*/) {}  // fixed rate: the simulation (physics, scripts, game state)
    virtual void onUpdate(float /*dt*/) {}       // once per frame: presentation only
    virtual void onRender(float /*alpha*/) {}    // alpha = progress between fixed steps [0,1): interpolate, don't simulate
    virtual void onBeforeImGui() {}              // before ImGui's NewFrame: the place to load .ini layouts
    virtual void onImGui() {}
    /// May the UI be rebuilt less often while nobody touches anything (Application::setUiIdleRate)? No
    /// while something in it animates on its own (Play, a game's ImGui HUD).
    [[nodiscard]] virtual bool uiMayIdle() const { return true; }
};

} // namespace eng
