// The engine's weather textures and what reads them (bound by MaterialLibrary: not material parameters, which is why
// they're here and not in weather.glsl's @params). Used by weather.glsl and the Snow material (the raised snow caps).
#include "engine:shaders/include/frame.glsl"
#include "engine:shaders/include/dither.glsl"
#include "trail.glsl"
uniform sampler2D shelterMap;      // around the camera, the height of the highest surface over each spot + 10000 (Weather.cpp)
#ifdef WEATHER_TEXTURES // where unit 17 exists and the shader has a sampler to spare (MaterialLibrary)
uniform sampler2DArray weatherTex; // layers (engine:weather/textures): 0 ripples (r ring gradient, gb normal, a time offset),
                                   // 1 drops (rg normal, b time offset, a mask), 2 drips (rg normal, b streak, a column offset), 3 noise
#endif
// cloudShadowMap (lighting.glsl): its g is how hard it rains over each spot, when weather.z (Clouds.cpp)

float weatherTop(vec2 uv) { float v = texture(shelterMap, uv).r; return v > 0.0 ? v - 10000.0 : -1e9; } // stored + 10000 (0: nothing)

// 0 open sky .. 1 under cover. The shelter map is drawn along the rain like a shadow map (Weather.cpp), so one
// lookup covers a roof overhead and, with wind, a wall upwind. Tested a little out from the surface along its normal:
// a wall's windward face stays open, its lee and the floor under a roof don't.
float weatherShelterAbove(vec3 p, vec3 n, float lo, float hi) { // cover ramps in as what's over it stands lo..hi m above
    if (shelterArea.z <= 0.0) return 0.0;
    vec3 q = p + n * 0.35;
    vec2 slope = rainDir.xz / max(-rainDir.y, 0.05);
    vec2 uv = (q.xz + slope * q.y - shelterArea.xy) / shelterArea.z;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 0.0;
    vec2 t = 0.5 / vec2(textureSize(shelterMap, 0));
    float cover = 0.0; // four taps: soft drip lines
    for (int j = 0; j < 4; ++j) cover += smoothstep(lo, hi, weatherTop(uv + t * vec2((j & 1) != 0 ? 1.0 : -1.0, j > 1 ? 1.0 : -1.0)) - q.y);
    return cover * 0.25;
}
// 1 when there's a roof straight overhead (0.6 to 6.6 m up), not just a wall upwind. The map is drawn along the falling
// rain, so what's straight over p at height h sits in the map at p.xz + slope * h: up p's column a step at a time,
// a top found at about the height being looked at is overhead; a wall upwind only matches within a few cm.
float weatherRoof(vec3 p) {
    if (shelterArea.z <= 0.0) return 0.0;
    vec2 slope = rainDir.xz / max(-rainDir.y, 0.05);
    for (int k = 0; k < 10; ++k) { // 0.6 m up and over (a curb beside it isn't a roof), every 0.6 m
        float h = p.y + 0.9 + 0.6 * float(k);
        vec2 uv = (p.xz + slope * h - shelterArea.xy) / shelterArea.z;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 0.0;
        float v = texelFetch(shelterMap, ivec2(uv * vec2(textureSize(shelterMap, 0))), 0).r; // unfiltered: an edge's blend isn't a top
        if (v > 0.0 && abs(v - 10000.0 - h) < 0.31) return 1.0;
    }
    return 0.0;
}
float weatherShelter(vec3 p, vec3 n) { return weatherShelterAbove(p, n, 0.05, 0.35); }

float weatherHash(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.x + p.y) * p.z);
}

// The noise that breaks the snow into patches (0..1), tiled by World Settings > Weather > Patch Size (snowStyle.z: 1 the
// default, larger: bigger patches). The painted snow and the caps on it use the same, so they line up.
float snowPatchNoiseOn(vec3 p, vec2 plane) {
    float k = 1.0 / max(snowStyle.z, 0.05);
#ifdef WEATHER_TEXTURES
    if (weather.w > 0.0) return texture(weatherTex, vec3(plane * (0.35 * k), 3.0)).r;
#endif
    return weatherHash(floor(p * (3.0 * k)));
}
float snowPatchNoise(vec3 p) { return snowPatchNoiseOn(p, p.xz); }
// ...mapped on the surface's own plane (a wall's patches aren't streaks down it).
float snowPatchNoise(vec3 p, vec3 n) {
    vec3 a = abs(n);
    return snowPatchNoiseOn(p, a.y >= max(a.x, a.z) ? p.xz : (a.x > a.z ? p.zy : p.xy));
}

// How much snow lies here, smoothly (0..1), where it falls freely: World Settings > Weather > Snow Cover on what
// faces the sky, broken up by `noise` (0..1) so it creeps in patchily. Kept off by what's well overhead along the
// falling snow (a roof, an awning, a wall upwind in the wind: 0.6 m and more above), not by a crate or a barrel beside
// it: snow settles right up to them. The raised snow caps stand where this is full.
float snowAmount(vec3 p, vec3 n, float noise) {
    float cover = snow.y;
    if (cover <= 0.0) return 0.0;
    float field = n.y + (noise - 0.5) * 0.4;             // flat tops first, then slopes; walls never (they get snowPatches)
    float edge = mix(1.25, 0.4, cover); // at 0 above the most the field reaches (1.2): fades out to none, no snap
    return smoothstep(edge, edge + max(snowStyle.w, 0.01), field) * (1.0 - weatherShelterAbove(p, n, 0.6, 1.4));
}
// Snow blown where it can't fall freely: plastered on walls and the sides of things, thickest on the side the wind
// blows at (rainDir.w: its speed; from about 4 m/s fully one-sided), and dusted over the spots the wind keeps it off
// (in the lee of a wall), but not under a roof. Flat (painted only, never raised), patchy by the same noise: World
// Settings > Weather > Side Snow (snow.w, 0..2: at 1 the windward sides are about covered, at 2 every side mostly is).
// `wallNoise`: the patch noise on the surface's own plane (snowPatchNoise(p, n), or in the object's space: it moves with it).
float snowPatches(vec3 p, vec3 n, float noise, float wallNoise) {
    float amount = snow.w * snow.y;
    if (amount <= 0.0 || n.y < -0.3) return 0.0;
    vec2 wind = rainDir.xz;
    float wl = length(wind);
    float facing = wl > 1e-4 ? dot(n.xz, -wind / wl) : 0.0; // 1: square into the wind
    float lean = clamp(rainDir.w / 4.0, 0.0, 1.0);
    float wall = 1.0 - smoothstep(0.55, 0.8, n.y);           // how much it's a side, not a top
    float side = wall * mix(1.0, max(clamp(facing * 1.2, 0.0, 1.0), 0.25), lean); // the lee sides some too
    float lee = (1.0 - wall) * weatherShelterAbove(p, n, 0.6, 1.4);
    float a = amount * max(side, lee);
    if (a <= 0.0) return 0.0;
    if (wall > 0.5) noise = wallNoise;
    float m = smoothstep(1.0 - a, 1.0 - a + 0.25, noise) * clamp(snowSide.x, 0.0, 1.0); // Side Snow Intensity: dithered thinner
    return m > 0.0 ? m * (1.0 - weatherRoof(p + n * 0.2)) : 0.0;
}
// ...as pixels: 0 or 1, a dithered edge (crisp, no blur), so it reads as pixel art at low render resolutions.
float snowCoverage(vec3 p, vec3 n, float noise, float wallNoise) {
    float m = max(snowAmount(p, n, noise), snowPatches(p, n, noise, wallNoise));
    m *= 1.0 - trampleParams.y * trailPressedSoft(p, gl_FragCoord.xy); // trampled: packed thin, the ground showing through (dithered)
    return m >= 0.999 ? 1.0 : (m <= 0.001 ? 0.0 : step(ditherThreshold(gl_FragCoord.xy), m));
}

// Snow's look where `m` of it lies: white and matte, smoothed over the surface's bumps, and the odd single-pixel
// sparkle where the sun glints off a crystal (each sparkles from some angles only, so they twinkle as you move).
void snowLook(inout Surface s, SurfaceInput i, float m) {
    if (m <= 0.0) return;
    // Packed where something went through (the trail map): World Settings > Weather > Trampled Color, its edge blended
    // over Trampled Edge, dithered (pixel art) or smooth.
    float t = trailPressedSoft(i.worldPos, gl_FragCoord.xy);
    if (trampleParams.x > 0.5) t = step(ditherThreshold(gl_FragCoord.xy) + 1e-4, t);
    s.albedo = mix(s.albedo, mix(vec3(0.86, 0.89, 0.94), trample.rgb, t), m);
    s.roughness = mix(s.roughness, 0.8, m);
    s.metallic *= 1.0 - m;
    s.normal = normalize(mix(s.normal, i.normal, m * 0.8));
    vec3 cell = floor(i.worldPos * 30.0);
    float glint = step(0.993, weatherHash(cell)) * step(0.6, weatherHash(cell + floor(i.viewDir * 4.0) * 17.0));
    s.emissive += lightColor * (glint * m * max(dot(i.normal, -lightDir), 0.0) * 0.8);
}
