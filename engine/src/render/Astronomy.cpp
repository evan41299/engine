#include "engine/render/Astronomy.hpp"

#include <cmath>

namespace eng::astro {

namespace {

constexpr double kPi = 3.14159265358979323846, kRad = kPi / 180.0;
constexpr double kObliquity = kRad * 23.4397; // tilt of Earth's axis

double rightAscension(double l, double b) { return std::atan2(std::sin(l) * std::cos(kObliquity) - std::tan(b) * std::sin(kObliquity), std::cos(l)); }
double declination(double l, double b) { return std::asin(std::sin(b) * std::cos(kObliquity) + std::cos(b) * std::sin(kObliquity) * std::sin(l)); }
double siderealTime(double d, double lw) { return kRad * (280.16 + 360.9856235 * d) - lw; }

struct Equatorial {
    double ra, dec, dist = 0;
};

Equatorial sunCoords(double d) {
    const double m = kRad * (357.5291 + 0.98560028 * d); // mean anomaly
    const double c = kRad * (1.9148 * std::sin(m) + 0.02 * std::sin(2 * m) + 0.0003 * std::sin(3 * m));
    const double l = m + c + kRad * 102.9372 + kPi; // ecliptic longitude
    return {rightAscension(l, 0), declination(l, 0)};
}

Equatorial moonCoords(double d) {
    const double l0 = kRad * (218.316 + 13.176396 * d), m = kRad * (134.963 + 13.064993 * d), f = kRad * (93.272 + 13.229350 * d);
    const double l = l0 + kRad * 6.289 * std::sin(m), b = kRad * 5.128 * std::sin(f);
    return {rightAscension(l, b), declination(l, b), 385001 - 20905 * std::cos(m)};
}

/// Hour angle -> compass bearing and altitude.
Horizontal horizontal(double h, double phi, double dec) {
    const double az = std::atan2(std::sin(h), std::cos(h) * std::sin(phi) - std::tan(dec) * std::cos(phi)); // from south, westward
    const double alt = std::asin(std::sin(phi) * std::sin(dec) + std::cos(phi) * std::cos(dec) * std::cos(h));
    return {static_cast<float>(std::fmod(az + kPi + 2 * kPi, 2 * kPi)), static_cast<float>(alt)};
}

Horizontal position(const Equatorial& c, double d, float lat, float lng) {
    return horizontal(siderealTime(d, kRad * -lng) - c.ra, kRad * lat, c.dec);
}

} // namespace

double daysSinceJ2000(Date date, double utcHours) {
    int y = date.year, m = date.month;
    if (m <= 2) y -= 1, m += 12;
    const int a = y / 100, b = 2 - a + a / 4; // Gregorian correction
    const double jd = std::floor(365.25 * (y + 4716)) + std::floor(30.6001 * (m + 1)) + date.day + b - 1524.5 + utcHours / 24.0;
    return jd - 2451545.0;
}

Date addDays(Date date, int days) {
    // Through the Julian day number and back (Meeus' inverse), so months and leap years just work.
    const double jd = daysSinceJ2000(date, 12.0) + 2451545.0 + days;
    const double z = std::floor(jd + 0.5);
    const double alpha = std::floor((z - 1867216.25) / 36524.25);
    const double a = z + 1 + alpha - std::floor(alpha / 4);
    const double b = a + 1524, c = std::floor((b - 122.1) / 365.25), d = std::floor(365.25 * c), e = std::floor((b - d) / 30.6001);
    Date out;
    out.day = static_cast<int>(b - d - std::floor(30.6001 * e));
    out.month = static_cast<int>(e < 14 ? e - 1 : e - 13);
    out.year = static_cast<int>(out.month > 2 ? c - 4716 : c - 4715);
    return out;
}

Horizontal sun(double days, float lat, float lng) { return position(sunCoords(days), days, lat, lng); }
Horizontal moon(double days, float lat, float lng) { return position(moonCoords(days), days, lat, lng); }

MoonPhase moonPhase(double d) {
    const Equatorial s = sunCoords(d), m = moonCoords(d);
    constexpr double sunDist = 149598000; // km
    const double phi = std::acos(std::sin(s.dec) * std::sin(m.dec) + std::cos(s.dec) * std::cos(m.dec) * std::cos(s.ra - m.ra));
    const double inc = std::atan2(sunDist * std::sin(phi), m.dist - sunDist * std::cos(phi));
    const double angle = std::atan2(std::cos(s.dec) * std::sin(s.ra - m.ra),
                                    std::sin(s.dec) * std::cos(m.dec) - std::cos(s.dec) * std::sin(m.dec) * std::cos(s.ra - m.ra));
    return {static_cast<float>((1 + std::cos(inc)) / 2), static_cast<float>(0.5 + 0.5 * inc * (angle < 0 ? -1 : 1) / kPi)};
}

Vector3 toDirection(Horizontal h) {
    const float c = std::cos(h.altitude);
    return {std::sin(h.azimuth) * c, std::sin(h.altitude), -std::cos(h.azimuth) * c};
}

const char* phaseName(float p) {
    static constexpr const char* kNames[] = {"New Moon",  "Waxing Crescent", "First Quarter", "Waxing Gibbous",
                                             "Full Moon", "Waning Gibbous",  "Last Quarter",  "Waning Crescent"};
    return kNames[static_cast<int>(std::floor(p * 8.0f + 0.5f)) % 8];
}

} // namespace eng::astro
