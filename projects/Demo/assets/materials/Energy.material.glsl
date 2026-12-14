// Energy: a custom material (not MasterLit), to show the whole surface API. Glowing bands
// scroll up the object, brighter at grazing angles. Edit it while the game runs: it recompiles
// as you type.
#include "engine:shaders/include/noise.glsl"

// @group(Look)
uniform vec3 coreColor = vec3(0.05, 0.06, 0.12);  // @color
uniform vec3 glowColor = vec3(0.2, 0.9, 1.0);     // @color
uniform float glow = 1.0;                         // @range(0,20)
uniform float fresnelPower = 2.5;                 // @range(0.5,8)

// @group(Bands)
uniform float bandDensity = 6.0;                  // @range(0.5,30)
uniform float bandSpeed = 1.5;                    // @range(-10,10)
uniform float bandSharpness = 0.85;               // @range(0,0.99)
uniform float wobble = 0.4;                       // @range(0,2)

void surface(SurfaceInput i, inout Surface s) {
    float n = fbm(i.localPos * 3.0 + vec3(0.0, i.time, 0.0), 3);
    float bands = fract(i.localPos.y * bandDensity - i.time * bandSpeed + n * wobble);
    bands = smoothstep(bandSharpness, 1.0, bands);
    float fresnel = pow(1.0 - max(dot(s.normal, i.viewDir), 0.0), fresnelPower);

    s.albedo = coreColor;
    s.roughness = 0.2;
    s.metallic = 0.0;
    s.emissive = glowColor * glow * (bands * 0.8 + fresnel);
}
