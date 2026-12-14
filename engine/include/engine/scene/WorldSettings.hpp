#pragma once
#include <raylib.h>

#include "engine/render/Environment.hpp"

namespace eng {

/// Per-level settings (Unreal's World Settings), saved in the scene file under "world".
struct WorldSettings {
    Environment environment;               // sun, sky/ground ambient, fog, exposure
    Color background{24, 24, 28, 255};     // what's behind everything
    Vector3 gravity{0.0f, -9.81f, 0.0f};   // m/s^2
};

} // namespace eng
