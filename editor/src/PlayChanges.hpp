#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>

#include <entt/entity/entity.hpp>

namespace eng {
class Scene;
}

namespace editor {

/// Edits made by hand during Play (Inspector properties, the gizmo, End, renames), so Stop can offer
/// to keep them: Stop always puts the level back as it was before Play, then the kept edits are
/// written over it. Each edited component is remembered as it was right after the last edit, so
/// what the simulation did to it afterwards (a crate you moved falling over) isn't kept.
class PlayChanges {
public:
    void start(const eng::Scene& scene); // Play: start recording, nothing recorded yet
    void stop() noexcept { scene_ = nullptr; }
    void clear() noexcept { changes_.clear(); }

    /// The user just changed `component` on `e` (ignored when not recording).
    void note(entt::entity e, std::string_view component);

    [[nodiscard]] bool empty() const noexcept { return changes_.empty(); }
    [[nodiscard]] size_t size() const noexcept { return changes_.size(); }
    /// "Crate (Transform), Door (Tag, RigidBody) and 2 more": for the Stop prompt.
    [[nodiscard]] std::string summary(size_t maxEntities = 4) const;
    /// Writes the recorded components into `scene` (the restored level), finding entities by id.
    /// Entities created during Play aren't there and are skipped. Returns how many were applied.
    int apply(eng::Scene& scene) const;

    /// The recorder edits report to (set while playing; see noteEdit).
    static PlayChanges*& active() noexcept {
        static PlayChanges* p = nullptr;
        return p;
    }

private:
    struct Change {
        std::string entity; // its name, for the prompt
        std::string json;   // the component right after the last edit
    };
    const eng::Scene* scene_ = nullptr;
    std::map<std::pair<uint64_t, std::string>, Change> changes_; // (entity id, component name)
};

/// Editing code calls this after changing a component by hand; does nothing outside Play.
inline void noteEdit(entt::entity e, std::string_view component) {
    if (PlayChanges* p = PlayChanges::active()) p->note(e, component);
}

} // namespace editor
