#pragma once
#include <cstdint>

namespace eng {

/// A local player: 0 is player one. What people see (the Inspector, scripts, scene files) counts from
/// 1 ("Player 1"); C++ counts from 0.
using PlayerId = uint8_t;
inline constexpr int kMaxPlayers = 4;
/// "Everyone": an entity with no Owner is shared. Its input is any player's, its HUD is the whole screen.
inline constexpr PlayerId kAnyPlayer = 0xFF;

/// How two or three players share the screen (four always get a 2x2 grid).
enum class SplitLayout : uint8_t {
    SideBySide, ///< 2: left | right. 3: player one on the left, two and three stacked on the right
    Stacked,    ///< 2: top / bottom. 3: player one on top, two and three side by side below
};

} // namespace eng
