// Particle Dithered: masked, screen-door see-through (Unreal's "masked dither", without TAA). Each
// pixel is drawn solid or not at all by an ordered dither of its alpha, so there's no blending and no
// sorting: depth is written and lots of overlapping particles (smoke, dust, leaves, snow) stay correct
// and cheap. Lit or unlit. The pattern is visible up close: it suits small, many or fast particles,
// pixel art and stylised looks.
#include "engine:shaders/include/shapes.glsl"
#include "engine:shaders/include/flipbook.glsl"
#include "engine:shaders/include/dither.glsl"

#pragma vertex
#include "engine:shaders/include/particle.glsl"
void vertex(inout Vertex v) { particleVertex(v); }
#pragma endvertex

// @group(Look)
uniform int shape = 1;             // @enum(Picture, Soft Dot, Circle, Ring, Square, Star) What each particle is
uniform sampler2D picture;         // @default(white) For Picture: its alpha is the shape
uniform float softness = 0.4;      // @range(0,1) Edge blur (Circle, Ring, Square, Star): dithered too
uniform float opacity = 1.0;       // @range(0,1)
uniform float depthFade = 0.4;     // @range(0,5) @label(Soft Fade (m)) Fades out this close to what's behind (soft particles)
uniform float lighting = 1.0;      // @range(0,1) 1 lit by the scene .. 0 unlit (its own color)
uniform float glow = 0.0;          // @range(0,20) Its own light, on top
uniform float roughness = 0.9;     // @range(0.03,1)
uniform bool perParticle = true;   // @label(Vary Pattern) Each particle's dither pattern shifted (overlaps fill in instead of lining up)

// @group(Flipbook)
uniform int columns = 1;           // @range(1,64)
uniform int rows = 1;              // @range(1,64)
uniform int frames = 0;            // @range(0,1024) @label(Frame Count) How many cells are frames (0: all)
uniform bool overLife = true;      // @label(Frames Over Life) Plays the sheet once per particle (off: at Frames Per Second)
uniform float fps = 12.0;          // @range(0,60) @label(Frames Per Second)

void surface(SurfaceInput i, inout Surface s) {
    float age = i.vertexColor.a;
    int count = frames > 0 ? frames : columns * rows;
    vec2 uv = flipbookUV(i.uv, columns, rows, frames, overLife ? age * float(count) : fps * i.time);
    vec4 c = i.tint; // the emitter's color over life; alpha: its fade
    if (shape == 0) {
        vec4 t = texture(picture, uv);
        c *= vec4(toLinear(t.rgb), t.a);
    } else {
        c.a *= shapeMask(shape, i.uv, softness);
    }
    float offset = perParticle ? i.vertexColor.r : 0.0; // particleId(): each particle its own pattern
    s.alpha = ditherAlpha(c.a * opacity * softParticle(i.worldPos, depthFade), offset);
    s.alphaClip = 0.5;
    s.albedo = c.rgb * lighting;
    s.emissive = c.rgb * ((1.0 - lighting) + glow);
    s.unlit = lighting <= 0.0;
    s.roughness = roughness;
    s.metallic = 0.0;
}
