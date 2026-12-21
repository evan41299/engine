// Particle Unlit: glowing cards added onto what's behind them (fire, sparks, magic, embers). Added
// light needs no sorting and never hides anything. Color, size and fade over each particle's life
// come from its ParticleEmitter; Brightness over 1 blooms (Post Processing > Bloom).
#pragma blend additive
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
uniform float intensity = 3.0;     // @range(0,20) @label(Brightness) Over 1 glows
uniform float depthFade = 0.4;     // @range(0,5) @label(Soft Fade (m)) Fades out this close to what's behind (soft particles)

// @group(Flipbook)
uniform int columns = 1;           // @range(1,16)
uniform int rows = 1;              // @range(1,16)
uniform bool overLife = true;      // @label(Frames Over Life) Plays the sheet once per particle (off: at Frames Per Second)
uniform float fps = 12.0;          // @range(0,60) @label(Frames Per Second)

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
    s.unlit = true;
    s.emissive = c.rgb * intensity;
    s.alpha = c.a * softParticle(i.worldPos, depthFade); // additive: what's added is emissive * alpha
    s.alphaClip = 0.002;  // nothing to add: skip the pixel
}
