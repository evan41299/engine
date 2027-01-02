// Global illumination lookup (SwaGI probes), shared by the lit shader and the half-resolution GI pass.
// Needs the swaggi* uniforms (MaterialLibrary / GIResolve set them).
#include "swaggi:swaggi.glsl"

uniform float giIntensity; // the project's GI intensity
uniform vec3 giFocus;      // where the probe windows were centred (the camera, when the probes were packed)

// Cells from p to the edge of level l's box around giFocus (negative outside). The windows themselves
// jump a whole cell when the camera crosses one, so weights measured from their edges popped (a
// surface brightened in one step as the fine level took it over); measured from the focus, which
// moves smoothly, they change a little every frame instead.
float giCoverage(int l, vec3 p) {
    vec3 e = (vec3(swaggiProbeDim) * 0.5 - 1.0) - abs(p - giFocus) / swaggiLevelSpacing[l];
    return min(min(e.x, e.y), e.z);
}
// Level l's share at p: 1 near the focus, 0 before its box ends. Across it fades with the round distance over
// swaggiLevelFade cells, so the change of level is no straight line down a wall; up and down it's its own, shorter
// fade (the windows are few cells tall: a long one left the floor and ceiling around you to the coarse levels).
// Eased at both ends: a linear ramp shows as a crease.
// The last level keeps going to its final cell: what follows is only the plain ambient, which knows no walls.
float giLevelWeight(int l, vec3 p) {
    float fade = l == swaggiLevelCount - 1 ? min(swaggiLevelFade, 1.0) : swaggiLevelFade;
    vec3 d = abs(p - giFocus) / swaggiLevelSpacing[l], e = vec3(swaggiProbeDim) * 0.5 - 1.0;
    float side = clamp((min(e.x, e.z) - length(d.xz)) / max(fade, 1e-3), 0.0, 1.0);
    float up = clamp((e.y - d.y) / clamp(swaggiLevelFade, 1e-3, 1.0), 0.0, 1.0);
    return smoothstep(0.0, 1.0, side) * smoothstep(0.0, 1.0, up);
}
// 1 where the level has probes around p (fading out over the cell past its box), else 0.
float giInside(int l, vec3 p) { return clamp(giCoverage(l, p) + 1.0, 0.0, 1.0); }

// Indirect irradiance at a surface, levels blended finest first (SwaGI's swaggiIndirectIrradiance,
// with three changes):
//  - Level weights come from the distance to the focus (giCoverage), not the window edges: no pops.
//  - A coarse level whose leak check doubts a point hands its share to the finer level, but only where
//    the finer level has probes: outside its window it would only stretch its edge probes, so distant
//    surfaces changed whenever the camera moved a cell (flicker far away).
//  - Past the coarsest window there is no probe data: fade to `fallback` (the plain ambient's
//    irradiance) instead of stretching the coarse level's edge.
// Level l contributes s_l * (1 - k) and the coarser ones the rest, k = (1 - fade_l) * trust_{l+1}; a
// level with fade 1 needs nothing coarser, so near the camera this is one level of lookups.
vec3 giIrradiance(vec3 pos, vec3 n, vec3 fallback) {
    int last = swaggiLevelCount - 1;
    vec4 s = swaggiSampleLevel(0, pos, n);
    vec3 acc = vec3(0.0);
    float carry = 1.0;
    for (int l = 0; l < last; ++l) {
        float w = giLevelWeight(l, pos);
        if (w >= 0.9999) return (acc + carry * s.rgb) * giIntensity;
        vec4 coarser = swaggiSampleLevel(l + 1, pos, n);
        float k = (1.0 - w) * mix(1.0, coarser.a, giInside(l, pos));
        acc += carry * (1.0 - k) * s.rgb;
        carry *= k;
        s = coarser;
    }
    vec3 coarsest = mix(fallback / max(giIntensity, 1e-4), s.rgb, giLevelWeight(last, pos)); // fades out at its window edge
    return (acc + carry * coarsest) * giIntensity;
}

// ---- What half-resolution GI stores, so the lit pass can still use the material's bumped normal:
// `a` = the exact (L2) irradiance for the surface's geometric normal, and `b` = the L1 gradient
// (how irradiance turns with the normal: E(n) ~ pi Y0 c0 + (2 pi / 3) Y1 (c1 n.y + c2 n.z + c3 n.x)).
// L1 alone isn't enough: next to a strong light it goes negative facing away from it (cyan glowing
// water left the floor beside it red), so it only nudges `a` for the bump (giSurfaceEval).
// Linear in the coefficients, so levels blend exactly as giIrradiance blends E.
struct GIL1 {
    vec3 a, bx, by, bz;
};

GIL1 giL1Zero() { return GIL1(vec3(0.0), vec3(0.0), vec3(0.0), vec3(0.0)); }
GIL1 giL1Mix(GIL1 x, GIL1 y, float t) { return GIL1(mix(x.a, y.a, t), mix(x.bx, y.bx, t), mix(x.by, y.by, t), mix(x.bz, y.bz, t)); }
GIL1 giL1Add(GIL1 x, GIL1 y, float k) { return GIL1(x.a + y.a * k, x.bx + y.bx * k, x.by + y.by * k, x.bz + y.bz * k); }
GIL1 giL1Scale(GIL1 x, float k) { return GIL1(x.a * k, x.bx * k, x.by * k, x.bz * k); }

// Irradiance for the bumped normal n of a surface whose geometric normal is ng: `a`, brightened or
// darkened by the gradient (luminance only, so hues stay; at most 1.5x either way).
vec3 giSurfaceEval(GIL1 l, vec3 n, vec3 ng) {
    vec3 d = n - ng;
    vec3 change = l.bx * d.x + l.by * d.y + l.bz * d.z;
    float y = dot(l.a, vec3(0.2126, 0.7152, 0.0722));
    float ratio = clamp(1.0 + dot(change, vec3(0.2126, 0.7152, 0.0722)) / max(y, 1e-4), 0.667, 1.5);
    return max(l.a, vec3(0.0)) * ratio;
}

// swaggiSampleLevel (valid flags, leak visibility, all 9 coefficients), giving GIL1 for normal n.
// `trust` = its confidence.
GIL1 giSampleLevelL1(int lv, vec3 pos, vec3 n, out float trust) {
    float s = swaggiLevelSpacing[lv];
    vec3 p = pos + n * (swaggiNormalBias * s);
    vec3 lo = vec3(swaggiLevelBase[lv]);
    vec3 hi = lo + vec3(swaggiProbeDim) - 1.0;
    vec3 loc = clamp(p / s - swaggiLatticeOffset, lo, hi);
    vec3 f = min(floor(loc), hi - 1.0);
    vec3 t = loc - f;
    ivec3 i0 = ivec3(f);
    float basis[9];
    swaggiShBasis(n, basis);
    vec3 E = vec3(0.0), c1 = vec3(0.0), c2 = vec3(0.0), c3 = vec3(0.0);
    float wsum = 0.0, wgeo = 0.0, wvis = 0.0;
    for (int c = 0; c < 8; ++c) {
        ivec3 d = ivec3(c & 1, (c >> 1) & 1, (c >> 2) & 1);
        vec3 w3 = mix(1.0 - t, t, vec3(d));
        float w = w3.x * w3.y * w3.z;
        ivec3 slot = swaggiWrapCell(i0 + d);
        vec4 t0 = texelFetch(swaggiAtlas, swaggiAtlasTexel(lv, slot, 0), 0);
        w *= t0.a; // valid flag
        if (w <= 0.0) continue;
        wgeo += w;
        float vis = 1.0;
        if (swaggiVisMargin > 0.0) {
            vec3 v = p - (vec3(i0 + d) + swaggiLatticeOffset) * s;
            vis = clamp(1.0 - (length(v) - swaggiVisDistance(lv, slot, v)) / max(swaggiVisMargin * s, 1e-3), 0.0, 1.0);
        }
        wvis += w * vis;
        w *= max(vis, 1e-3);
        wsum += w;
        vec3 k1 = texelFetch(swaggiAtlas, swaggiAtlasTexel(lv, slot, 1), 0).rgb;
        vec3 k2 = texelFetch(swaggiAtlas, swaggiAtlasTexel(lv, slot, 2), 0).rgb;
        vec3 k3 = texelFetch(swaggiAtlas, swaggiAtlasTexel(lv, slot, 3), 0).rgb;
        vec3 e = swaggiShA(0) * basis[0] * t0.rgb + swaggiShA(1) * (basis[1] * k1 + basis[2] * k2 + basis[3] * k3);
        for (int i = 4; i < 9; ++i) e += swaggiShA(i) * basis[i] * texelFetch(swaggiAtlas, swaggiAtlasTexel(lv, slot, i), 0).rgb;
        E += w * e;
        c1 += w * k1;
        c2 += w * k2;
        c3 += w * k3;
    }
    trust = wgeo > 1e-5 ? clamp((wvis / wgeo - 0.3) / 0.4, 0.0, 1.0) : 0.0;
    if (wsum < 1e-5) return giL1Zero();
    float k = 2.0 * SWAGGI_PI / 3.0 * SWAGGI_Y1 / wsum;
    return GIL1(E / wsum, c3 * k, c1 * k, c2 * k);
}

// giIrradiance's level blend, as GIL1 for geometric normal n. `fallback` = the plain ambient (a = its
// irradiance for n, by = pi (sky - ground) / 2).
GIL1 giIrradianceL1(vec3 pos, vec3 n, GIL1 fallback) {
    int last = swaggiLevelCount - 1;
    float trust;
    GIL1 s = giSampleLevelL1(0, pos, n, trust);
    GIL1 acc = giL1Zero();
    float carry = 1.0;
    for (int l = 0; l < last; ++l) {
        float w = giLevelWeight(l, pos);
        if (w >= 0.9999) return giL1Scale(giL1Add(acc, s, carry), giIntensity);
        GIL1 coarser = giSampleLevelL1(l + 1, pos, n, trust);
        float k = (1.0 - w) * mix(1.0, trust, giInside(l, pos));
        acc = giL1Add(acc, s, carry * (1.0 - k));
        carry *= k;
        s = coarser;
    }
    GIL1 fb = giL1Scale(fallback, 1.0 / max(giIntensity, 1e-4));
    return giL1Scale(giL1Add(acc, giL1Mix(fb, s, giLevelWeight(last, pos)), carry), giIntensity);
}
