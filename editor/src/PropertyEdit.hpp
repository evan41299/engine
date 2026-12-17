#pragma once
// Per-property tools for the Inspector, for every component (built-in or C++):
//   - right-click a property: Reset to Default, Copy, Paste;
//   - a mark in the left margin when it differs from the default (click it to reset);
//   - with several entities selected, "--" where they disagree; an edit applies to all of them.
// Works on the component's saved JSON (scene_io::componentToJson), so a property is named by its
// key there. The Inspector opens a ComponentEdit around each component section; edit functions
// wrap each property's widget(s) in property("key", [&] { return widget(); }).
#include <functional>
#include <span>
#include <string>
#include <vector>

#include <entt/entity/entity.hpp>
#include <nlohmann/json.hpp>

namespace eng {
class Scene;
}

namespace editor {

/// One component section of the Inspector, over every selected entity (the primary first).
class ComponentEdit {
public:
    ComponentEdit(eng::Scene& scene, std::string name, std::span<const entt::entity> entities);
    ~ComponentEdit();
    ComponentEdit(const ComponentEdit&) = delete;
    ComponentEdit& operator=(const ComponentEdit&) = delete;

    /// After the section's widgets: what the primary's edit changed goes to the other entities too.
    /// Returns whether anything changed (a widget, a reset, a paste).
    bool finish(bool edited);

    // For property():
    [[nodiscard]] bool mixed(const std::string& key) const;
    [[nodiscard]] bool differsFromDefault(const std::string& key) const;
    void reset(const std::string& key);
    void copy(const std::string& key) const;
    [[nodiscard]] bool canPaste(const std::string& key) const;
    void paste(const std::string& key);

private:
    void setOnAll(const std::string& key, const nlohmann::json* value); // null: remove the key (its default)

    eng::Scene& scene_;
    std::string name_;
    std::vector<entt::entity> entities_;
    nlohmann::json before_, defaults_;  // the primary's component before this frame's widgets, and a fresh one's
    std::vector<nlohmann::json> others_; // the other entities' components
    bool applied_ = false;               // a reset or paste already went to every entity
    ComponentEdit* outer_ = nullptr;
};

/// One property's widget(s), keyed by its name in the component's JSON. Returns `widget()`'s result
/// (or true after a reset/paste from its menu). Outside a ComponentEdit it just draws the widget.
bool property(const char* key, const std::function<bool()>& widget);

/// Applies to `target` what changed from `before` to `after` (keys, and array elements one by one),
/// leaving the rest of `target` as it was: one entity's edit, carried to others.
void applyChange(const nlohmann::json& before, const nlohmann::json& after, nlohmann::json& target);

} // namespace editor
