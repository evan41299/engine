// The engine's weather textures and what reads them (bound by MaterialLibrary: not material parameters, which is why
// they're here and not in weather.glsl's @params). Used by weather.glsl and the Snow material (the raised snow caps).
#include "frame.glsl"
#include "dither.glsl"
uniform sampler2D shelterMap;      // around the camera, the height of the highest surface over each spot + 10000 (Weather.cpp)
#ifdef WEATHER_TEXTURES // where unit 17 exists and the shader has a sampler to spare (MaterialLibrary)
uniform sampler2DArray weatherTex; // layers (engine:textures/weather): 0 ripples (r ring gradient, gb normal, a time offset),
                                   // 1 drops (rg normal, b time offset, a mask), 2 drips (rg normal, b streak, a column offset), 3 noise
#endif
// cloudShadowMap (lighting.glsl): its g is how hard it rains over each spot, when weather.z (Clouds.cpp)

float weatherTop(vec2 uv) { float v = texture(shelterMap, uv).r; return v > 0.0 ? v - 10000.0 : -1e9; } // stored + 10000 (0: nothing)

// 0 open sky .. 1 under cover. The shelter map is drawn along the rain like a shadow map (Weather.cpp), so one
// lookup covers a roof overhead and, with wind, a wall upwind. Tested a little out from the surface along its normal:
// a wall's windward face stays open, its lee and the floor under a roof don't.
float weatherShelter(vec3 p, vec3 n) {
    if (shelterArea.z <= 0.0) return 0.0;
    vec3 q = p + n * 0.35;
    vec2 slope = rainDir.xz / max(-rainDir.y, 0.05);
    vec2 uv = (q.xz + slope * q.y - shelterArea.xy) / shelterArea.z;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 0.0;
    vec2 t = 0.5 / vec2(textureSize(shelterMap, 0));
    float cover = 0.0; // four taps: soft drip lines
    for (int j = 0; j < 4; ++j) cover += smoothstep(0.05, 0.35, weatherTop(uv + t * vec2((j & 1) != 0 ? 1.0 : -1.0, j > 1 ? 1.0 : -1.0)) - q.y);
    return cover * 0.25;
}

float weatherHash(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.x + p.y) * p.z);
}

// How much snow lies here (0 or 1 per pixel): World Settings > Weather > Snow Cover on what faces the sky, broken up
// by `noise` (0..1) so it creeps in patchily, never under a roof; a dithered edge (crisp pixels, no blur), so it
// reads as pixel art at low render resolutions.
float snowCoverage(vec3 p, vec3 n, float noise) {
    float cover = snow.y;
    if (cover <= 0.0) return 0.0;
    float field = n.y + (noise - 0.5) * 0.4;             // flat tops first, then slopes; walls never (it doesn't stick)
    float edge = mix(1.05, 0.4, cover);
    float m = smoothstep(edge, edge + 0.12, field) * (1.0 - weatherShelter(p, n));
    return m >= 0.999 ? 1.0 : (m <= 0.001 ? 0.0 : step(ditherThreshold(gl_FragCoord.xy), m));
}

// Snow's look where `m` of it lies: white and matte, smoothed over the surface's bumps, and the odd single-pixel
// sparkle where the sun glints off a crystal (each sparkles from some angles only, so they twinkle as you move).
void snowLook(inout Surface s, SurfaceInput i, float m) {
    if (m <= 0.0) return;
    s.albedo = mix(s.albedo, vec3(0.86, 0.89, 0.94), m);
    s.roughness = mix(s.roughness, 0.8, m);
    s.metallic *= 1.0 - m;
    s.normal = normalize(mix(s.normal, i.normal, m * 0.8));
    vec3 cell = floor(i.worldPos * 30.0);
    float glint = step(0.993, weatherHash(cell)) * step(0.6, weatherHash(cell + floor(i.viewDir * 4.0) * 17.0));
    s.emissive += lightColor * (glint * m * max(dot(i.normal, -lightDir), 0.0) * 0.8);
}
