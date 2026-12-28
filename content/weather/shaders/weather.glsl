// @params
// Weather on a material's surface: include this in a lit material (MasterLit does) and its parameters below join
// the material's own, so each material and instance picks how it reacts. The weather itself (how wet, the rain,
// what's sheltered) is the world's (World Settings > Weather; engine/render/Weather.cpp).
#include "engine:shaders/include/frame.glsl"

// @group(Weather)
uniform bool weatherSnow = true;       // @label(Gets Snow) white where it lies (World Settings > Weather > Snow Cover), facing the sky
uniform bool weatherSnowSticks = false; // @label(Snow Moves With It) its snow patches ride along as it moves and turns (props that move); off: they stay put in the world, matching what's around
uniform bool weatherWet = true;        // @label(Gets Wet) darker and glossier in the rain, where the sky reaches it
uniform float weatherPorosity = 0.6;   // @range(0,1) @label(Porosity) how much darker it gets: soil, cloth, concrete 1 .. metal, glass, plastic 0
uniform float weatherGloss = 1.0;      // @range(0,1) @label(Wet Gloss) how glossy the water film makes it
uniform bool weatherRipples = true;    // @label(Ripples) rings where drops land on flat ground (strongest in puddles)
uniform bool weatherPuddles = false;   // @label(Puddles) water pools on flat open ground as it gets wet (floors, roads)
uniform float weatherPuddleAmount = 0.5; // @range(0,1) @label(Puddle Amount) how much of the ground they cover when soaked
uniform float weatherPuddleSize = 3.0; // @range(0.5,20) @label(Puddle Edge Detail) how far apart the wobbles in their edges are, in metres (where they lie follows the snow's patches: World Settings > Weather > Patch Size)
uniform bool weatherDrops = false;     // @label(Drops) beads of water landing on it, staying while it's wet (props)
uniform float weatherDropSize = 1.0;   // @range(0.25,4) @label(Drop Size) how big the beads are (1: real raindrops)
uniform bool weatherDrips = false;     // @label(Drips) water running down its sides
uniform float weatherDripSize = 1.0;   // @range(0.25,4) @label(Drip Size) how wide the rivulets are, and how far apart

#include "weather_maps.glsl"
#define WEATHER 1

// How hard it rains here, 0..1: the world's rain, or the clouds' rain mask (Only Under Clouds, raining CloudBanks).
float weatherRain(vec3 p) {
    if (weather.z <= 0.0) return weather.y;
    vec2 uv = (p.xz - cloudShadowArea.xy) / cloudShadowArea.z;
    return any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) ? 0.0 : texture(cloudShadowMap, uv).g;
}

#ifdef WEATHER_TEXTURES
// Rings spreading from where drops land (two offset layers hide the loop), as a slope in the plane; 0 at rain 0.
vec2 weatherRipple(vec2 uv, float rain, float t) {
    vec2 slope = vec2(0.0);
    for (int k = 0; k < 2; ++k) {
        vec4 r = texture(weatherTex, vec3(uv + vec2(0.37, 0.71) * float(k), 0.0));
        float phase = fract(t * 1.2 + r.a + float(k) * 0.5);
        float fade = clamp(rain * 0.8 + 0.2 - phase, 0.0, 1.0);               // grows then fades; at light rain, few and short
        float ring = sin(clamp((phase - 1.0 + r.r) * 20.0, 0.0, 5.0) * 3.14159); // a few crests chasing outward
        slope += (r.gb * 2.0 - 1.0) * ring * fade;
    }
    return slope * step(0.001, rain);
}

#endif

// Adds a slope (along tangent t, bitangent b) to a normal.
vec3 weatherBend(vec3 n, vec3 t, vec3 b, vec2 slope) { return normalize(n + t * slope.x + b * slope.y); }

void applyWeather(inout Surface s, SurfaceInput i) {
    // Snow first: where it lies, nothing below it gets wet.
    float snowed = 0.0;
    if (weatherSnow && snow.y > 0.0) {
        vec3 at = weatherSnowSticks ? i.objectPos : i.worldPos, facing = weatherSnowSticks ? i.localNormal : i.normal;
        float noise = snowPatchNoise(at);
        snowed = snowCoverage(i.worldPos, i.normal, noise, snowPatchNoise(at, facing));
        snowLook(s, i, snowed);
        if (snowed >= 1.0) return;
    }
    float wet = weather.x * (1.0 - snowed), rainNow = weather.y * (1.0 - snowed);
    if (!weatherWet || (wet <= 0.0 && rainNow <= 0.0 && weather.z <= 0.0)) return; // weather off: one uniform branch
    float open = 1.0 - weatherShelter(i.worldPos, i.normal);
    if (open <= 0.0) return;
    vec3 p = i.worldPos, n = i.normal;
    float up = smoothstep(0.75, 0.97, n.y);           // flat and facing the sky: where water pools and rings show
    float facing = smoothstep(-0.3, 0.8, s.normal.y); // tops soak, walls less, undersides barely
    float rain = weatherRain(p) * open;
    if (weather.z > 0.0) wet *= smoothstep(0.0, 0.3, weatherRain(p)); // under clouds: dry where it isn't raining
    wet *= mix(0.45, 1.0, facing) * open;
#ifdef WEATHER_TEXTURES
    bool fx = weather.w > 0.0;                        // the textures are bound
#else
    const bool fx = false;
#endif

    // Puddles: noise thresholded by how soaked it is, on flat open ground. The snow's patch noise, so they fill where it
    // lay longest (melt water: the last patches turn into puddles), its edges wobbled by a finer octave.
    float puddle = 0.0;
#ifdef WEATHER_TEXTURES
    if (fx && weatherPuddles && up > 0.0) {
        float field = snowPatchNoise(p) + (texture(weatherTex, vec3(p.xz / weatherPuddleSize * 0.9 + 0.3, 3.0)).g - 0.5) * 0.15;
        float fill = wet * weatherPuddleAmount;
        // The field's spread (measured on the noise): about 0.677 - 0.464 c leaves a share c of the ground above it.
        float edge = 0.677 - 0.464 * fill * 0.5; // soaked with Puddle Amount 1: half the ground under water
        puddle = smoothstep(edge, edge + 0.012, field) * up;                       // a sharp waterline
        wet = max(wet, smoothstep(edge - 0.05, edge, field) * up);                 // soaked ground around them
    }
#endif

    if (wet > 0.0) { // the film of water: darker, glossier, smoother
        float dark = wet * weatherPorosity * (1.0 - s.metallic);
        s.albedo *= mix(1.0, 0.4, dark);
        s.albedo = mix(s.albedo, s.albedo * s.albedo * 2.0, dark * 0.3);
        float gloss = wet * weatherGloss;
        s.roughness = mix(s.roughness, max(s.roughness * 0.4, 0.18), gloss); // glossy, but its texture still breaks it up
        s.normal = normalize(mix(s.normal, n, gloss * 0.4));
    }
    if (puddle > 0.0) { // standing water: a flat mirror over darkened ground, rippled where bodies move through (the interaction map)
        s.albedo *= mix(1.0, 0.55, puddle);
        s.roughness = mix(s.roughness, 0.02, puddle);
        s.metallic = mix(s.metallic, 0.0, puddle);
        s.normal = normalize(mix(s.normal, n, puddle));
        s.normal = weatherBend(s.normal, vec3(1, 0, 0), vec3(0, 0, 1), -interactionWaterSlope(p) * puddle * 4.0);
    }
#ifdef WEATHER_TEXTURES
    if (!fx) return;
    float t = i.time;
    // Ripples, drops and drips are real water: the same size on a pebble as on a building (world space, no scale).

    if (weatherRipples && up > 0.0 && rain > 0.0) { // on puddles full strength, on wet ground they read as splash marks
        vec2 slope = weatherRipple(p.xz * 0.5, rain, t);
        s.normal = weatherBend(s.normal, vec3(1, 0, 0), vec3(0, 0, 1), slope * up * mix(0.25, 0.9, puddle));
    }
    if (weatherDrops && n.y > -0.3 && wet > 0.0) { // beads: whole drops, never shrinking
        // In the object's own space at real size: the beads ride along on something that moves, none bigger on a
        // scaled-up prop. (Which face: the object's axes; the slope goes on the world-space surface.)
        vec3 o = i.objectPos, a = abs(i.localNormal);
        bool top = a.y >= a.x && a.y >= a.z;
        vec2 uv = (top ? o.xz : a.x > a.z ? o.zy : o.xy) * (1.2 / max(weatherDropSize, 0.05));
        vec3 tx = abs(n.y) > 0.9 ? vec3(1, 0, 0) : normalize(vec3(-n.z, 0.0, n.x)), ty = normalize(cross(n, tx));
        vec4 d = texture(weatherTex, vec3(uv, 1.0));
        // Raining: each spot gets a drop for a stretch of its cycle (its time offset), a new one landing as the old one
        // runs off; heavier rain, more of them at once. Stopped: the ones there stay, the last fewer as it dries.
        float life = fract(t * 0.12 + d.b);
        float raining = smoothstep(1.0, 0.95, life / mix(0.35, 0.9, rain)) * smoothstep(0.0, 0.02, life);
        float lingering = step(d.b, wet * 0.6);
        float bead = d.a * mix(lingering, raining, smoothstep(0.0, 0.1, rain)) * (top ? 1.0 : 0.6);
        s.normal = weatherBend(s.normal, tx, ty, (d.rg * 2.0 - 1.0) * bead * 3.0);
        s.roughness = mix(s.roughness, 0.02, bead);
        s.albedo *= mix(1.0, 0.55, bead); // a bead's lens: darker in the middle, its rim catching the light
    }
    if (weatherDrips && abs(n.y) < 0.7 && rain > 0.0) { // down the sides: streaks whose heads run down, each column at its own pace
        vec3 tx = normalize(vec3(-n.z, 0.0, n.x));
        // Object space at real size, so they ride along on moving props; down is the world's (objectUp).
        vec3 up = i.objectUp, across = cross(i.localNormal, up);
        across = dot(across, across) > 1e-4 ? normalize(across) : vec3(1.0, 0.0, 0.0);
        vec2 uv = vec2(dot(i.objectPos, across), dot(i.objectPos, up)) * (0.6 / max(weatherDripSize, 0.05));
        vec4 d = texture(weatherTex, vec3(uv, 2.0));
        float f = fract(uv.y * 0.5 + t * (0.25 + 0.3 * d.a) + d.a * 7.0);
        float drip = d.b * pow(1.0 - f, 5.0) * smoothstep(0.0, 0.3, rain) * (1.0 - abs(n.y) / 0.7);
        s.normal = weatherBend(s.normal, tx, vec3(0, 1, 0), (d.rg * 2.0 - 1.0) * drip * 2.0);
        s.roughness = mix(s.roughness, 0.03, drip); // a glossy rivulet, catching the light
        s.albedo *= mix(1.0, 0.85, drip);
    }
#endif
}
