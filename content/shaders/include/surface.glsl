// What a material sees (SurfaceInput) and what it fills in (Surface).
// A material is any file defining:   void surface(SurfaceInput i, inout Surface s)
#include "color.glsl"

struct SurfaceInput {
    vec3 worldPos;
    vec3 localPos;    // object space: patterns that stick to a moving object
    vec3 normal;      // world space, facing the camera
    vec3 localNormal;
    vec3 patternPos;    // world-space patterns read here: worldPos, except on a broken thing's pieces (where they were in the whole)
    vec3 patternNormal; // the normal that goes with it
    vec3 objectPos;   // object space at real size (metres): sticks to a moving object, scale doesn't stretch it
    vec3 objectUp;    // world up in object space
    vec3 viewDir;     // surface -> camera
    vec2 uv;
    vec4 vertexColor;
    vec4 tint;        // MeshRenderer tint, linear
    float time;       // seconds
};

struct Surface {
    vec3 albedo;      // linear
    float alpha;
    vec3 normal;      // world space
    float roughness;  // 0 mirror .. 1 chalk
    float metallic;
    vec3 emissive;    // linear, added after lighting (can exceed 1 for glow)
    float occlusion;
    float alphaClip;  // discard below this alpha (0 = never)
    bool unlit;       // skip lighting: the pixel is just emissive (glows, particles; cheaper)
};

Surface defaultSurface(SurfaceInput i) {
    Surface s;
    s.albedo = i.tint.rgb;
    s.alpha = i.tint.a;
    s.normal = i.normal;
    s.roughness = 0.5;
    s.metallic = 0.0;
    s.emissive = vec3(0.0);
    s.occlusion = 1.0;
    s.alphaClip = 0.0;
    s.unlit = false;
    return s;
}

// Tilt a normal by a height field (any float that varies over the surface), with no tangents
// needed: screen-space derivatives (Mikkelsen's surface gradient). strength ~0..2.
vec3 bumpNormal(vec3 n, vec3 pos, float height, float strength) {
    vec3 dpdx = dFdx(pos), dpdy = dFdy(pos);
    float dhdx = dFdx(height), dhdy = dFdy(height);
    vec3 r1 = cross(dpdy, n), r2 = cross(n, dpdx);
    float det = dot(dpdx, r1);
    vec3 grad = sign(det) * (dhdx * r1 + dhdy * r2);
    vec3 b = abs(det) * n - strength * grad;
    return dot(b, b) > 1e-20 ? normalize(b) : n; // no derivatives (a neighbour discarded): the unbumped normal, never NaN
}
