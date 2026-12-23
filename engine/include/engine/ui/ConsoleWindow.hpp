#pragma once

namespace eng {

/// The console (core/Console.hpp) as a pull-down over the top of the window, in ImGui: ` opens and
/// closes it, Enter runs the line, Up / Down go through the history, Tab completes a command's name,
/// Esc closes it. The editor and the player both draw it.
class ConsoleWindow {
public:
    /// Call once a frame inside the ImGui frame. True while it's open (the game shouldn't get keys).
    bool draw();
    [[nodiscard]] bool open() const noexcept { return open_; }
    void setOpen(bool open) noexcept { open_ = open, focus_ = open; }

private:
    bool open_ = false, focus_ = false, scrollDown_ = true;
    char line_[512]{};
    int back_ = 0;
    size_t seen_ = 0;
};

} // namespace eng
