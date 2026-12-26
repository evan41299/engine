#pragma once
// The weather's particles: how many, how big, how far out. Change the numbers here; how each particle looks and moves
// is in content/weather/shaders (rain.vs / rain.fs, snow.vs / snow.fs, the shared parts in particles.glsl).
//
// Each layer is a box of particles repeating around the camera (box: its size in m). Near boxes are small and dense,
// far ones big and sparse: levels of detail for free. Counts are at full rain / snowfall (the rest are drawn but
// off screen, so a change of weather never re-uploads anything).
#include <array>

namespace eng::weather {

// Rain: streaks, each `length` m long and `width` m wide (times World Settings > Weather > Drop Size).
struct RainLayer {
    float box, length, width, opacity;
    int drops;
};
inline constexpr std::array<RainLayer, 3> kRain{{
    {8.0f, 0.4f, 0.005f, 0.4f, 3500},  // near: fine
    {24.0f, 1.0f, 0.012f, 0.26f, 3500},
    {70.0f, 2.4f, 0.04f, 0.14f, 3000}, // far: long, faint
}};
inline constexpr float kSplashBox = 16.0f;  // m around the camera with splashes on the ground
inline constexpr float kSplashSize = 0.06f; // m (times Drop Size)
inline constexpr int kSplashes = 900;

// Snow: flakes `pixels` across (times Drop Size; dense small near ones read as big flakes close by), times
// World Settings > Weather > Flake Density.
struct SnowLayer {
    float box, pixels;
    int flakes;
};
inline constexpr std::array<SnowLayer, 3> kSnow{{
    {8.0f, 3.0f, 1500},
    {24.0f, 2.0f, 3000},
    {60.0f, 1.0f, 4000},
}};
inline constexpr float kStreakBox = 24.0f; // m around the camera with wind streaks
inline constexpr int kStreaks = 700;       // slots (the live share: Wind Streaks x snowfall x wind)

} // namespace eng::weather
