#pragma once
#include <engine/core/Layer.hpp>

class EditorLayer final : public eng::Layer {
public:
    void onImGui() override;

private:
    bool showDemo_ = false;
    bool showStats_ = true;
};
