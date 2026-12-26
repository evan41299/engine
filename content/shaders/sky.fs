#version 450
// Procedural sky: day/twilight/night gradient, sun disk and glow, the moon lit by the sun (so its
// phase and the side that's lit come out right on their own), stars and drifting clouds.
// Directions are world space: +Y up, north = -Z, east = +X. The renderer sets every uniform.
#include "include/color.glsl"
#include "include/noise.glsl"
#include "include/skyfog.glsl"

in vec3 vDir;
out vec4 finalColor;

uniform vec3 sunDir;      // toward the sun (unit)
uniform vec3 moonDir;     // toward the moon (unit)
uniform float sunSize;    // 1 = default disk
uniform float cloudCover; // 0 clear .. 1 overcast
uniform float overcast;   // 0 .. 1: the volumetric clouds shutting out the sun (SkyState::overcast): the glow greys over
uniform float cloudSpeed;
uniform float skyTime;    // seconds, for cloud drift and twinkle
uniform float exposure;
uniform int hdrOutput; // 1: linear HDR for the post chain
uniform float moonFraction; // lit part of the moon, 0 new .. 1 full (for its glow)
uniform int skyBodies;      // 0: leave out the sun and moon (disks and tight glow): GI adds them as lights
uniform float nightBrightness; // scales the night sky glow (1 default, 0 pitch black)
uniform float moonBrightness;  // scales the moon, its glow and the moonlit sky and clouds
uniform vec3 fogColor;         // linear (World Settings > Fog)
uniform float fogDensity, fogHeight;

const vec3 DAY_ZENITH = vec3(0.10, 0.28, 0.70);
const vec3 DAY_HORIZON = vec3(0.55, 0.70, 0.90);
const vec3 DUSK_HORIZON = vec3(1.00, 0.42, 0.16);
const vec3 NIGHT_ZENITH = vec3(0.010, 0.016, 0.045);  // starlight + airglow at nightBrightness 1
const vec3 NIGHT_HORIZON = vec3(0.030, 0.040, 0.075);

vec3 skyColor(vec3 d, float day, float dusk) {
    float up = clamp(d.y, 0.0, 1.0);
    float toHorizon = pow(1.0 - up, 3.0);
    vec3 zenith = mix(NIGHT_ZENITH * nightBrightness, DAY_ZENITH, day);
    vec3 horizon = mix(NIGHT_HORIZON * nightBrightness, DAY_HORIZON, day);
    // Twilight: the horizon glows orange, strongest on the sun's side.
    float sunSide = 0.5 + 0.5 * dot(normalize(vec3(d.x, 0.0, d.z) + 1e-5), normalize(vec3(sunDir.x, 0.0, sunDir.z) + 1e-5));
    horizon = mix(horizon, DUSK_HORIZON * (0.3 + 0.7 * sunSide), dusk * toHorizon);
    return mix(zenith, horizon, toHorizon);
}

float stars(vec3 d) {
    vec3 cell = floor(d * 180.0);
    float h = hash13(cell);
    if (h < 0.9975) return 0.0;
    vec3 center = (cell + hash33(cell)) / 180.0;
    float spot = smoothstep(0.004, 0.0, length(d - normalize(center)));
    float twinkle = 0.7 + 0.3 * sin(skyTime * 3.0 + h * 400.0);
    return spot * twinkle * (h - 0.9975) * 400.0;
}

// The moon as a small sphere lit from the sun's direction: phase and orientation come out right.
vec3 moonColor(vec3 d, out float mask) {
    const float radius = 0.035; // about 4x the real moon: reads better on screen
    vec3 m = normalize(moonDir);
    vec3 t = normalize(cross(abs(m.y) > 0.99 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0), m));
    vec3 b = cross(m, t);
    vec2 uv = vec2(dot(d, t), dot(d, b)) / radius;
    float r2 = dot(uv, uv);
    mask = smoothstep(1.0, 0.92, r2) * step(0.0, dot(d, m));
    if (mask <= 0.0) return vec3(0.0);
    vec3 normal = normalize(uv.x * t + uv.y * b - sqrt(max(1.0 - r2, 0.0)) * m); // faces us
    float lit = smoothstep(-0.05, 0.1, dot(normal, normalize(sunDir)));
    float maria = 0.75 + 0.25 * fbm(vec3(uv * 2.5, 1.7), 3);                    // dark "seas"
    return vec3(0.95, 0.93, 0.88) * maria * (lit * 1.6 * moonBrightness + 0.03); // + a hint of earthshine
}

float clouds(vec3 d, out float thickness) {
    thickness = 0.0;
    if (d.y <= 0.0) return 0.0;
    vec2 p = d.xz / (d.y + 0.08) * 1.6 + vec2(skyTime * 0.012 * cloudSpeed, skyTime * 0.004 * cloudSpeed);
    float n = fbm(vec3(p, skyTime * 0.002 * cloudSpeed), 5);
    float c = smoothstep(1.0 - cloudCover, 1.0 - cloudCover + 0.28, n);
    thickness = clamp((n - (1.0 - cloudCover)) * 2.5, 0.0, 1.0);
    return c * smoothstep(0.0, 0.12, d.y); // fade into the horizon haze
}

void main() {
    vec3 d = normalize(vDir);
    float sunUp = sunDir.y;
    float day = smoothstep(-0.12, 0.2, sunUp);
    float dusk = 1.0 - smoothstep(0.0, 0.3, abs(sunUp + 0.03));
    float night = 1.0 - smoothstep(-0.18, -0.02, sunUp);

    vec3 color = skyColor(d, day, dusk);
    float cosSun = dot(d, normalize(sunDir));

    // Sun: glow around it (always), disk (above the horizon only).
    float bodies = skyBodies != 0 ? 1.0 : 0.0;
    color += mix(vec3(1.0, 0.55, 0.25), vec3(1.0, 0.9, 0.7), day) * (pow(max(cosSun, 0.0), 12.0) * 0.25 + pow(max(cosSun, 0.0), 300.0) * 1.5 * bodies) *
             smoothstep(-0.25, 0.0, sunUp);
    float sunRadius = 0.012 * sunSize;
    float disk = smoothstep(cos(sunRadius), cos(sunRadius * 0.85), cosSun);

    // Night sky.
    color += vec3(stars(d)) * night * step(0.0, d.y);
    float moonMask;
    vec3 moon = moonColor(d, moonMask);
    float cosMoon = max(dot(d, normalize(moonDir)), 0.0);
    float moonLight = moonBrightness * moonFraction * smoothstep(-0.05, 0.1, moonDir.y) * night; // how much the moon lights the sky
    color += vec3(0.5, 0.55, 0.7) * pow(cosMoon, 600.0) * 0.25 * moonLight * step(0.0, d.y) * bodies;
    color += vec3(0.20, 0.27, 0.45) * (0.08 + 0.25 * pow(cosMoon, 6.0)) * moonLight * step(0.0, d.y); // moonlit sky (kept for GI)

    // Clouds in front of the stars and moon, behind the sun's glare.
    float thickness;
    float cover = clouds(d, thickness);
    vec3 nightCloud = vec3(0.02, 0.025, 0.04) * nightBrightness + vec3(0.10, 0.11, 0.15) * moonLight;
    vec3 lightCol = mix(nightCloud, mix(vec3(1.0, 0.55, 0.35), vec3(1.0), day), max(day, dusk * 0.6));
    vec3 cloud = mix(lightCol, lightCol * 0.45, thickness) + pow(max(cosSun, 0.0), 6.0) * 0.4 * day;
    color = mix(color, moon, moonMask * (1.0 - cover) * step(0.0, d.y) * bodies);
    color += vec3(30.0, 26.0, 20.0) * disk * step(0.0, d.y) * (1.0 - cover * 0.9) * smoothstep(-0.02, 0.02, sunUp) * bodies;
    color = mix(color, cloud, cover * 0.95);
    // Under a volumetric overcast the sky behind and below the clouds (to the horizon, where they fade into haze) is
    // the deck's flat grey: no sunset glow or sun disk coming through.
    vec3 deck = mix(nightCloud, mix(vec3(0.36, 0.33, 0.34), vec3(0.58, 0.60, 0.64), day), max(day, dusk * 0.6));
    color = mix(color, deck, overcast);

    // Below the horizon: ground, fading into the horizon color.
    vec3 ground = mix(vec3(0.01, 0.01, 0.012) * nightBrightness, vec3(0.07, 0.068, 0.065), day);
    color = mix(color, ground, smoothstep(0.0, -0.05, d.y));
    color = mix(color, fogColor, skyFogAmount(d, fogDensity, fogHeight));

    finalColor = vec4(hdrOutput != 0 ? color : toSrgb(tonemapAces(color * exposure)), 1.0);
}
