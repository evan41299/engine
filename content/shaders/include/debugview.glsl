// Debug view modes (engine/render/ViewMode.hpp: the numbers must match its ViewMode). The editor's
// View Mode menu sets `viewMode`; 0 (Lit) is the normal image and never comes here. These show raw
// values: the pipeline turns post processing off for them.
#include "frame.glsl" // viewMode
#ifdef INSTANCED
flat in float vLodLevel; // per instance
#define LOD_LEVEL vLodLevel
#else
uniform float lodLevel; // the LOD this mesh draws (set per draw only for LOD Coloration)
#define LOD_LEVEL lodLevel
#endif

const int VIEW_UNLIT = 1, VIEW_WIREFRAME = 2, VIEW_LIGHTING_ONLY = 3, VIEW_GI = 4, VIEW_REFLECTIONS = 5, VIEW_SHADOWS = 6,
          VIEW_AO = 7, VIEW_BASE_COLOR = 8, VIEW_ROUGHNESS = 9, VIEW_METALLIC = 10, VIEW_EMISSIVE = 11, VIEW_NORMALS = 12,
          VIEW_DEPTH = 13, VIEW_LOD = 14, VIEW_INSTANCING = 15, VIEW_CASCADES = 16;

// Simple shape shading for the flat-colour modes: enough sun and sky to read the form.
vec3 shapeShaded(vec3 color, vec3 n) {
    float sun = max(dot(n, -lightDir), 0.0);
    return color * (0.35 + 0.5 * sun + 0.15 * (n.y * 0.5 + 0.5));
}

// The colour (sRGB, for the screen) a debug view shows for this pixel.
vec3 debugView(Surface s, SurfaceInput i) {
    vec3 n = normalize(s.normal);
    if (viewMode == VIEW_UNLIT) return toSrgb(s.albedo + s.emissive);
    if (viewMode == VIEW_WIREFRAME) return toSrgb(mix(s.albedo, vec3(1.0), 0.35)); // drawn as lines
    if (viewMode == VIEW_LIGHTING_ONLY) {
        Surface g = s;
        g.albedo = vec3(0.5);
        g.metallic = 0.0;
        g.emissive = vec3(0.0);
        return toDisplay(shade(g, i));
    }
    if (viewMode == VIEW_GI) return toDisplay(vec3(0.5) * shadeTerms(s, i).diffuseIndirect * PI * 0.5);
    if (viewMode == VIEW_REFLECTIONS) return toDisplay(shadeTerms(s, i).reflected);
    if (viewMode == VIEW_SHADOWS) return vec3(shadeTerms(s, i).sunVisible);
    if (viewMode == VIEW_AO) return vec3(shadeTerms(s, i).ao * s.occlusion);
    if (viewMode == VIEW_BASE_COLOR) return toSrgb(s.albedo);
    if (viewMode == VIEW_ROUGHNESS) return vec3(s.roughness);
    if (viewMode == VIEW_METALLIC) return vec3(s.metallic);
    if (viewMode == VIEW_EMISSIVE) return toSrgb(s.emissive);
    if (viewMode == VIEW_NORMALS) return n * 0.5 + 0.5;
    if (viewMode == VIEW_DEPTH) {
        float d = length(viewPos - i.worldPos);
        return vec3(1.0 - exp(-d / 40.0)); // 40 m: about 63% grey
    }
    if (viewMode == VIEW_LOD) {
        int l = int(LOD_LEVEL + 0.5);
        vec3 c = l == 0 ? vec3(1.0) : l == 1 ? vec3(1.0, 0.25, 0.2) : l == 2 ? vec3(0.3, 1.0, 0.3) : l == 3 ? vec3(0.3, 0.45, 1.0) : vec3(1.0, 0.9, 0.2);
        return toSrgb(shapeShaded(c, n));
    }
    if (viewMode == VIEW_CASCADES) { // which map (shadowFactor's choice) and what it says there
        int c = shadowCascadeIndex(i.worldPos);
        vec3 col = c < 0 ? vec3(0.5) : c == shadowCount ? vec3(0.8, 0.35, 1.0) // the far map (purple) whatever the cascade count
                 : c == 0 ? vec3(1.0, 0.3, 0.25) : c == 1 ? vec3(0.3, 1.0, 0.35) : c == 2 ? vec3(0.3, 0.5, 1.0) : vec3(1.0, 0.9, 0.25);
        float lit = c < 0 ? 1.0 : (c < shadowCount ? shadowCascade(c, i.worldPos, n) : farShadow(i.worldPos, n, dot(i.worldPos - viewPos, viewForward)));
        return toSrgb(shapeShaded(col, n) * mix(0.35, 1.0, lit));
    }
    if (viewMode == VIEW_INSTANCING) {
#ifdef INSTANCED
        return toSrgb(shapeShaded(vec3(0.25, 0.95, 0.35), n));
#else
        return toSrgb(shapeShaded(vec3(0.45), n));
#endif
    }
    return vec3(1.0, 0.0, 1.0); // an unknown mode: magenta
}
