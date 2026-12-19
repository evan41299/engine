#include "WindowChrome.hpp"

#include <algorithm>
#include <cstring>
#include <imgui.h>

namespace {
void setDecorated(bool on) {
    on ? ClearWindowState(FLAG_WINDOW_UNDECORATED) : SetWindowState(FLAG_WINDOW_UNDECORATED);
}
} // namespace

#if __has_include(<GLFW/glfw3.h>)
#include <GLFW/glfw3.h>

namespace {

GLFWwindow* window() {
    return glfwGetCurrentContext();
} // raylib's window: its GL context is current on this thread

Vector2 nativePosition() {
    int x = 0, y = 0;
    glfwGetWindowPos(window(), &x, &y);
    return {static_cast<float>(x), static_cast<float>(y)};
}

} // namespace

WindowOps WindowOps::native() {
    return {
        .cursor =
            [] {
                double x = 0, y = 0;
                glfwGetCursorPos(window(), &x, &y); // asks the OS now, relative to where the window is now
                const Vector2 w = nativePosition();
                return Vector2{w.x + static_cast<float>(x), w.y + static_cast<float>(y)};
            },
        .position = nativePosition,
        .size =
            [] {
                int w = 0, h = 0;
                glfwGetWindowSize(window(), &w, &h);
                return Vector2{static_cast<float>(w), static_cast<float>(h)};
            },
        .move = SetWindowPosition,
        .resize = SetWindowSize,
        .maximized = [] { return glfwGetWindowAttrib(window(), GLFW_MAXIMIZED) == GLFW_TRUE; },
        .minimize = MinimizeWindow,
        .maximize = MaximizeWindow,
        .restore = RestoreWindow,
        .decorate = setDecorated,
    };
}
#else
// raylib without GLFW (SDL, headless): its last-event cursor is the best there is.
WindowOps WindowOps::native() {
    return {
        .cursor =
            [] {
                const Vector2 w = GetWindowPosition(), m = GetMousePosition();
                return Vector2{w.x + m.x, w.y + m.y};
            },
        .position = GetWindowPosition,
        .size =
            [] {
                return Vector2{static_cast<float>(GetScreenWidth()), static_cast<float>(GetScreenHeight())};
            },
        .move = SetWindowPosition,
        .resize = SetWindowSize,
        .maximized = IsWindowMaximized,
        .minimize = MinimizeWindow,
        .maximize = MaximizeWindow,
        .restore = RestoreWindow,
        .decorate = setDecorated,
    };
}
#endif

Vector2 WindowChrome::localCursor() const {
    const Vector2 c = os_.cursor(), p = os_.position();
    return {c.x - p.x, c.y - p.y};
}

void WindowChrome::setCustom(bool on) {
    custom_ = on;
    if (applied_ == on) return;
    applied_ = on;
    os_.decorate(!on);
}

bool WindowChrome::button(const char* id, int icon) {
    const float h = ImGui::GetFrameHeight();
    const ImVec2 size{h * 1.5f, h};
    const bool clicked = ImGui::InvisibleButton(id, size);
    const bool hovered = ImGui::IsItemHovered();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    if (hovered)
        dl->AddRectFilled(
            a, b, icon == 2 ? IM_COL32(196, 43, 28, 255) : ImGui::GetColorU32(ImGuiCol_ButtonHovered));

    const ImU32 col = ImGui::GetColorU32(ImGuiCol_Text);
    const ImVec2 c{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
    const float r = h * 0.2f;
    switch (icon) {
    case 0:
        dl->AddLine({c.x - r, c.y}, {c.x + r, c.y}, col);
        break;
    case 1:
        if (os_.maximized()) { // restore: two overlapping squares
            dl->AddRect({c.x - r, c.y - r + 2}, {c.x + r - 2, c.y + r}, col);
            dl->AddLine({c.x - r + 2, c.y - r}, {c.x + r, c.y - r}, col);
            dl->AddLine({c.x + r, c.y - r}, {c.x + r, c.y + r - 2}, col);
        } else {
            dl->AddRect({c.x - r, c.y - r}, {c.x + r, c.y + r}, col);
        }
        break;
    default:
        dl->AddLine({c.x - r, c.y - r}, {c.x + r, c.y + r}, col);
        dl->AddLine({c.x - r, c.y + r}, {c.x + r, c.y - r}, col);
    }
    return clicked;
}

bool WindowChrome::titleBar(const char* title) {
    if (!custom_) return false;

    // Title, centred in the space the menus left.
    const float buttonsW = ImGui::GetFrameHeight() * 1.5f * 3.0f;
    const float textW = ImGui::CalcTextSize(title).x;
    const float centre = ImGui::GetWindowWidth() * 0.5f - textW * 0.5f;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + 16.0f, centre));
    ImGui::TextDisabled("%s", title);

    // Window buttons, flush right.
    ImGui::SameLine(ImGui::GetWindowWidth() - buttonsW);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    if (button("##min", 0)) os_.minimize();
    ImGui::SameLine();
    if (button("##max", 1)) os_.maximized() ? os_.restore() : os_.maximize();
    ImGui::SameLine();
    const bool close = button("##close", 2);
    ImGui::PopStyleVar();

    // Empty bar space moves the window; double-click toggles maximize.
    const bool barHovered =
        ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered() && !ImGui::IsAnyItemActive();
    if (barHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        os_.maximized() ? os_.restore() : os_.maximize();
        dragging_ = false;
    } else if (barHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && resizing_ == None) {
        dragging_ = true;
        startCursor_ = os_.cursor();
        startPos_ = os_.position();
    }
    if (dragging_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) dragging_ = false;
    if (!dragging_) return close;

    // Window = where it started + how far the cursor went since. Never relative to last frame, so
    // events that arrive after a move can't push it twice (that compounding sent it off screen).
    const Vector2 c = os_.cursor();
    if (c.x == startCursor_.x && c.y == startCursor_.y) return close;
    if (os_.maximized()) {
        // Dragging a maximized window restores it under the cursor, keeping the grab point proportional.
        const Vector2 big = os_.size();
        const float ratio = (startCursor_.x - startPos_.x) / big.x, grabY = startCursor_.y - startPos_.y;
        os_.restore();
        startPos_ = {startCursor_.x - ratio * os_.size().x, startCursor_.y - grabY};
    }
    os_.move(static_cast<int>(startPos_.x + c.x - startCursor_.x),
             static_cast<int>(startPos_.y + c.y - startCursor_.y));
    return close;
}

uint8_t WindowChrome::edgesUnder(Vector2 m) const {
    const auto [w, h] = os_.size();
    uint8_t e = None;
    if (m.x >= 0 && m.x < kEdge) e |= Left;
    if (m.x <= w && m.x > w - kEdge) e |= Right;
    if (m.y >= 0 && m.y < kEdge) e |= Top;
    if (m.y <= h && m.y > h - kEdge) e |= Bottom;
    return e;
}

void WindowChrome::edges() {
    if (!custom_ || dragging_ || os_.maximized()) {
        resizing_ = None;
        return;
    }
    const uint8_t hover = resizing_ ? resizing_ : edgesUnder(localCursor());
    if (hover == None) return;

    const bool diagonalA = (hover & Left && hover & Top) || (hover & Right && hover & Bottom);
    const bool diagonalB = (hover & Right && hover & Top) || (hover & Left && hover & Bottom);
    ImGui::SetMouseCursor(diagonalA                  ? ImGuiMouseCursor_ResizeNWSE
                          : diagonalB                ? ImGuiMouseCursor_ResizeNESW
                          : (hover & (Left | Right)) ? ImGuiMouseCursor_ResizeEW
                                                     : ImGuiMouseCursor_ResizeNS);

    if (resizing_ == None && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        resizing_ = hover;
        startCursor_ = os_.cursor();
        startPos_ = os_.position();
        startSize_ = os_.size();
    }
    if (resizing_ == None) return;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        resizing_ = None;
        return;
    }

    const Vector2 m = os_.cursor();
    const float dx = m.x - startCursor_.x, dy = m.y - startCursor_.y;
    float x = startPos_.x, y = startPos_.y, w = startSize_.x, h = startSize_.y;
    if (resizing_ & Right) w = std::max<float>(kMinW, startSize_.x + dx);
    if (resizing_ & Bottom) h = std::max<float>(kMinH, startSize_.y + dy);
    if (resizing_ & Left) {
        w = std::max<float>(kMinW, startSize_.x - dx);
        x = startPos_.x + startSize_.x - w; // keep the right edge still
    }
    if (resizing_ & Top) {
        h = std::max<float>(kMinH, startSize_.y - dy);
        y = startPos_.y + startSize_.y - h;
    }
    if (resizing_ & (Left | Top)) os_.move(static_cast<int>(x), static_cast<int>(y));
    os_.resize(static_cast<int>(w), static_cast<int>(h));
}
