#pragma once
// Blender's modal move / rotate / scale (G / R / S), shared by Selection mode (objects) and Modeling
// (objects and mesh elements):
//   the mouse moves / turns / sizes it; X, Y, Z lock an axis (Blender's: Z is up, so Z locks the
//   engine's Y and Y its Z; again: free), Shift+axis everything but that axis; typing a number gives
//   it exactly (metres, degrees, a factor; `-` flips it); Ctrl snaps (the toolbar's steps); Enter or a
//   click confirms, Esc or right-click cancels.
// It computes a world transform about a pivot; the caller applies it to what it moves.
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <entt/entity/entity.hpp>
#include <raylib.h>

#include "EditorMode.hpp"

namespace eng {
class Scene;
}

namespace editor {

/// Where the editor's mode keys come from: raylib's keyboard, or a test's.
namespace keys {
using Fn = bool (*)(int key);
void setSource(Fn pressed, Fn down);
[[nodiscard]] bool pressed(int key);
[[nodiscard]] bool down(int key);
[[nodiscard]] bool shift();
[[nodiscard]] bool ctrl();
[[nodiscard]] bool alt();
[[nodiscard]] inline bool plain() { return !shift() && !ctrl() && !alt(); }
} // namespace keys

class TransformModal {
public:
    enum class Kind { None, Grab, Rotate, Scale, Amount }; // Amount: 0..1 by the mouse's distance (inset)
    enum class Result { Running, Confirmed, Cancelled };

    /// Starts at the mouse (screen, ImGui coordinates). `along`: a grab follows this world direction (extrude).
    void begin(Kind kind, Vector3 pivot, std::optional<Vector3> along = std::nullopt);
    /// One frame: keys, the mouse, the transform. Confirmed / Cancelled end it.
    Result update(const ModeFrame& f);
    void end() { kind_ = Kind::None; }

    [[nodiscard]] bool active() const noexcept { return kind_ != Kind::None; }
    [[nodiscard]] Kind kind() const noexcept { return kind_; }
    [[nodiscard]] Vector3 pivot() const noexcept { return pivot_; }
    /// The world transform to apply to what's moving (about the pivot).
    [[nodiscard]] const Matrix& matrix() const noexcept { return matrix_; }
    /// Amount: 0..0.99.
    [[nodiscard]] float amount() const noexcept { return amount_; }
    /// For the viewport's bottom line.
    [[nodiscard]] std::string status() const;
    /// The locked axis through the pivot.
    void drawWorld() const;

private:
    Kind kind_ = Kind::None;
    int axis_ = -1;     // engine axis 0..2 (X, Y up, Z), -1 free
    bool planar_ = false;
    std::optional<Vector3> along_;
    std::string typed_;
    Vector2 start_{};
    Vector3 pivot_{};
    Matrix matrix_{};
    float amount_ = 0.0f;
    std::string shown_;
};

/// Moving whole entities with a TransformModal (each selected tree once, from where it started).
struct EntityMove {
    std::vector<std::pair<entt::entity, Matrix>> base;
    /// The selection's roots; false when there's nothing to move. `pivot`: their middle.
    bool begin(eng::Scene& scene, std::span<const entt::entity> selection, Vector3& pivot);
    void apply(eng::Scene& scene, const Matrix& world) const;
    /// Cancel puts them back; either way their bodies follow.
    void finish(eng::Scene& scene, bool confirm) const;
};

} // namespace editor
