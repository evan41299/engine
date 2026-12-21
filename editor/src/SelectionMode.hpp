#pragma once
// Selection mode (Shift+1): the usual editor (pick, the gizmo, W/E move/rotate gizmos, Delete...), plus
// Blender's modal move (M here: G shows / hides the gizmo, Unreal's) and R (rotate) on the selection.
#include "EditorMode.hpp"
#include "TransformModal.hpp"

namespace editor {

class SelectionMode final : public EditorMode {
public:
    void exit(EditorContext& ctx) override;
    void frame(const ModeFrame& f) override;
    void drawWorld(EditorContext&, const Camera3D&) override { tm_.drawWorld(); }
    [[nodiscard]] bool picking() const override { return !tm_.active(); }
    [[nodiscard]] bool busy() const override { return tm_.active(); }
    [[nodiscard]] std::string status() const override { return tm_.active() ? tm_.status() : std::string{}; }

private:
    TransformModal tm_;
    EntityMove move_;
};

} // namespace editor
