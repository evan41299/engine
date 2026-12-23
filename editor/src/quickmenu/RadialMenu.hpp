#pragma once
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <imgui.h>

/// The quick menu's wheel: sections in an inner ring, the hovered section's items fanned out around
/// it (a marking menu: you pick by direction, not by hitting a target). The editor opens it where the
/// mouse is while Space is held and takes the choice when Space is released.
///
///     mouse   inside the ring: the section that way; further out: the nearest of its items
///     keys    Left/Right sections, Up/Down items, 1-9 an item; Esc closes without choosing
///
/// Pure UI: update() takes plain input (so tests can drive it), draw() paints with the editor's theme.
namespace quickmenu {

struct Entry {
    std::string label;
    std::string icon; // drawIcon's names
};

struct Section {
    std::string name;
    ImU32 color = IM_COL32(90, 140, 210, 255);
    std::vector<Entry> items;
    std::string emptyHint = "Nothing here yet"; // shown (not choosable) when there are no items
};

struct Choice {
    int section = -1, item = -1;
    bool operator==(const Choice&) const = default;
};

struct MenuInput {
    ImVec2 mouse;
    float dt = 0.0f;
    bool left = false, right = false, up = false, down = false; // pressed this frame
    int number = 0;                                             // 1..9 pressed this frame (0: none)
    bool cancel = false;                                        // Esc
    bool release = false;                                       // Space let go: choose
};

class RadialMenu {
public:
    /// Opens centred on `center`. `last`: what to highlight first (the last choice, if it's still there).
    void open(ImVec2 center, std::vector<Section> sections, std::optional<Choice> last = std::nullopt);
    void close() { open_ = false; }
    [[nodiscard]] bool isOpen() const noexcept { return open_; }
    /// The middle says "click" instead of "release" (it stays open: Space was let go without pointing).
    void setClickToChoose(bool on) noexcept { click_ = on; }

    /// A frame of input. Returns what was chosen when Space is released over an item (and closes);
    /// nothing otherwise (still open, or closed without a choice: released over nothing, or Esc).
    std::optional<Choice> update(const MenuInput& in);

    /// Paints it (call after update, while open). Colors come from the current ImGui style.
    void draw(ImDrawList& dl) const;

    [[nodiscard]] Choice highlighted() const noexcept { return {section_, item_}; }
    [[nodiscard]] ImVec2 center() const noexcept { return center_; }
    [[nodiscard]] const std::vector<Section>& sections() const noexcept { return sections_; }

    // Geometry (pixels, at full open): the inner ring and how far out items sit.
    static constexpr float kHole = 34.0f, kRing = 96.0f, kItems = 150.0f, kDead = 18.0f;

    /// Where item i of section s is drawn (its chip's anchor on the item circle) and the angle it sits at.
    [[nodiscard]] float sectionAngle(int s) const;
    [[nodiscard]] float itemAngle(int s, int i) const;
    [[nodiscard]] ImVec2 itemAnchor(int s, int i) const;

private:
    [[nodiscard]] int sectionAt(float angle) const;
    [[nodiscard]] int itemNearest(int s, float angle) const;
    [[nodiscard]] float itemStep(int s) const;

    bool open_ = false;
    bool click_ = false;
    ImVec2 center_{};
    std::vector<Section> sections_;
    int section_ = -1, item_ = -1;
    float openT_ = 0.0f;        // 0..1 open animation
    bool keyboard_ = false;     // keys moved the highlight: the mouse takes over again once it moves
    ImVec2 keyboardMouse_{};    // where the mouse was then
};

/// A small drawn icon for an item (cube, wall, floor, ramp, stairs, cylinder, pillar, sphere, cone,
/// prefab, sun, sunset, moon, drop, rotate, grid, vfx, play, stop, restart, player, close; anything else:
/// a generic action mark).
void drawIcon(ImDrawList& dl, const std::string& icon, ImVec2 center, float size, ImU32 color);

} // namespace quickmenu
