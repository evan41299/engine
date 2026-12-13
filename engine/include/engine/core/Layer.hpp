#pragma once

namespace eng {

class Application;

/// Game, editor and tools are layers pushed onto the Application.
class Layer {
public:
    virtual ~Layer() = default;
    virtual void onAttach(Application&) {}
    virtual void onDetach() {}
    virtual void onFixedUpdate(float /*dt*/) {}  // fixed rate (physics)
    virtual void onUpdate(float /*dt*/) {}       // once per frame
    virtual void onRender(float /*alpha*/) {}    // alpha = progress between fixed steps [0,1)
    virtual void onBeforeImGui() {}              // before ImGui's NewFrame: the place to load .ini layouts
    virtual void onImGui() {}
};

} // namespace eng
