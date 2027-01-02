#pragma once
#include <functional>
#include <string>

#include <entt/entity/registry.hpp>
#include <nlohmann/json_fwd.hpp>
#include <raylib.h>

#include "Selection.hpp"

namespace eng {
class Scene;
}

/// Posing a rigged character in the viewport (Unreal's Control Rig, FK with two-bone IK): with Pose on (the Sequencer's
/// toolbar), the selected entity's skeleton shows over it; click a joint to pick its bone and turn it with the gizmo, or
/// with Move on drag a hand or foot (the arm / leg follows, the hand keeps its angle) and move the hips or root. Edits go
/// into the entity's BonePose (a pose over whatever its clip does), each one reported to onPosed (the Sequencer keys it).
/// Esc lets go of the bone; Delete puts it back to the clip's pose.
class PoseEditing {
public:
    bool enabled = false;
    bool move = false; ///< drag hands / feet (IK) and the hips / root instead of turning bones
    /// A BonePose property changed ("bones.hand_r.rotation"): JSON before and after.
    std::function<void(entt::entity, const std::string& property, const nlohmann::json& before, const nlohmann::json& after)> onPosed;

    /// Before the editor's picking and gizmo. True when it used the mouse this frame.
    bool frame(eng::Scene& scene, Selection& selection, const Camera3D& cam, Vector2 origin, Vector2 size, bool hovered);
    [[nodiscard]] bool boneSelected() const noexcept { return enabled && !bone_.empty(); }
    [[nodiscard]] const std::string& bone() const noexcept { return bone_; }
    [[nodiscard]] entt::entity entity() const noexcept { return entity_; }
    /// Esc / Delete with a bone picked (true: handled).
    bool keys(eng::Scene& scene);

private:
    entt::entity entity_ = entt::null;
    std::string bone_;
};
