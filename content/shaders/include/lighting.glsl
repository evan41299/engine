// One directional light (shadowed per the project's Illumination setting) + indirect light,
// Cook-Torrance GGX. Indirect is sky/ground ambient, or with global illumination on, SwaGI's probes
// (light bounced and blocked by the scene, glowing surfaces). The renderer sets these.
// Add new illumination terms in shade().
#include "color.glsl"
#include "surface.glsl"

uniform vec3 viewPos;
uniform vec3 lightDir;      // direction light travels (normalized)
uniform vec3 lightColor;    // linear, intensity baked in
uniform vec3 ambientSky;    // linear
uniform vec3 ambientGround; // linear
uniform vec3 fogColor;      // linear
uniform float fogDensity;   // 0 = off
uniform float exposure;
uniform int hdrOutput;   // 1: a post chain tonemaps, so output linear HDR
uniform float time;

#include "shadows.glsl"

uniform int giEnabled;     // 1: indirect light from the GI probes (swaggi.glsl) instead of the flat ambient
uniform float giIntensity; // the project's GI intensity
#include "swaggi:swaggi.glsl"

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

vec3 shade(Surface s, SurfaceInput i) {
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
    float shadow = NoL > 0.0 ? shadowFactor(i.worldPos, i.normal) : 1.0; // no lookups where it's unlit anyway
    vec3 direct = (diffuseColor / PI * (vec3(1.0) - F) + specular) * lightColor * (NoL * shadow);

    // Indirect. Ambient radiance L lights a surface with irradiance pi * L; the probes give irradiance.
    vec3 diffuseIndirect = hemisphere(n);
    float skyVisible = 1.0; // how much of the open-sky ambient reaches here: dims sky reflections under cover
    if (giEnabled != 0) {
        vec3 E = sampleIrradiance(i.worldPos, n) * giIntensity;
        diffuseIndirect = E * (1.0 / PI);
        skyVisible = clamp(luminance(diffuseIndirect) / max(luminance(hemisphere(n)), 1e-4), 0.0, 1.0);
    }
    vec3 ambient = diffuseColor * diffuseIndirect
                 + envBrdf(f0, rough, NoV) * hemisphere(reflect(-v, n)) * skyVisible;
    return direct + ambient * s.occlusion + s.emissive;
}

vec3 applyFog(vec3 color, float dist) {
    float f = 1.0 - exp(-fogDensity * fogDensity * dist * dist);
    return mix(color, fogColor, clamp(f, 0.0, 1.0));
}

vec3 toDisplay(vec3 linear) { return toSrgb(tonemapAces(linear * exposure)); }
// What the template writes: linear for the post chain, else display colors.
vec3 toOutput(vec3 linear) { return hdrOutput != 0 ? linear : toDisplay(linear); }
