#pragma once
#include <cstdint>

namespace eng {

/// A local player: 0 is player one. What people see (the Inspector, scripts, scene files) counts from
/// 1 ("Player 1"); C++ counts from 0.
using PlayerId = uint8_t;
inline constexpr int kMaxPlayers = 4;

} // namespace eng
