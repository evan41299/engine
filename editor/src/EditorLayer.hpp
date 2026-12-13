#pragma once
#include <filesystem>
#include <memory>
#include <string>

#include <engine/core/Layer.hpp>
#include <engine/render/SceneRenderer.hpp>
#include <engine/scene/Scene.hpp>
#include <engine/script/ScriptSystem.hpp>

#include "EditorCamera.hpp"
#include "panels/Panels.hpp"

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
    void buildDemoScene();
    void play();
    void stop();
    void save();

    void drawToolbar();
    void drawViewport();
    void drawGizmo(Vector2 origin, Vector2 size);
    void pick(Vector2 local);
    void drawEditorHelpers();
    void drawStats();

    eng::Application* app_ = nullptr;
    std::unique_ptr<eng::Scene> scene_;
    std::unique_ptr<eng::ScriptSystem> scripts_;
    std::unique_ptr<EditorContext> ctx_;
    std::unique_ptr<eng::SceneRenderer> renderer_;

    EditorCamera camera_;
    Camera3D renderCam_{};      // what the viewport shows this frame (editor or game camera)
    bool useGameCamera_ = true; // during Play, look through the scene's primary camera
    bool gameCamActive_ = false;

    RenderTexture2D viewport_{};
    int viewportW_ = 0, viewportH_ = 0;
    bool viewportHovered_ = false;
    int gizmoOp_ = 0;           // ImGuizmo::OPERATION (kept as int: ImGuizmo stays out of this header)
    bool gizmoWorld_ = false;

    std::string snapshot_; // scene state captured on Play, restored on Stop
    std::filesystem::path scenePath_;
    uint32_t drawCalls_ = 0;
};
