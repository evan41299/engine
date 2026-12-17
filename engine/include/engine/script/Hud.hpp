#pragma once
#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include <raylib.h>

#include "engine/core/Players.hpp"

namespace eng {

/// One thing a script drew on screen this step (the `hud` device). Pixels from the top-left.
struct HudCommand {
    enum class Kind : uint8_t { Text, Rect, Bar } kind = Kind::Text;
    float x = 0, y = 0, w = 0, h = 0;
    float size = 20;     // text height (Text)
    float fraction = 0;  // filled part (Bar)
    Color color = WHITE;
    std::string text;
    PlayerId player = kAnyPlayer; // whose view it's in: the drawing script's owner (kAnyPlayer: the whole screen)
};

/// Draws HUD commands with raylib's 2D drawing (call after EndMode3D, inside the target): every one,
/// or only those of one player's view (`only`; kAnyPlayer: the shared ones).
void drawHud(std::span<const HudCommand> commands, std::optional<PlayerId> only = std::nullopt);

} // namespace eng
