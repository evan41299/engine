#pragma once
// Private to the script module: seeded random numbers and gradient noise for the `math` device.
#include <cmath>
#include <cstdint>

namespace eng::noise {

/// PCG32: small, fast, good statistical quality, reproducible from a seed.
struct Pcg32 {
    uint64_t state = 0x853c49e6748fea9bULL;
    void seed(uint64_t s) {
        state = 0;
        next();
        state += s;
        next();
    }
    uint32_t next() {
        const uint64_t old = state;
        state = old * 6364136223846793005ULL + 1442695040888963407ULL;
        const auto x = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
        const auto r = static_cast<uint32_t>(old >> 59u);
        return (x >> r) | (x << ((32u - r) & 31u));
    }
    float unit() { return static_cast<float>(next() >> 8) * (1.0f / 16777216.0f); } // [0, 1)
};

inline uint32_t hash(int x, int y, int z) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + static_cast<uint32_t>(z) * 2147483647u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

/// Dot of the corner's pseudo-random gradient (one of 12 cube-edge directions) with the offset.
inline float grad(uint32_t h, float x, float y, float z) {
    switch (h % 12) {
    case 0: return x + y;
    case 1: return -x + y;
    case 2: return x - y;
    case 3: return -x - y;
    case 4: return x + z;
    case 5: return -x + z;
    case 6: return x - z;
    case 7: return -x - z;
    case 8: return y + z;
    case 9: return -y + z;
    case 10: return y - z;
    default: return -y - z;
    }
}

/// Smooth gradient (Perlin) noise, roughly in [-1, 1], 0 at integer points.
inline float perlin(float x, float y, float z) {
    const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y)), iz = static_cast<int>(std::floor(z));
    const float fx = x - static_cast<float>(ix), fy = y - static_cast<float>(iy), fz = z - static_cast<float>(iz);
    const auto fade = [](float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    const float u = fade(fx), v = fade(fy), w = fade(fz);
    const auto corner = [&](int dx, int dy, int dz) {
        return grad(hash(ix + dx, iy + dy, iz + dz), fx - static_cast<float>(dx), fy - static_cast<float>(dy), fz - static_cast<float>(dz));
    };
    const auto lerp = [](float a, float b, float t) { return a + (b - a) * t; };
    return lerp(lerp(lerp(corner(0, 0, 0), corner(1, 0, 0), u), lerp(corner(0, 1, 0), corner(1, 1, 0), u), v),
                lerp(lerp(corner(0, 0, 1), corner(1, 0, 1), u), lerp(corner(0, 1, 1), corner(1, 1, 1), u), v), w);
}

} // namespace eng::noise
