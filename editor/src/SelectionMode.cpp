#include "SelectionMode.hpp"

#include <engine/scene/Scene.hpp>

#include "EditActions.hpp"
#include "panels/Panels.hpp"

namespace editor {

void SelectionMode::exit(EditorContext& ctx) {
    if (tm_.active()) move_.finish(ctx.scene, false), tm_.end();
}

void SelectionMode::frame(const ModeFrame& f) {
    EditorContext& ctx = f.ctx;
    if (!tm_.active()) {
        if (!f.keys || !keys::plain()) return;
        const auto kind = keys::pressed(KEY_G) ? TransformModal::Kind::Grab : keys::pressed(KEY_R) ? TransformModal::Kind::Rotate : TransformModal::Kind::None;
        Vector3 pivot{};
        if (kind == TransformModal::Kind::None || !move_.begin(ctx.scene, ctx.selection.all(), pivot)) return;
        tm_.begin(kind, pivot);
    }
    const TransformModal::Result r = tm_.update(f);
    move_.apply(ctx.scene, tm_.matrix());
    if (r == TransformModal::Result::Running) return;
    const bool confirm = r == TransformModal::Result::Confirmed;
    move_.finish(ctx.scene, confirm);
    tm_.end();
    if (confirm) ctx.actions->commit();
}

} // namespace editor
