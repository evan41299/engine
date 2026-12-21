#pragma once
// Editor modes, as in Unreal: the toolbar's Mode menu or Shift+1..9 switch between them, and each has
// its own viewport keys and tools. Selection (Shift+1) is the usual editor: pick, gizmos, W/E/R.
// Others (Landscape from the Terrain plugin, Modeling) bring their own; a plugin adds one with
// editor::extensions::addMode (EditorExtensions.hpp).
#include <string>

#include <raylib.h>

struct EditorContext;

namespace editor {

/// What a mode sees of the viewport each frame it's on.
struct ModeFrame {
    EditorContext& ctx;
    Camera3D camera;
    Vector2 origin, size; // the viewport image on screen
    bool hovered;         // the mouse is over the image (not over the viewport's own menus)
    bool keys;            // keys are for the viewport: it has the mouse, nobody's typing, not flying the camera
    struct Snap {
        bool on = false; // the toolbar's Snap (Ctrl flips it while moving)
        float move = 0.5f, rotate = 15.0f, scale = 0.1f;
    } snap{};
};

class EditorMode {
public:
    virtual ~EditorMode() = default;
    virtual void enter(EditorContext&) {}
    virtual void exit(EditorContext&) {} // switching away, Play, closing the scene

    /// Every frame while it's the mode (not during Play): its keys (when f.keys), mouse and ImGui
    /// drawn over the viewport (ImGui::GetForegroundDrawList or the viewport window).
    virtual void frame(const ModeFrame&) {}
    /// 3D drawing over the scene (in the viewport's render, depth tested, after post processing).
    virtual void drawWorld(EditorContext&, const Camera3D&) {}

    /// The editor's click/box selection of entities.
    [[nodiscard]] virtual bool picking() const { return true; }
    /// The editor's boxes around selected things (a mode can show the selection its own way).
    [[nodiscard]] virtual bool selectionBoxes() const { return true; }
    /// The transform gizmo and its toolbar buttons.
    [[nodiscard]] virtual bool gizmo() const { return true; }
    /// The editor's viewport keys: W/E/R, G, F, Delete, Esc, Ctrl+C/V/D/G/A, F2, End. Off: the mode's own.
    [[nodiscard]] virtual bool editorKeys() const { return true; }
    /// Mid-operation (a modal transform, a drag): camera navigation and the quick menu wait.
    [[nodiscard]] virtual bool busy() const { return false; }
    /// Ctrl+Z / Ctrl+Y: true when the mode undid something of its own (else the scene's undo runs).
    virtual bool undo(EditorContext&) { return false; }
    virtual bool redo(EditorContext&) { return false; }
    /// A line along the viewport's bottom: what the keys do right now.
    [[nodiscard]] virtual std::string status() const { return {}; }
};

} // namespace editor
