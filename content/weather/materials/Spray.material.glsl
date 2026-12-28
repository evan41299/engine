// Spray: the snow puffs and water splashes bodies kick up (engine/src/render/weather/Spray.cpp: one pool, one draw).
// Each card is lit as a little sphere: snow rough and bright, with some light through it; water glossy, so the sky and
// the sun glint off each drop (reflections) with a fresnel rim. Dithered (no sorting, depth written). Which a particle
// is rides in its angle: water's has 100 added (Spray.cpp).
#include "engine:shaders/include/dither.glsl"

#pragma vertex
#include "engine:shaders/include/particle.glsl"
void vertex(inout Vertex v) {
    float a = particleAngle();
    faceCamera(v); // round: no spin (the sphere's shading lines up with the view)
    v.color = vec4(fract(a * 0.1591549), a >= 50.0 ? 1.0 : 0.0, 1.0, particleAge());
}
#pragma endvertex

// @group(Snow)
uniform float snowRoughness = 0.85;  // @range(0.05,1)
uniform float snowGlow = 0.12;       // @range(0,1) Light through the puff (its own, a share of its colour)
// @group(Water)
uniform float waterRoughness = 0.06; // @range(0.02,1) Low: sharp reflections
uniform float waterDarkness = 0.5;   // @range(0,1) How much of a drop is reflection (its own colour the rest)
// @group(Look)
uniform float softness = 0.5;        // @range(0,1) How soft each edge is (dithered)
uniform float depthFade = 0.15;      // @range(0,5) @label(Soft Fade (m))

void surface(SurfaceInput i, inout Surface s) {
    bool water = i.vertexColor.g > 0.5;
    vec2 d = i.uv * 2.0 - 1.0;
    float r2 = dot(d, d);
    // The sphere's normal: across the card (the camera's right and up) and toward the camera
    vec3 f = normalize(viewForward);
    vec3 right = cross(f, vec3(0.0, 1.0, 0.0));
    right = dot(right, right) < 1e-6 ? vec3(1.0, 0.0, 0.0) : normalize(right);
    vec3 up = cross(right, f);
    s.normal = normalize(right * d.x + up * d.y - f * sqrt(max(1.0 - r2, 0.0)));
    float edge = 1.0 - smoothstep(1.0 - softness, 1.0, r2);
    vec4 c = i.tint;
    s.alpha = ditherAlpha(c.a * edge * softParticle(i.worldPos, depthFade), i.vertexColor.r);
    s.alphaClip = 0.5;
    s.metallic = 0.0;
    if (water) {
        s.albedo = c.rgb * (1.0 - waterDarkness);
        s.roughness = waterRoughness;
        s.emissive = vec3(0.0);
    } else {
        s.albedo = c.rgb;
        s.roughness = snowRoughness;
        s.emissive = c.rgb * snowGlow;
    }
}
