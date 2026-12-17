#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include <entt/entity/entity.hpp>
#include <engine/render/Lighting.hpp>
#include <raylib.h>

#include "EditorCamera.hpp"
#include "ViewportTools.hpp"

namespace eng {
class AssetManager;
class AudioEngine;
class Input;
class MaterialLibrary;
class Scene;
class SceneRenderer;
class ScriptSystem;
} // namespace eng
struct EditorContext;
class EditActions;

/// Edits a prefab in its own mini scene: a tree of its entities, a 3D viewport with its own
/// camera and gizmo, and an inspector, with separate undo. The viewport renders only while the
/// window is focused or hovered (otherwise it shows the last frame), so an open prefab costs
/// nothing while you work elsewhere. Ctrl+S saves the prefab while this window is focused.
class PrefabEditor {
public:
    /// Same illumination as the level, with shadow maps capped small (it's a preview).
    void setLighting(eng::LightingSettings lighting);
    /// `allowInput` lets keys reach the camera while the viewport is hovered (Application::allowInputThroughUi).
    PrefabEditor(eng::AssetManager& assets, eng::MaterialLibrary& materials, eng::Input& input, eng::AudioEngine& audio,
                 std::function<void()> allowInput);
    ~PrefabEditor();
    PrefabEditor(const PrefabEditor&) = delete;
    PrefabEditor& operator=(const PrefabEditor&) = delete;

    /// Opens a .prefab.json (asks first if the current one has unsaved changes).
    void open(const std::filesystem::path& file);
    /// Forgets the prefab without asking (project switch, after the editor's own guard).
    void close();
    bool save();

    /// `main` lends its callbacks (open code, edit material, open prefab) to the prefab's context.
    void draw(EditorContext& main, bool* visible);

    [[nodiscard]] bool focused() const noexcept { return focused_; }
    [[nodiscard]] bool hasUnsaved() const;
    [[nodiscard]] bool isOpen() const noexcept { return scene_ != nullptr; }

private:
    void load(const std::filesystem::path& file);
    void drawToolbar();
    void drawViewport();
    void render();
    void shortcuts();
    entt::entity root();
    void prompt();

    eng::AssetManager& assets_;
    eng::MaterialLibrary& materials_;
    eng::Input& input_;
    eng::AudioEngine& audio_;
    std::function<void()> allowInput_;
    std::unique_ptr<eng::Scene> scene_;
    std::unique_ptr<eng::ScriptSystem> scripts_;
    std::unique_ptr<EditorContext> ctx_;
    std::unique_ptr<EditActions> actions_;
    std::unique_ptr<eng::SceneRenderer> renderer_;
    eng::LightingSettings lighting_;
    std::filesystem::path file_, pending_;
    entt::entity root_ = entt::null;
    std::string status_;

    RenderTexture2D target_{};
    EditorCamera camera_;
    int width_ = 0, height_ = 0;
    int gizmoOp_ = 0;
    viewport::Picker picker_;
    bool gizmoHot_ = false, boxSelecting_ = false;
    bool focused_ = false, hovered_ = false, needsFrame_ = true, askSwitch_ = false;
};
