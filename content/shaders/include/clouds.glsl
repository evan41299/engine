// What the clouds are made of, shared by clouds.fs (the view) and cloud_shadow.fs (their shadows on the ground):
// up to three sky layers (each between two altitudes over a curved planet) and cloud banks (CloudBank entities:
// chains of soft capsules along their splines, anywhere in the world), all carved from the same tiling noise. A
// vast breakup noise clears whole regions of the layers so their shapes don't read as tiles; each layer reads the
// noise at its own offset so they don't line up. engine/render/Clouds.cpp fills these.
#include "color.glsl"

uniform sampler3D shapeNoise;  // RGBA: perlin-worley, then worley fbm at 1x / 2x / 4x frequency (tiles)
uniform sampler3D detailNoise; // RGB: worley fbm at 3 frequencies (tiles)
uniform vec3 cameraPos;
uniform vec4 sky;              // planet radius, fade-out distance (m), breakup 0..1, breakup size (m)
uniform vec4 shape;            // -, density (extinction scale), detail tile / shape tile, -
uniform vec4 look;             // detail erosion 0..1, base brightness 0..1, ambient scale, powder 0..1
#define MAX_LAYERS 3
uniform int layerCount;
uniform vec4 layerShape[MAX_LAYERS]; // bottom altitude, top altitude (m), coverage 0..1, type 0 flat .. 1 towering
uniform vec4 layerLook[MAX_LAYERS];  // density, shape tile size (m), anvil 0..1, -
uniform vec4 wind;             // xyz drift (m/s), time (s)

// Cloud banks: segments of soft capsules, grouped per bank (each bank's segments are contiguous).
#define MAX_BANKS 16
#define MAX_BANK_SEGMENTS 64
uniform int bankCount;
uniform vec4 bankBoxMin[MAX_BANKS]; // world box (xyz), first segment (w)
uniform vec4 bankBoxMax[MAX_BANKS]; // world box (xyz), one past the last segment (w)
uniform vec4 bankLook[MAX_BANKS];   // density, fill 0..1, detail erosion 0..1, noise tile size (m)
uniform vec4 bankForm[MAX_BANKS];   // flat bottoms 0..1, anvil 0..1 (tops spreading out), rain 0..1 (under it), -
uniform vec4 segA[MAX_BANK_SEGMENTS]; // start (xyz), half width there (w)
uniform vec4 segB[MAX_BANK_SEGMENTS]; // end (xyz), half width there (w)
uniform vec2 segHeight[MAX_BANK_SEGMENTS]; // half height at the start, at the end
uniform vec3 banksMin, banksMax;    // every bank's box together (empty: min > max)
uniform float rainWorld;            // World Settings > Weather rain (0: off), for the rain under the layers

const float kExtinction = 0.025; // per metre at density 1 (real cumulus ~0.02..0.1; less reads better at game scale)

float remap(float v, float a, float b, float c, float d) { return c + (v - a) / max(b - a, 1e-5) * (d - c); }

// Ray vs sphere centred at c: distances to entry/exit (exit < 0: missed or behind).
vec2 sphere(vec3 ro, vec3 rd, vec3 c, float r) {
    vec3 o = ro - c;
    float b = dot(o, rd), q = dot(o, o) - r * r, h = b * b - q;
    if (h < 0.0) return vec2(-1.0);
    h = sqrt(h);
    return vec2(-b - h, -b + h);
}

// Ray vs box: entry, exit (exit < entry: missed).
vec2 box(vec3 ro, vec3 rd, vec3 lo, vec3 hi) {
    vec3 inv = 1.0 / (abs(rd) + 1e-7) * sign(rd + 1e-9);
    vec3 a = (lo - ro) * inv, b = (hi - ro) * inv;
    vec3 n = min(a, b), f = max(a, b);
    return vec2(max(max(n.x, n.y), n.z), min(min(f.x, f.y), f.z));
}

vec3 planetCentre() { return vec3(cameraPos.x, -sky.x, cameraPos.z); } // under the camera: the layers curve away from it
float altitude(vec3 p) { return length(p - planetCentre()) - sky.x; }
float heightIn(vec3 p, int i) { return (altitude(p) - layerShape[i].x) / (layerShape[i].y - layerShape[i].x); } // 0 bottom .. 1 top

// The stretch of a ray inside layer i (the nearer one if it crosses twice); x >= y when it misses.
vec2 layerSpan(vec3 ro, vec3 rd, int i) {
    if (layerShape[i].z <= 0.0) return vec2(1.0, 0.0);
    vec3 c = planetCentre();
    vec2 inner = sphere(ro, rd, c, sky.x + layerShape[i].x), outer = sphere(ro, rd, c, sky.x + layerShape[i].y);
    float h = length(ro - c) - sky.x;
    if (h < layerShape[i].x) return vec2(inner.y, outer.y);                              // below: up through it
    if (h > layerShape[i].y) return vec2(outer.x, inner.x > 0.0 ? inner.x : outer.y);     // above: down into it
    return vec2(0.0, inner.x > 0.0 ? inner.x : outer.y);                                  // inside
}

// Rounded bottoms, tops that thin out: flat stratus (type 0) to towering cumulus (type 1).
float heightProfile(float h, float type) {
    float top = mix(0.3, 1.0, type);
    return smoothstep(0.0, 0.08, h) * (1.0 - smoothstep(top * mix(0.35, 0.65, type), top, h));
}

// Noise-carved density: billows from the base noise shaped by `profile` (0..1 where cloud may be), thinned to
// `coverage`, then wisps eaten out of the edges by the detail noise.
float carve(vec3 q, float tile, float profile, float coverage, float erosion, float h, bool detail) {
    vec4 n = textureLod(shapeNoise, q / tile, 0.0);
    float fbm = dot(n.gba, vec3(0.625, 0.25, 0.125));
    float base = remap(n.r, fbm - 1.0, 1.0, 0.0, 1.0) * profile;
    float d = clamp(remap(base, 1.0 - coverage, 1.0, 0.0, 1.0), 0.0, 1.0) * coverage;
    if (detail && d > 0.0 && erosion > 0.0) {
        vec3 dn = textureLod(detailNoise, q / (tile * shape.z), 0.0).rgb;
        float dfbm = dot(dn, vec3(0.625, 0.25, 0.125));
        float e = mix(dfbm, 1.0 - dfbm, clamp(h * 6.0, 0.0, 1.0)) * erosion; // wispy at the bottom, billowing above
        d = clamp(remap(d, e * 0.8, 1.0, 0.0, 1.0), 0.0, 1.0);
    }
    return d;
}

// How much of layer i covers the sky over xz (0..1): a slow worley field of clumps and gaps, thinned by the breakup.
float layerCoverage(vec2 xz, int i) {
    vec2 off = vec2(float(i) * 0.37, float(i) * 0.61); // each layer its own part of the noise
    float n = textureLod(shapeNoise, vec3(xz / (layerLook[i].y * 6.0) + off, 0.37 + off.x), 0.0).g; // explicit LOD: a ray march's neighbours aren't neighbours
    float coverage = clamp(remap(n, 1.0 - layerShape[i].z * 1.35, 1.0, 0.0, 1.0) + layerShape[i].z * 0.25, 0.0, 1.0);
    if (sky.z > 0.0) { // the breakup: whole regions clear, at a scale no tile repeats at
        float m = textureLod(shapeNoise, vec3(xz / sky.w + off * 3.0, 0.71), 0.0).r;
        coverage *= mix(1.0, smoothstep(0.3, 0.7, m), sky.z);
    }
    return coverage * step(0.001, layerShape[i].z);
}

float layerDensity(vec3 p, int i, bool detail, out float h) {
    h = heightIn(p, i);
    if (h < 0.0 || h > 1.0) return 0.0;
    vec2 off = vec2(float(i) * 0.37, float(i) * 0.61);
    float coverage = layerCoverage(p.xz, i);
    float anvil = layerLook[i].z;
    float profile = heightProfile(h, layerShape[i].w);
    if (anvil > 0.0) { // cumulonimbus: the tops don't thin out, they spread
        float top = smoothstep(0.55, 0.85, h) * anvil;
        profile = mix(profile, smoothstep(0.0, 0.08, h) * (1.0 - smoothstep(0.93, 1.0, h)), top);
        coverage = pow(coverage, mix(1.0, 0.45, top));
    }
    if (coverage <= 0.0) return 0.0;
    vec3 q = p + wind.xyz * wind.w + vec3(h * h * 600.0, 0.0, 0.0) * sign(wind.x) + vec3(off.x, 0.0, off.y) * layerLook[i].y; // wind, tops leaning downwind
    return carve(q, layerLook[i].y, profile, coverage, look.x, h, detail) * layerLook[i].x;
}

// The banks' density here, and how high up its bank the point is (0 bottom .. 1 top) for the sky light.
float bankDensity(vec3 p, bool detail, out float h) {
    h = 0.5;
    float dens = 0.0;
    for (int b = 0; b < bankCount; ++b) {
        if (any(lessThan(p, bankBoxMin[b].xyz)) || any(greaterThan(p, bankBoxMax[b].xyz))) continue;
        float s = -1.0, hb = 0.5; // the nearest capsule's shape value (negative: outside them all)
        for (int i = int(bankBoxMin[b].w); i < int(bankBoxMax[b].w); ++i) {
            vec3 a = segA[i].xyz, ab = segB[i].xyz - a;
            float t = clamp(dot(p - a, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
            float r = mix(segA[i].w, segB[i].w, t), hh = mix(segHeight[i].x, segHeight[i].y, t);
            vec3 d = p - (a + ab * t);
            float y = d.y / max(hh, 1e-3); // -1 bottom .. 1 top of the bank here
            float anvil = bankForm[b].y;
            float rt = max(r * mix(1.0, 0.6, anvil), 1e-3);                  // an anvil's tower is narrower
            float yb = y < 0.0 ? y * mix(1.0, 4.0, bankForm[b].x) : y;        // flat bottoms: the shape ends sooner below its centre
            float v = 1.0 - length(vec3(d.x / rt, yb, d.z / rt));
            if (anvil > 0.0) { // ...and a wide, flat shelf spreading from its top
                float ra = r * (1.0 + 1.3 * anvil);
                v = max(v, 1.0 - length(vec3(d.x / ra, (y - 0.85) / 0.17, d.z / ra)));
            }
            if (v > s) s = v, hb = clamp(0.5 + 0.5 * d.y / max(hh, 1e-3), 0.0, 1.0);
        }
        if (s <= -0.22) continue; // past where the billows could reach
        vec3 q = p + wind.xyz * wind.w * 0.5;
        // Billows: the noise pushes the smooth capsule surface in and out, so the outline isn't a sausage.
        vec4 bn = textureLod(shapeNoise, q / bankLook[b].w, 0.0);
        float z = (dot(bn, vec4(0.5, 0.25, 0.15, 0.1)) - 0.611) / 0.067; // the noise's mean and spread (CloudNoise)
        s += clamp(z * 0.12, -0.35, 0.22); // in and out; out by 0.22 at most: inside the box
        if (s <= 0.0) continue;
        float d = carve(q, bankLook[b].w * 0.5, smoothstep(0.0, 0.3, s), bankLook[b].y, bankLook[b].z, hb, detail) * bankLook[b].x;
        if (d > dens) dens = d, h = hb;
    }
    return dens;
}

// How hard it rains at p (0..1): under a raining CloudBank's footprint (below its top), and with the world's rain
// under the layers where they're thick (below their base).
float rainAt(vec3 p) {
    float r = 0.0, a = altitude(p);
    if (rainWorld > 0.0)
        for (int i = 0; i < layerCount; ++i)
            if (a < layerShape[i].x) r = max(r, rainWorld * smoothstep(0.35, 0.75, layerCoverage(p.xz, i)));
    for (int b = 0; b < bankCount; ++b) {
        if (bankForm[b].z <= 0.0 || p.y > bankBoxMax[b].y || any(lessThan(p.xz, bankBoxMin[b].xz)) || any(greaterThan(p.xz, bankBoxMax[b].xz))) continue;
        float s = -1.0;
        for (int i = int(bankBoxMin[b].w); i < int(bankBoxMax[b].w); ++i) { // across, ignoring height: its footprint
            vec2 a2 = segA[i].xz, ab = segB[i].xz - a2;
            float t = clamp(dot(p.xz - a2, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
            float base = mix(segA[i].y, segB[i].y, t) - mix(segHeight[i].x, segHeight[i].y, t) * 0.55; // a little up into it: it fades out behind its base
            float r2 = mix(segA[i].w, segB[i].w, t) * mix(0.9, 0.55, bankForm[b].y); // a storm rains from its tower
            s = max(s, (1.0 - length(p.xz - (a2 + ab * t)) / max(r2, 1e-3)) * smoothstep(0.0, r2 * 0.5, base - p.y)); // below its base
        }
        r = max(r, bankForm[b].z * smoothstep(-0.15, 0.6, s)); // soft edges
    }
    return r;
}

float cloudDensity(vec3 p, bool detail, out float h) {
    float best = 0.0, hi;
    h = 0.5;
    for (int i = 0; i < layerCount; ++i) {
        float d = layerDensity(p, i, detail, hi);
        if (d > best) best = d, h = hi;
    }
    if (bankCount > 0) {
        float d = bankDensity(p, detail, hi);
        if (d > best) best = d, h = hi;
    }
    return best;
}
