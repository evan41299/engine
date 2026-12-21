// Particle Lit: see-through puffs the sun, sky and GI light (smoke, dust, steam, clouds, leaves with
// a Picture). Blended by alpha, farthest first within an emitter. Color, size and fade over each
// particle's life come from its ParticleEmitter; Roundness shades a flat card like a ball.
#pragma blend alpha
#include "engine:shaders/include/shapes.glsl"
#include "engine:shaders/include/flipbook.glsl"

#pragma vertex
#include "engine:shaders/include/particle.glsl"
void vertex(inout Vertex v) { particleVertex(v); }
#pragma endvertex

// @group(Look)
uniform int shape = 1;             // @enum(Picture, Soft Dot, Circle, Ring, Square, Star) What each particle is
uniform sampler2D picture;         // @default(white) For Picture: its alpha is the shape
uniform float softness = 0.4;      // @range(0,1) Edge blur (Circle, Ring, Square, Star)
uniform float opacity = 1.0;       // @range(0,1)
uniform float depthFade = 0.4;     // @range(0,5) @label(Soft Fade (m)) Fades out this close to what's behind (soft particles)
uniform float roundness = 0.7;     // @range(0,1) 0 flat card .. 1 lit like a ball
uniform float roughness = 0.9;     // @range(0.03,1)
uniform float glow = 0.0;          // @range(0,10) Its own light, on top

// @group(Flipbook)
uniform int columns = 1;           // @range(1,16)
uniform int rows = 1;              // @range(1,16)
uniform bool overLife = true;      // @label(Frames Over Life) Plays the sheet once per particle (off: at Frames Per Second)
uniform float fps = 12.0;          // @range(0,60) @label(Frames Per Second)

// A ball's normal across the card: the card's axes from the uv's screen derivatives (cotangent frame).
vec3 roundNormal(SurfaceInput i, float amount) {
    vec3 dp1 = dFdx(i.worldPos), dp2 = dFdy(i.worldPos);
    vec2 du1 = dFdx(i.uv), du2 = dFdy(i.uv);
    vec3 n = i.normal, a = cross(dp2, n), b = cross(n, dp1);
    vec3 t = a * du1.x + b * du2.x, bt = a * du1.y + b * du2.y;
    float k = inversesqrt(max(max(dot(t, t), dot(bt, bt)), 1e-12));
    vec2 d = i.uv * 2.0 - 1.0;
    vec3 ball = n * sqrt(max(1.0 - dot(d, d), 0.0)) + (t * d.x + bt * d.y) * k;
    return normalize(mix(n, normalize(ball), amount));
}

void surface(SurfaceInput i, inout Surface s) {
    float age = i.vertexColor.a;
    vec2 uv = flipbookUV(i.uv, columns, rows, overLife ? age * float(columns * rows) : fps * i.time);
    vec4 c = i.tint; // the emitter's color over life; alpha: its fade
    if (shape == 0) {
        vec4 t = texture(picture, uv);
        c *= vec4(toLinear(t.rgb), t.a);
    } else {
        c.a *= shapeMask(shape, i.uv, softness);
    }
    s.albedo = c.rgb;
    s.alpha = c.a * opacity * softParticle(i.worldPos, depthFade);
    s.alphaClip = 0.002;
    s.normal = roundNormal(i, roundness);
    s.roughness = roughness;
    s.metallic = 0.0;
    s.emissive = c.rgb * glow;
}
