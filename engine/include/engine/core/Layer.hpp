#pragma once

namespace eng {

class Application;

// Game, editor and tools are all layers pushed onto the Application.
class Layer {
public:
    virtual ~Layer() = default;
    virtual void onAttach(Application&) {}
    virtual void onDetach() {}
    virtual void onFixedUpdate(float /*dt*/) {} // physics rate
    virtual void onUpdate(float /*dt*/) {}      // frame rate
    virtual void onRender() {}
    virtual void onImGui() {}
};

} // namespace eng
