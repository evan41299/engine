#pragma once
// Modeling mode (Shift+5): build and edit meshes in the level with Blender's keys.
//
// Object mode: click/box select, G/R/S move/rotate/scale (X/Y/Z lock an axis, type a number, Ctrl
// snaps, Enter/click confirms, Esc/right-click cancels), Shift+A add a mesh, Shift+D duplicate, X delete,
// Tab edit the selected mesh.
//
// Edit mode (Tab): 1/2/3 vertex/edge/face, click (Shift adds) or drag a box (Ctrl takes away), A all,
// Alt+A none, Ctrl+I invert, Ctrl+L linked, G/R/S, E extrude, I inset, Ctrl+R loop cut, F fill, M merge,
// X delete, Shift+D duplicate, P separate (the selection, or by loose parts, into new entities), Shift+A add a shape, Shift+N recalculate normals, Alt+N flip, Alt+Z x-ray,
// Numpad . frame the selection, Ctrl+Z/Ctrl+Shift+Z its own undo, Tab done.
//
// Views (both modes, Blender's numpad): 1 front, 3 right, 7 top (Ctrl: back, left, bottom), 9 the other
// side, 5 isometric (again: the next corner), 2/8 and 4/6 orbit 15 degrees. The top-row 5, 7, 9 work too,
// and 1 and 3 outside edit mode (there they pick vertex / face select).
//
// Esc (when nothing is being moved or cut) leaves for Selection mode; while editing a mesh it cancels
// the whole edit first: the mesh is as it was before Tab (a copy Tab made is dropped, the entity back on
// its original).
//
// Editing never changes a mesh other entities share: the first Tab makes this entity its own copy
// (meshes/<name>.obj, with `# source:` naming what it came from). Shift+P pushes the edit back: into
// the original file when it's a project .obj (every entity using it changes), else (a built-in or an
// imported model, which can't be written) every entity in the level using the original switches to
// this mesh. Ctrl+M (any mode) picks the selection's material.
#include <optional>
#include <string>
#include <vector>

#include <entt/entity/entity.hpp>

#include <engine/scene/EntityId.hpp>

#include "EditorMode.hpp"
#include "TransformModal.hpp"
#include "modeling/EditMesh.hpp"

namespace eng {
class Scene;
}

namespace editor {

class ModelingMode final : public EditorMode {
public:
    /// Where keys come from (raylib's keyboard; tests pass their own).
    using KeyFn = keys::Fn;
    static void setKeySource(KeyFn pressed, KeyFn down) { keys::setSource(pressed, down); }
    /// The Add menu's choice (Shift+A): a new mesh entity under `at` (screen), or a shape into the mesh being edited.
    void addShape(const ModeFrame& f, std::string_view shape, Vector2 at);
    [[nodiscard]] bool editing() const noexcept { return edit_.has_value(); }
    [[nodiscard]] const mesh::EditMesh* editMesh() const noexcept { return edit_ ? &edit_->mesh : nullptr; }
    [[nodiscard]] const std::string& note() const noexcept { return note_; }

    void exit(EditorContext& ctx) override;
    void frame(const ModeFrame& f) override;
    void drawWorld(EditorContext& ctx, const Camera3D& cam) override;
    [[nodiscard]] bool picking() const override { return !edit_ && !modal_.tm.active(); }
    [[nodiscard]] bool gizmo() const override { return false; }
    [[nodiscard]] bool selectionBoxes() const override { return false; } // selected meshes show as an orange wireframe
    [[nodiscard]] bool editorKeys() const override { return false; }
    [[nodiscard]] bool busy() const override { return modal_.tm.active() || box_ || cutting_; }
    bool undo(EditorContext& ctx) override;
    bool redo(EditorContext& ctx) override;
    [[nodiscard]] std::string status() const override;

private:
    struct Snapshot {
        mesh::EditMesh mesh;
        mesh::Selection sel;
        mesh::Mode mode;
    };
    struct Session {
        eng::EntityId entity;
        std::string key;    // the mesh asset being edited (this entity's own)
        std::string source; // what it was copied from ("" = it's an original)
        std::string startKey;     // the entity's mesh when Tab began (Esc goes back to it)
        mesh::EditMesh initial;   // ...and that mesh's shape
        mesh::EditMesh mesh;
        mesh::Selection sel;
        mesh::Mode mode = mesh::Mode::Verts;
        std::vector<Snapshot> undo, redo;
    };
    struct Modal { // a G/R/S/inset in progress (TransformModal does the keys and the maths)
        using Kind = TransformModal::Kind;
        TransformModal tm;
        std::vector<uint32_t> verts; // edit mode: what moves, and where it was (world)
        std::vector<Vector3> base;
        EntityMove move;             // object mode
        std::vector<mesh::InsetVertex> ring;
    };

    // object mode
    void objectKeys(const ModeFrame& f);
    void viewKeys(const ModeFrame& f); // numpad (and top-row) views: front, right, top, isometric corners
    int isoCorner_ = 0;

    // edit mode
    bool beginEdit(EditorContext& ctx, entt::entity e);
    void endEdit(EditorContext& ctx);
    void cancelEdit(EditorContext& ctx); // Esc: as if Tab had never been pressed
    void editKeys(const ModeFrame& f);
    void editMouse(const ModeFrame& f);
    void push();                 // an undo step (before a change)
    void upload(EditorContext& ctx); // the edit shows on every entity using the mesh
    void save(EditorContext& ctx);   // ...and is written to its file
    void pushToOriginal(EditorContext& ctx);
    /// P: the parts become entities of their own (copies of this one, each with its own mesh).
    void separateInto(EditorContext& ctx, std::vector<mesh::EditMesh> parts);
    void setSelectMode(mesh::Mode m);
    // modal G/R/S/inset
    void beginModal(const ModeFrame& f, Modal::Kind kind, std::optional<Vector3> along = std::nullopt);
    void updateModal(const ModeFrame& f);
    void endModal(EditorContext& ctx, bool confirm);
    void cutFrame(const ModeFrame& f);
    void toolbar(const ModeFrame& f);
    // geometry in view
    [[nodiscard]] entt::entity entity(const EditorContext& ctx) const;
    [[nodiscard]] Matrix world(const EditorContext& ctx) const;
    [[nodiscard]] Vector2 screen(Vector3 world) const; // on screen (ImGui coordinates)
    [[nodiscard]] bool inFront(Vector3 world) const;
    void refreshView(const EditorContext& ctx);
    [[nodiscard]] std::optional<uint32_t> nearestVert(Vector2 mouse) const;
    [[nodiscard]] std::optional<mesh::Edge> nearestEdge(Vector2 mouse, bool visibleOnly) const;
    [[nodiscard]] std::optional<size_t> faceUnder(Vector2 mouse) const;

    std::optional<Session> edit_;
    Modal modal_;
    bool box_ = false, pressed_ = false, cutting_ = false, xray_ = false, overlayHot_ = false;
    Vector2 press_{};
    std::optional<mesh::Edge> cutEdge_;
    std::string note_; // what just happened (copy made, pushed...)
    // this frame's view
    EditorContext* ctx_ = nullptr;
    Camera3D cam_{};
    Vector2 origin_{}, size_{};
    ModeFrame::Snap snap_{};
    // per mesh revision / camera: world positions, triangles, what's visible
    uint64_t revision_ = 1, viewRevision_ = 0;
    Vector3 viewEye_{}, viewTarget_{};
    std::vector<Vector3> worldVerts_;
    std::vector<uint32_t> tris_, triFace_;
    std::vector<uint8_t> visible_;
};

} // namespace editor
