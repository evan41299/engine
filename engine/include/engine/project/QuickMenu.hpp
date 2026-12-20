#pragma once
#include <string>
#include <vector>

#include <raylib.h>

namespace eng {

/// The editor's radial quick menu (hold Space in the viewport), set in Project Settings > Quick Menu
/// and saved in project.json. Every item runs one bit of Swag in the editor (ScriptSystem::runCommand)
/// with the `world` device and the editor's `editor` device:
///     editor.place("builtin:wedge")                    place a shape (interactive: click to put it down)
///     editor.placeScaled("builtin:cube", 4, 3, 0.25)   ...at a size
///     editor.place("prefabs/Tree")                     place a prefab
///     world.timeOfDay = 19                             anything else
struct QuickMenuItem {
    std::string label;
    std::string icon;    // a drawn icon: cube wall floor ramp stairs cylinder pillar sphere cone prefab sun sunset moon drop rotate grid action vfx
    std::string kind;    // what the settings page offers to pick: "shape", "prefab", "vfx" or "action"
    std::string command; // the Swag it runs
    bool operator==(const QuickMenuItem&) const = default;
};

struct QuickMenuSection {
    std::string name;
    Color color{90, 140, 210, 255}; // its accent
    bool hidden = false;            // kept, but not in the wheel (the VFX section until there are effects)
    std::string folder;             // also every prefab in this folder (under assets/), after the items
    std::vector<QuickMenuItem> items;
    bool operator==(const QuickMenuSection& o) const {
        return name == o.name && color.r == o.color.r && color.g == o.color.g && color.b == o.color.b && hidden == o.hidden &&
               folder == o.folder && items == o.items;
    }
};

struct QuickMenu {
    static constexpr size_t kMaxSections = 8, kMaxItems = 12;
    std::vector<QuickMenuSection> sections;
    bool operator==(const QuickMenu&) const = default;

    /// Shapes for blockout, Prefabs (empty: add some), World actions, and VFX (hidden for now).
    [[nodiscard]] static QuickMenu defaults();
};

} // namespace eng
