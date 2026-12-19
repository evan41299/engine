#pragma once
#include <cstdint>
#include <raylib.h>

/// What WindowChrome asks of the OS window. Positions and sizes are screen coordinates, read live
/// (not from the last input event), so a window that just moved never sees a stale cursor.
/// native() is the real window; tests pass their own.
struct WindowOps {
    Vector2 (*cursor)();   // cursor, screen space
    Vector2 (*position)(); // window's top-left
    Vector2 (*size)();
    void (*move)(int x, int y);
    void (*resize)(int w, int h);
    bool (*maximized)();
    void (*minimize)();
    void (*maximize)();
    void (*restore)();
    void (*decorate)(bool on); // OS frame and title bar on/off

    [[nodiscard]] static WindowOps native();
};

/// A borderless window whose ImGui main menu bar doubles as the title bar:
/// drag to move, double-click to maximize, minimize/maximize/close buttons, edges to resize.
/// With custom chrome off, the OS frame comes back and only the menu bar is drawn.
///
/// Moving a window needs the OS to allow it: X11 and XWayland do; a native Wayland session may
/// ignore it, in which case turn the custom title bar off (View menu).
class WindowChrome {
  public:
    explicit WindowChrome(WindowOps os = WindowOps::native()) : os_(os) {}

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
    [[nodiscard]] uint8_t edgesUnder(Vector2 local) const;
    [[nodiscard]] Vector2 localCursor() const;

    WindowOps os_;
    bool custom_ = false;
    bool applied_ = false;

    // A drag or resize is anchored where it started: cursor and window then, compared with the cursor now.
    bool dragging_ = false;
    uint8_t resizing_ = None;
    Vector2 startCursor_{};
    Vector2 startPos_{};
    Vector2 startSize_{};

    static constexpr float kEdge = 5.0f;
    static constexpr int kMinW = 800, kMinH = 480;
};
