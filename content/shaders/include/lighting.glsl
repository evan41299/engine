// One directional light (shadowed per the project's Illumination setting) + indirect light,
// Cook-Torrance GGX. Indirect is sky/ground ambient, or with global illumination on, SwaGI's probes
// (light bounced and blocked by the scene, glowing surfaces). The renderer sets these.
// Add new illumination terms in shade().
#include "color.glsl"
#include "surface.glsl"
#include "frame.glsl" // camera, sun, ambient, fog, exposure, time, shadows, point lights, blobs

#include "shadows.glsl"
#include "blobs.glsl"

// Moving glowing objects (PointLights.hpp): light from their centres, no shadows. Falloff matches
// SwaGI's point lights (so the bounce agrees): inverse square, fading to 0 at the range.
// (pointLight* in frame.glsl)

// Volumetric clouds' shadow (engine/render/Clouds.cpp): where the sun's ray through this point crosses the
// shadow map's plane, how much light the clouds let through; faded out towards the map's edges.
uniform sampler2D cloudShadowMap;
float cloudShadow(vec3 p) {
    vec3 s = -lightDir;
    if (cloudShadowArea.z <= 0.0) return 1.0;
    float beyond = cloudShadowParams.y; // off the map: the clouds' overall cover (an overcast sunset stays dark)
    if (s.y < 0.02) return beyond;
    vec3 q = p + s * ((cloudShadowArea.w - p.y) / s.y);
    vec2 uv = (q.xz - cloudShadowArea.xy) / cloudShadowArea.z;
    vec2 edge = min(uv, 1.0 - uv);
    float fade = clamp(min(edge.x, edge.y) * 10.0, 0.0, 1.0);
    if (fade <= 0.0) return beyond;
    return mix(beyond, mix(1.0, texture(cloudShadowMap, uv).r, cloudShadowParams.x), fade);
}

float lfHash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }
float lfNoise(vec2 p) {
    vec2 f = fract(p), u = f * f * (3.0 - 2.0 * f), c = floor(p);
    return mix(mix(lfHash(c), lfHash(c + vec2(1, 0)), u.x), mix(lfHash(c + vec2(0, 1)), lfHash(c + vec2(1, 1)), u.x), u.y);
}
// A light function (Unreal's): a pattern projected from the light. uv: where the surface sits seen from
// it, in metres-ish (the light's planar projection; a spot's cross-section).
float lightFunction(int pattern, vec2 uv, float t) {
    if (pattern == 1) return smoothstep(0.35, 0.45, abs(fract(uv.y * 2.0) - 0.5) * 2.0);                    // blinds
    if (pattern == 2) {                                                                                       // leaves: dappled shade
        vec2 q = uv * 1.5 + vec2(sin(t * 0.7), cos(t * 0.5)) * 0.15;
        float n = lfNoise(q * 2.0) * 0.6 + lfNoise(q * 5.0 + 3.1) * 0.4;
        return smoothstep(0.42, 0.58, n);
    }
    vec2 q = uv * 3.0; float c = 0.0;                                                                         // caustics: light through water
    for (int k = 0; k < 3; ++k) { q += vec2(sin(q.y + t * 0.9), cos(q.x - t * 0.7)) * 0.6; c += abs(sin(q.x + q.y)); }
    return 0.25 + 1.1 * pow(1.0 - c / 3.0, 3.0) * 2.0;
}

uniform int giEnabled;     // 1: indirect light from the GI probes instead of the flat ambient
#include "gi.glsl"
#include "gbuffer.glsl"

// Half-resolution GI (ViewBuffers), when the view has a depth+normal prepass: irradiance (+ its normal
// gradient) computed once per 2x2 pixels, upsampled here by depth and normal and adjusted for the
// bumped normal. Materials kept out of the prepass, and edges where no nearby sample matches, look the
// probes up per pixel instead.
uniform int giBufferEnabled;
uniform sampler2D giBuffer0;  // half res: (a, by.r)
uniform sampler2D giBuffer1;  //           (bx, by.g)
uniform sampler2D giBuffer2;  //           (bz, by.b)
uniform sampler2D giNormals;  // full res G-buffer (gbuffer.glsl): GI's normals, soft particles' depth
uniform int sceneDepthEnabled;

// Soft particles: fades a see-through surface out where it nears what's behind it (the prepass's
// depth), instead of a hard line where a card cuts into the ground. 1 with no prepass.
float softParticle(vec3 worldPos, float fadeDistance) {
    if (sceneDepthEnabled == 0 || fadeDistance <= 0.0) return 1.0;
    float behind = texelFetch(giNormals, ivec2(gl_FragCoord.xy), 0).a;
    if (behind <= 0.0) return 1.0; // the sky
    return clamp((behind - dot(worldPos - viewPos, viewForward)) / fadeDistance, 0.0, 1.0);
}

// Contact shadows (SwaGI's GTAO from the prepass): darken indirect light in creases and where things
// meet. Multi-bounce (Jimenez 2016) gives bright surfaces back some of what plain AO over-darkens.
uniform int aoEnabled;
uniform sampler2D aoBuffer;
uniform int aoScale;       // 2: the AO is half resolution
uniform int aoMultiBounce;

float contactShadow() {
    return aoEnabled != 0 ? texelFetch(aoBuffer, ivec2(gl_FragCoord.xy) / aoScale, 0).r : 1.0;
}

bool giFromBuffer(vec3 worldPos, vec3 geometric, vec3 n, out vec3 E) {
    ivec2 size = textureSize(giBuffer0, 0);
    vec2 h = (gl_FragCoord.xy - 0.5) * 0.5; // half-res texel i sits at the centre of full-res pixel 2i
    ivec2 base = ivec2(floor(h));
    vec2 f = h - vec2(base);
    float z = dot(worldPos - viewPos, viewForward);
    float tolerance = 0.03 * z + 0.05;
    GIL1 sum = giL1Zero();
    float wsum = 0.0;
    for (int k = 0; k < 4; ++k) {
        ivec2 o = ivec2(k & 1, k >> 1);
        ivec2 t = clamp(base + o, ivec2(0), size - 1);
        vec4 g = texelFetch(giNormals, t * 2, 0); // the sample's own normal and depth
        float bilinear = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y) + 1e-3;
        float depthMatch = max(1.0 - abs(gbufViewDepth(g) - z) / tolerance, 0.0);
        float normalMatch = pow(max(dot(gbufNormal(g), geometric), 0.0), 8.0);
        float w = bilinear * depthMatch * depthMatch * normalMatch;
        if (w <= 0.0) continue;
        vec4 t0 = texelFetch(giBuffer0, t, 0), t1 = texelFetch(giBuffer1, t, 0), t2 = texelFetch(giBuffer2, t, 0);
        sum = giL1Add(sum, GIL1(t0.rgb, t1.rgb, vec3(t0.a, t1.a, t2.a), t2.rgb), w);
        wsum += w;
    }
    if (wsum <= 0.02) return false;
    E = giSurfaceEval(giL1Scale(sum, 1.0 / wsum), n, geometric);
    return true;
}

// Planar reflection (PlanarReflection component): the scene re-rendered from a camera mirrored in this
// surface's plane, looked up where this pixel lands in that camera. Blurrier with roughness and with
// distance from the viewer (the far end of a floor is a few pixels anyway), fading into `fallback` (the
// sky reflection) at the screen's edges and towards the reflection distance.
uniform int reflectionEnabled;
uniform sampler2D reflectionMap;  // linear HDR, mipmapped
uniform mat4 reflectionVP;        // world -> the mirrored camera's clip space
uniform vec4 reflectionParams;    // strength, last mip, meters per extra mip of blur (0: none), fade-out distance
uniform vec4 reflectionPlane;     // normal, distortion

vec3 planarReflection(vec3 worldPos, vec3 n, float rough, vec3 fallback) {
    vec4 clip = reflectionVP * vec4(worldPos, 1.0);
    if (clip.w <= 1e-4) return fallback;
    vec4 bent = reflectionVP * vec4(n - reflectionPlane.xyz, 0.0); // bumps ripple it
    vec2 uv = (clip.xy + bent.xy * reflectionPlane.w * clip.w * 8.0) / clip.w * 0.5 + 0.5;
    float dist = length(viewPos - worldPos);
    float lod = rough * reflectionParams.y * 1.2;
    if (reflectionParams.z > 0.0) lod += log2(1.0 + dist / reflectionParams.z);
    vec3 mirrored = textureLod(reflectionMap, uv, min(lod, reflectionParams.y)).rgb;
    vec2 edge = min(uv, 1.0 - uv);
    float fade = smoothstep(0.0, 0.04, min(edge.x, edge.y))           // off-screen in the mirror: nothing to show
               * (1.0 - smoothstep(reflectionParams.w * 0.75, reflectionParams.w, dist))
               * (1.0 - smoothstep(0.6, 0.95, rough))                 // chalk doesn't mirror
               * reflectionParams.x;
    return mix(fallback, mirrored, fade);
}

float distributionGgx(float NoH, float a) {
    float a2 = a * a;
    float f = (NoH * a2 - NoH) * NoH + 1.0;
    return a2 / (PI * f * f);
}

float visibilitySmithGgx(float NoV, float NoL, float a) {
    float a2 = a * a;
    float v = NoL * sqrt(NoV * NoV * (1.0 - a2) + a2);
    float l = NoV * sqrt(NoL * NoL * (1.0 - a2) + a2);
    return 0.5 / max(v + l, 1e-5);
}

vec3 fresnelSchlick(vec3 f0, float VoH) {
    return f0 + (vec3(1.0) - f0) * pow(1.0 - VoH, 5.0);
}

// Split-sum environment BRDF, analytic fit (Karis, "Mobile PBR"): no lookup texture needed.
vec3 envBrdf(vec3 f0, float roughness, float NoV) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

vec3 hemisphere(vec3 dir) { return mix(ambientGround, ambientSky, dir.y * 0.5 + 0.5); }

// The parts of a surface's light, before they're added up: the debug view modes show them one at a
// time (include/debugview.glsl); shade() adds them up.
struct ShadeTerms {
    vec3 direct;           // sun/moon + point lights, shadowed
    vec3 diffuseIndirect;  // incoming bounced/sky light (irradiance / pi)
    vec3 aoDiffuse;        // contact shadows on it (multi-bounce tinted)
    vec3 reflected;        // sky / planar reflection radiance
    vec3 specularIndirect; // what of it the surface reflects
    vec3 diffuseColor;
    float sunVisible;      // 1 lit, 0 in shadow (cascades/blobs); 0 facing away from the sun
    float ao;
};

ShadeTerms shadeTerms(Surface s, SurfaceInput i) {
    vec3 n = normalize(s.normal);
    vec3 v = i.viewDir;
    vec3 l = -lightDir;
    vec3 h = normalize(v + l);
    float NoV = max(dot(n, v), 1e-4);
    float NoL = max(dot(n, l), 0.0);
    float NoH = max(dot(n, h), 0.0);
    float VoH = max(dot(v, h), 0.0);
    float rough = clamp(s.roughness, 0.03, 1.0);
    float a = rough * rough;

    vec3 f0 = mix(vec3(0.04), s.albedo, s.metallic);
    vec3 diffuseColor = s.albedo * (1.0 - s.metallic);

    vec3 F = fresnelSchlick(f0, VoH);
    vec3 specular = distributionGgx(NoH, a) * visibilitySmithGgx(NoV, NoL, a) * F;
    float blob = blobCount > 0 ? blobShade(i.worldPos) : 0.0;
    float shadow = NoL > 0.0 ? shadowFactor(i.worldPos, i.normal) * (1.0 - blob) * cloudShadow(i.worldPos) : 1.0; // no lookups where it's unlit anyway
    vec3 direct = (diffuseColor / PI * (vec3(1.0) - F) + specular) * lightColor * (NoL * shadow);

    for (int k = 0; k < pointLightCount; ++k) {
        vec3 toLight = pointLightPos[k].xyz - i.worldPos;
        float d2 = dot(toLight, toLight), range = pointLightColor[k].w;
        if (d2 >= range * range) continue;
        float d = sqrt(d2);
        vec3 lk = toLight / max(d, 1e-4);
        float NoLk = dot(n, lk);
        if (NoLk <= 0.0) continue;
        float r = pointLightPos[k].w;
        float atten = (1.0 - d / range) / max(d2, r * r); // no brighter than at the object's own surface
        vec4 spot = pointLightSpot[k], fn = pointLightFn[k];
        if (spot.w > -1.0) { // a spot: full inside the inner cone, fading out to the outer
            float c = dot(-lk, spot.xyz);
            if (c <= spot.w) continue;
            float e = clamp((c - spot.w) / max(fn.x - spot.w, 1e-4), 0.0, 1.0);
            atten *= e * e;
        }
        if (fn.y >= 1.0) { // project the pattern: a spot's cross-section (scaled with distance) or a top-down plane
            vec3 ax = spot.w > -1.0 ? spot.xyz : vec3(0.0, -1.0, 0.0);
            vec3 side = normalize(cross(ax, abs(ax.y) > 0.99 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)));
            vec3 up = cross(side, ax), rel = -toLight;
            vec2 uv = vec2(dot(rel, side), dot(rel, up)) / max(fn.z, 1e-3);
            if (spot.w > -1.0) uv /= max(dot(rel, ax), 0.1) * 0.5; // angular, so it spreads with the cone
            atten *= mix(1.0, lightFunction(int(floor(fn.y)), uv, time * fn.w), fract(fn.y) / 0.9);
        }
        vec3 hk = normalize(v + lk);
        vec3 Fk = fresnelSchlick(f0, max(dot(v, hk), 0.0));
        vec3 specK = distributionGgx(max(dot(n, hk), 0.0), a) * visibilitySmithGgx(NoV, NoLk, a) * Fk;
        direct += (diffuseColor / PI * (vec3(1.0) - Fk) + specK) * pointLightColor[k].rgb * (NoLk * atten);
    }

    // Indirect. Ambient radiance L lights a surface with irradiance pi * L; the probes give irradiance.
    vec3 diffuseIndirect = hemisphere(n);
    float skyVisible = 1.0; // how much of the open-sky ambient reaches here: dims sky reflections under cover
    if (giEnabled != 0) {
        vec3 E;
        vec3 geometric = normalize(i.normal);
        if (giBufferEnabled == 0 || !giFromBuffer(i.worldPos, geometric, n, E)) E = giIrradiance(i.worldPos, n, hemisphere(n) * PI);
        diffuseIndirect = E * (1.0 / PI);
        skyVisible = clamp(luminance(diffuseIndirect) / max(luminance(hemisphere(n)), 1e-4), 0.0, 1.0);
    }
    float ao = contactShadow() * (1.0 - blob * blobParams.z); // blobs ground things in the shade too
    vec3 aoDiffuse = aoMultiBounce != 0 ? swaggiMultiBounceAO(ao, diffuseColor) : vec3(ao);
    vec3 reflected = hemisphere(reflect(-v, n)) * skyVisible;
    if (reflectionEnabled != 0) reflected = planarReflection(i.worldPos, n, rough, reflected);
    ShadeTerms t;
    t.direct = direct;
    t.diffuseIndirect = diffuseIndirect;
    t.aoDiffuse = aoDiffuse;
    t.reflected = reflected;
    t.specularIndirect = envBrdf(f0, rough, NoV) * reflected * ao;
    t.diffuseColor = diffuseColor;
    t.sunVisible = NoL > 0.0 ? shadow : 0.0;
    t.ao = ao;
    return t;
}

vec3 shade(Surface s, SurfaceInput i) {
    ShadeTerms t = shadeTerms(s, i);
    vec3 ambient = t.diffuseColor * t.diffuseIndirect * t.aoDiffuse + t.specularIndirect;
    return t.direct + ambient * s.occlusion + s.emissive;
}

vec3 applyFog(vec3 color, float dist) {
    float f = 1.0 - exp(-fogDensity * fogDensity * dist * dist);
    return mix(color, fogColor, clamp(f, 0.0, 1.0));
}

vec3 toDisplay(vec3 linear) { return toSrgb(tonemapAces(linear * exposure)); }
// What the template writes: linear for the post chain, else display colors.
vec3 toOutput(vec3 linear) { return hdrOutput != 0 ? linear : toDisplay(linear); }
