#include "engine/script/Hud.hpp"

#include <algorithm>

namespace eng {

void drawHud(std::span<const HudCommand> commands, std::optional<PlayerId> only) {
    for (const HudCommand& c : commands) {
        if (only && c.player != *only) continue;
        switch (c.kind) {
        case HudCommand::Kind::Text:
            DrawText(c.text.c_str(), static_cast<int>(c.x), static_cast<int>(c.y), std::max(1, static_cast<int>(c.size)), c.color);
            break;
        case HudCommand::Kind::Rect: DrawRectangleRec({c.x, c.y, c.w, c.h}, c.color); break;
        case HudCommand::Kind::Bar: {
            const float f = std::clamp(c.fraction, 0.0f, 1.0f);
            DrawRectangleRec({c.x, c.y, c.w, c.h}, Color{0, 0, 0, 140});
            DrawRectangleRec({c.x + 2, c.y + 2, std::max(0.0f, (c.w - 4) * f), std::max(0.0f, c.h - 4)}, c.color);
            DrawRectangleLinesEx({c.x, c.y, c.w, c.h}, 1.0f, Color{255, 255, 255, 90});
            break;
        }
        }
    }
}

} // namespace eng
