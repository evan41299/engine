// @params
// Weather on a material's surface: include this in a lit material (MasterLit does) and its parameters below join
// the material's own, so each material and instance picks how it reacts. The weather itself (how wet, the rain,
// what's sheltered) is the world's (World Settings > Weather; engine/render/Weather.cpp).
#include "frame.glsl"

// @group(Weather)
uniform bool weatherWet = true;        // @label(Gets Wet) darker and glossier in the rain, where the sky reaches it
uniform float weatherPorosity = 0.6;   // @range(0,1) @label(Porosity) how much darker it gets: soil, cloth, concrete 1 .. metal, glass, plastic 0
uniform float weatherGloss = 1.0;      // @range(0,1) @label(Wet Gloss) how glossy the water film makes it

uniform sampler2D shelterMap; // around the camera, the height of the highest surface over each spot (Weather.cpp)
#define WEATHER 1

// 0 open sky .. 1 under cover. Tested a little out from the surface along its normal, so walls stay open to the sky
// (straight down from them would find their own top) while floors under a roof don't.
float weatherShelter(vec3 p, vec3 n) {
    if (shelterArea.z <= 0.0) return 0.0;
    vec3 q = p + n * 0.35;
    vec2 uv = (q.xz - shelterArea.xy) / shelterArea.z;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return 0.0;
    vec2 t = 0.5 / vec2(textureSize(shelterMap, 0));
    float cover = 0.0; // four taps: soft drip lines
    for (int k = 0; k < 4; ++k) cover += smoothstep(0.05, 0.35, texture(shelterMap, uv + t * vec2((k & 1) != 0 ? 1.0 : -1.0, k > 1 ? 1.0 : -1.0)).r - 10000.0 - q.y); // stored + 10000 (0: nothing)
    return cover * 0.25;
}

void applyWeather(inout Surface s, SurfaceInput i) {
    float wet = weather.x;
    if (!weatherWet || wet <= 0.0) return;
    float facing = smoothstep(-0.3, 0.8, s.normal.y);  // tops soak, walls less, undersides barely
    wet *= mix(0.45, 1.0, facing) * (1.0 - weatherShelter(i.worldPos, i.normal));
    if (wet <= 0.0) return;
    float dark = wet * weatherPorosity * (1.0 - s.metallic);
    s.albedo *= mix(1.0, 0.4, dark);                             // water fills the pores: less light scatters back out
    s.albedo = mix(s.albedo, s.albedo * s.albedo * 2.0, dark * 0.3); // and a little more saturated
    float gloss = wet * weatherGloss;
    s.roughness = mix(s.roughness, min(s.roughness, 0.07), gloss); // a film of water on top
    s.normal = normalize(mix(s.normal, i.normal, gloss * 0.7));   // ...smoothing the small bumps
}
