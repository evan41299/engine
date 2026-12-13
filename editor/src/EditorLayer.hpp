#pragma once
#include <filesystem>
#include <memory>
#include <string>

#include <engine/core/Layer.hpp>
#include <engine/render/SceneRenderer.hpp>
#include <engine/scene/Scene.hpp>

#include "EditorCamera.hpp"

namespace eng { class Application; }

class EditorLayer final : public eng::Layer {
public:
    void onAttach(eng::Application& app) override;
    void onDetach() override;
    void onFixedUpdate(float dt) override;
    void onUpdate(float dt) override;
    void onRender(float alpha) override;
    void onImGui() override;

private:
    void buildDefaultScene();
    void play();
    void stop();
    void save();

    void drawToolbar();
    void drawViewport();
    void drawStats();

    eng::Application* app_ = nullptr;
    std::unique_ptr<eng::Scene> scene_;
    std::unique_ptr<eng::SceneRenderer> renderer_;
    EditorCamera camera_;

    RenderTexture2D viewport_{};
    int viewportW_ = 0, viewportH_ = 0;
    bool viewportHovered_ = false;

    entt::entity selected_ = entt::null;
    std::string snapshot_; // scene state captured on Play, restored on Stop
    std::filesystem::path scenePath_;
    uint32_t drawCalls_ = 0;
};
