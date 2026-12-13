#include "WindowChrome.hpp"

#include <algorithm>
#include <cstring>

#include <imgui.h>

namespace {

Vector2 screenMouse() {
    const Vector2 w = GetWindowPosition(), m = GetMousePosition();
    return {w.x + m.x, w.y + m.y};
}

} // namespace

void WindowChrome::setCustom(bool on) {
    custom_ = on;
    if (applied_ == on) return;
    applied_ = on;
    if (on) SetWindowState(FLAG_WINDOW_UNDECORATED);
    else ClearWindowState(FLAG_WINDOW_UNDECORATED);
}

bool WindowChrome::button(const char* id, int icon) {
    const float h = ImGui::GetFrameHeight();
    const ImVec2 size{h * 1.5f, h};
    const bool clicked = ImGui::InvisibleButton(id, size);
    const bool hovered = ImGui::IsItemHovered();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    if (hovered) dl->AddRectFilled(a, b, icon == 2 ? IM_COL32(196, 43, 28, 255) : ImGui::GetColorU32(ImGuiCol_ButtonHovered));

    const ImU32 col = ImGui::GetColorU32(ImGuiCol_Text);
    const ImVec2 c{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
    const float r = h * 0.2f;
    switch (icon) {
    case 0: dl->AddLine({c.x - r, c.y}, {c.x + r, c.y}, col); break;
    case 1:
        if (IsWindowMaximized()) { // restore: two overlapping squares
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
    if (button("##min", 0)) MinimizeWindow();
    ImGui::SameLine();
    if (button("##max", 1)) IsWindowMaximized() ? RestoreWindow() : MaximizeWindow();
    ImGui::SameLine();
    const bool close = button("##close", 2);
    ImGui::PopStyleVar();

    // Empty bar space moves the window; double-click toggles maximize.
    const bool barHovered = ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered() && !ImGui::IsAnyItemActive();
    if (barHovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        IsWindowMaximized() ? RestoreWindow() : MaximizeWindow();
        dragging_ = false;
    } else if (barHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && resizing_ == None) {
        dragging_ = true;
        dragOffset_ = GetMousePosition();
    }
    if (dragging_ && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) dragging_ = false;
    if (dragging_) {
        const Vector2 m = GetMousePosition();
        if (IsWindowMaximized() && (m.x != dragOffset_.x || m.y != dragOffset_.y)) {
            // Dragging a maximized window restores it under the cursor, keeping the grab point proportional.
            const float ratio = dragOffset_.x / static_cast<float>(GetScreenWidth());
            RestoreWindow();
            dragOffset_.x = ratio * static_cast<float>(GetScreenWidth());
        }
        const Vector2 p = GetWindowPosition();
        SetWindowPosition(static_cast<int>(p.x + m.x - dragOffset_.x), static_cast<int>(p.y + m.y - dragOffset_.y));
    }
    return close;
}

uint8_t WindowChrome::edgesUnder(Vector2 m) const {
    const float w = static_cast<float>(GetScreenWidth()), h = static_cast<float>(GetScreenHeight());
    uint8_t e = None;
    if (m.x >= 0 && m.x < kEdge) e |= Left;
    if (m.x <= w && m.x > w - kEdge) e |= Right;
    if (m.y >= 0 && m.y < kEdge) e |= Top;
    if (m.y <= h && m.y > h - kEdge) e |= Bottom;
    return e;
}

void WindowChrome::edges() {
    if (!custom_ || IsWindowMaximized() || dragging_) {
        resizing_ = None;
        return;
    }
    const uint8_t hover = resizing_ ? resizing_ : edgesUnder(GetMousePosition());
    if (hover == None) return;

    const bool diagonalA = (hover & Left && hover & Top) || (hover & Right && hover & Bottom);
    const bool diagonalB = (hover & Right && hover & Top) || (hover & Left && hover & Bottom);
    ImGui::SetMouseCursor(diagonalA   ? ImGuiMouseCursor_ResizeNWSE
                          : diagonalB ? ImGuiMouseCursor_ResizeNESW
                          : (hover & (Left | Right)) ? ImGuiMouseCursor_ResizeEW
                                                     : ImGuiMouseCursor_ResizeNS);

    if (resizing_ == None && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        resizing_ = hover;
        startMouse_ = screenMouse();
        startPos_ = GetWindowPosition();
        startSize_ = {static_cast<float>(GetScreenWidth()), static_cast<float>(GetScreenHeight())};
    }
    if (resizing_ == None) return;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        resizing_ = None;
        return;
    }

    const Vector2 m = screenMouse();
    const float dx = m.x - startMouse_.x, dy = m.y - startMouse_.y;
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
    if (resizing_ & (Left | Top)) SetWindowPosition(static_cast<int>(x), static_cast<int>(y));
    SetWindowSize(static_cast<int>(w), static_cast<int>(h));
}
