#pragma once
#include <string>
#include <vector>

#include <raylib.h>

struct EditorContext;

namespace eng {
class MaterialLibrary;
struct MaterialInstance;
struct MaterialProgram;
} // namespace eng

/// Unreal-style material instance editor: a live preview, the material's parameters as sliders,
/// checkboxes, colors and texture slots (grouped by @group), per-parameter reset, and the
/// material's compile errors. Edits apply immediately and save when you let go of a control.
class MaterialPanel {
public:
    MaterialPanel() = default;
    ~MaterialPanel();
    MaterialPanel(const MaterialPanel&) = delete;
    MaterialPanel& operator=(const MaterialPanel&) = delete;

    /// Show an instance (.mat.json) or a bare material (.material.glsl, read-only parameters).
    void open(std::string key);
    void draw(EditorContext& ctx, bool* visible);

private:
    void drawHeader(EditorContext& ctx, eng::MaterialInstance& inst, const eng::MaterialProgram& prog);
    void drawPreview(EditorContext& ctx);
    void drawParams(EditorContext& ctx, eng::MaterialInstance& inst, const eng::MaterialProgram& prog);
    void drawGI(EditorContext& ctx, eng::MaterialInstance& inst);
    const std::vector<std::string>& materials(EditorContext& ctx);

    std::string key_;
    bool focus_ = false;
    RenderTexture2D preview_{};
    int previewShape_ = 0; // sphere, cube, plane
    float yaw_ = 0.6f, pitch_ = 0.35f;
    std::vector<std::string> materialList_;
    double listedAt_ = -10.0;
};
