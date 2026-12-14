#pragma once
#include <cstdint>
#include <span>
#include <string>

#include <raylib.h>

namespace eng {

/// One thing a script drew on screen this step (the `hud` device). Pixels from the top-left.
struct HudCommand {
    enum class Kind : uint8_t { Text, Rect, Bar } kind = Kind::Text;
    float x = 0, y = 0, w = 0, h = 0;
    float size = 20;     // text height (Text)
    float fraction = 0;  // filled part (Bar)
    Color color = WHITE;
    std::string text;
};

/// Draws HUD commands with raylib's 2D drawing (call after EndMode3D, inside the target).
void drawHud(std::span<const HudCommand> commands);

} // namespace eng
