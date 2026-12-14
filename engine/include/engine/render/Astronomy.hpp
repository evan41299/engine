#pragma once
#include <raylib.h>

/// Where the sun and moon are in the sky for a place and moment, and how full the moon is.
/// Low-precision formulas (as in suncalc / "Astronomy Answers"): good to a fraction of a degree,
/// plenty for a sky. Pure math, tested headless.
namespace eng::astro {

struct Date {
    int year = 2026, month = 6, day = 21;
};

struct Horizontal {
    float azimuth = 0;  // radians, compass bearing: 0 = north, pi/2 = east
    float altitude = 0; // radians above the horizon
};

struct MoonPhase {
    float fraction = 0; // lit part of the disk, 0 (new) .. 1 (full)
    float phase = 0;    // 0 new, 0.25 first quarter, 0.5 full, 0.75 last quarter
};

/// Days since J2000.0 for a calendar date and UTC hour (fractional).
[[nodiscard]] double daysSinceJ2000(Date date, double utcHours);
/// The date `days` after `date` (negative goes back).
[[nodiscard]] Date addDays(Date date, int days);

[[nodiscard]] Horizontal sun(double days, float latitudeDeg, float longitudeDeg);
[[nodiscard]] Horizontal moon(double days, float latitudeDeg, float longitudeDeg);
[[nodiscard]] MoonPhase moonPhase(double days);

/// Compass bearing + altitude -> engine direction (+Y up, north = -Z, east = +X), unit length.
[[nodiscard]] Vector3 toDirection(Horizontal h);

/// "Waxing Crescent", "Full Moon"...
[[nodiscard]] const char* phaseName(float phase);

} // namespace eng::astro
