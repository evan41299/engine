#pragma once
// Modeling mode (Shift+5, Unreal's number): building and editing meshes in the level with Blender's
// keys. For now a placeholder in the mode framework; the mesh operations it will drive are in
// EditMesh.hpp (tested headless), the interactive tools come next.
#include "EditorMode.hpp"

namespace editor {

class ModelingMode final : public EditorMode {
public:
    [[nodiscard]] bool gizmo() const override { return false; } // Blender moves things with G/R/S, not a gizmo
    [[nodiscard]] std::string status() const override {
        return "Modeling (in progress): click to select. Mesh editing with Blender's keys (Tab, 1/2/3, G/R/S, E, I, Ctrl+R...) is coming";
    }
};

} // namespace editor
