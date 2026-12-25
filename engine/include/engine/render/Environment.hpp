#pragma once
#include <raylib.h>

namespace eng {

/// Scene lighting every material sees. Colors are sRGB (as picked); uploaded linear.
struct Environment {
    Vector3 lightDir{-0.4f, -1.0f, -0.3f};
    Color lightColor{255, 244, 230, 255};
    float lightIntensity = 3.0f;
    Color ambientSky{165, 190, 225, 255};
    Color ambientGround{70, 62, 55, 255};
    float ambientIntensity = 0.7f;
    Color fogColor{150, 165, 185, 255};
    float fogDensity = 0.0f; // ~0.01..0.05 for haze
    float fogHeight = 300.0f; // m: how deep the fog is over the camera, for the sky and clouds through it (0: sky unfogged)
    float exposure = 1.0f;
};

} // namespace eng
