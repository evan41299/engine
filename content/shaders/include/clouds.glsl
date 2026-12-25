// What the clouds are made of, shared by clouds.fs (the view) and cloud_shadow.fs (their shadows on the ground):
// the sky layer (between two altitudes over a curved planet, broken up by noise) and cloud banks (CloudBank
// entities: chains of soft capsules along their splines, anywhere in the world), both eroded by the same tiling
// noise. engine/render/Clouds.cpp fills these.
#include "color.glsl"

uniform sampler3D shapeNoise;  // RGBA: perlin-worley, then worley fbm at 1x / 2x / 4x frequency (tiles)
uniform sampler3D detailNoise; // RGB: worley fbm at 3 frequencies (tiles)
uniform vec3 cameraPos;
uniform vec4 layer;            // bottom altitude, top altitude, planet radius, fade-out distance (m)
uniform vec4 shape;            // layer coverage 0..1 (0: no layer), density (extinction scale), shape tile size (m), detail tile size (m)
uniform vec4 look;             // detail erosion 0..1, cloud type 0 flat .. 1 towering, ambient scale, powder 0..1
uniform vec4 wind;             // xyz drift (m/s), time (s)

// Cloud banks: segments of soft capsules, grouped per bank (each bank's segments are contiguous).
#define MAX_BANKS 16
#define MAX_BANK_SEGMENTS 64
uniform int bankCount;
uniform vec4 bankBoxMin[MAX_BANKS]; // world box (xyz), first segment (w)
uniform vec4 bankBoxMax[MAX_BANKS]; // world box (xyz), one past the last segment (w)
uniform vec4 bankLook[MAX_BANKS];   // density, fill 0..1, detail erosion 0..1, noise tile size (m)
uniform float bankBase[MAX_BANKS];  // 0 round .. 1 flat bottoms
uniform vec4 segA[MAX_BANK_SEGMENTS]; // start (xyz), half width there (w)
uniform vec4 segB[MAX_BANK_SEGMENTS]; // end (xyz), half width there (w)
uniform vec2 segHeight[MAX_BANK_SEGMENTS]; // half height at the start, at the end
uniform vec3 banksMin, banksMax;    // every bank's box together (empty: min > max)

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

vec3 planetCentre() { return vec3(cameraPos.x, -layer.z, cameraPos.z); } // under the camera: the layer curves away from it
float heightIn(vec3 p) { return (length(p - planetCentre()) - layer.z - layer.x) / (layer.y - layer.x); } // 0 bottom .. 1 top

// The stretch of a ray inside the layer (the nearer one if it crosses twice); x >= y when it misses.
vec2 layerSpan(vec3 ro, vec3 rd) {
    if (shape.x <= 0.0) return vec2(1.0, 0.0);
    vec3 c = planetCentre();
    vec2 inner = sphere(ro, rd, c, layer.z + layer.x), outer = sphere(ro, rd, c, layer.z + layer.y);
    float h = length(ro - c) - layer.z;
    if (h < layer.x) return vec2(inner.y, outer.y);                                        // below: up through it
    if (h > layer.y) return vec2(outer.x, inner.x > 0.0 ? inner.x : outer.y);               // above: down into it
    return vec2(0.0, inner.x > 0.0 ? inner.x : outer.y);                                    // inside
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
        vec3 dn = textureLod(detailNoise, q / (tile * shape.w / shape.z), 0.0).rgb;
        float dfbm = dot(dn, vec3(0.625, 0.25, 0.125));
        float e = mix(dfbm, 1.0 - dfbm, clamp(h * 6.0, 0.0, 1.0)) * erosion; // wispy at the bottom, billowing above
        d = clamp(remap(d, e * 0.8, 1.0, 0.0, 1.0), 0.0, 1.0);
    }
    return d;
}

float layerDensity(vec3 p, bool detail, out float h) {
    h = heightIn(p);
    if (shape.x <= 0.0 || h < 0.0 || h > 1.0) return 0.0;
    float n = texture(shapeNoise, vec3(p.xz / (shape.z * 6.0), 0.37)).g; // a slow worley field: clumps and gaps
    float coverage = clamp(remap(n, 1.0 - shape.x * 1.35, 1.0, 0.0, 1.0) + shape.x * 0.25, 0.0, 1.0);
    vec3 q = p + wind.xyz * wind.w + vec3(h * h * 600.0, 0.0, 0.0) * sign(wind.x); // wind, tops leaning downwind
    return carve(q, shape.z, heightProfile(h, look.y), coverage, look.x, h, detail);
}

// The banks' density here, and how high up its bank the point is (0 bottom .. 1 top) for the sky light.
float bankDensity(vec3 p, bool detail, out float h) {
    h = 0.5;
    float dens = 0.0;
    for (int b = 0; b < bankCount; ++b) {
        if (any(lessThan(p, bankBoxMin[b].xyz)) || any(greaterThan(p, bankBoxMax[b].xyz))) continue;
        float s = 0.0, hb = 0.5;
        for (int i = int(bankBoxMin[b].w); i < int(bankBoxMax[b].w); ++i) {
            vec3 a = segA[i].xyz, ab = segB[i].xyz - a;
            float t = clamp(dot(p - a, ab) / max(dot(ab, ab), 1e-4), 0.0, 1.0);
            float r = mix(segA[i].w, segB[i].w, t), hh = mix(segHeight[i].x, segHeight[i].y, t);
            vec3 d = p - (a + ab * t);
            float y = d.y / max(hh, 1e-3);
            if (y < 0.0) y *= mix(1.0, 4.0, bankBase[b]); // flat bottoms: the shape ends sooner below its centre
            float v = 1.0 - length(vec3(d.x / max(r, 1e-3), y, d.z / max(r, 1e-3)));
            if (v > s) s = v, hb = clamp(0.5 + 0.5 * d.y / max(hh, 1e-3), 0.0, 1.0);
        }
        if (s <= -0.35) continue; // past where the billows could reach
        vec3 q = p + wind.xyz * wind.w * 0.5;
        // Billows: the noise pushes the smooth capsule surface in and out, so the outline isn't a sausage.
        vec4 bn = textureLod(shapeNoise, q / bankLook[b].w, 0.0);
        s += (dot(bn, vec4(0.5, 0.25, 0.15, 0.1)) - 0.5) * 0.7;
        if (s <= 0.0) continue;
        float d = carve(q, bankLook[b].w * 0.5, smoothstep(0.0, 0.3, s), bankLook[b].y, bankLook[b].z, hb, detail) * bankLook[b].x;
        if (d > dens) dens = d, h = hb;
    }
    return dens;
}

float cloudDensity(vec3 p, bool detail, out float h) {
    float hl, hb;
    float l = layerDensity(p, detail, hl);
    float b = bankCount > 0 ? bankDensity(p, detail, hb) : 0.0;
    h = b > l ? hb : hl;
    return max(l, b);
}
