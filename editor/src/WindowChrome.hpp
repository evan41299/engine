#pragma once
#include <cstdint>

#include <raylib.h>

/// A borderless window whose ImGui main menu bar doubles as the title bar:
/// drag to move, double-click to maximize, minimize/maximize/close buttons, edges to resize.
/// With custom chrome off, the OS frame comes back and only the menu bar is drawn.
///
/// Moving a window needs the OS to allow it: X11 and XWayland do; a native Wayland session may
/// ignore it, in which case turn the custom title bar off (View menu).
class WindowChrome {
public:
    /// Applies (or removes) the borderless style. Cheap to call every frame.
    void setCustom(bool on);
    [[nodiscard]] bool custom() const noexcept { return custom_; }

    /// Call inside BeginMainMenuBar, after the menus: the title text and the window buttons.
    /// Returns true when the close button was clicked (the caller decides whether to quit).
    bool titleBar(const char* title);

    /// Call once per frame, after every ImGui window: resizing from the borderless window's edges.
    void edges();

private:
    enum Edge : uint8_t { None = 0, Left = 1, Right = 2, Top = 4, Bottom = 8 };

    bool button(const char* id, int icon); // 0 minimize, 1 maximize/restore, 2 close
    [[nodiscard]] uint8_t edgesUnder(Vector2 mouse) const;

    bool custom_ = false;
    bool applied_ = false;

    bool dragging_ = false;
    Vector2 dragOffset_{};

    uint8_t resizing_ = None;
    Vector2 startMouse_{}; // screen space
    Vector2 startPos_{};
    Vector2 startSize_{};

    static constexpr float kEdge = 5.0f;
    static constexpr int kMinW = 800, kMinH = 480;
};
