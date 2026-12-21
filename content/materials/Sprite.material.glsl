// Sprite: a camera-facing picture with a cut-out mask (alpha below Mask Cutoff isn't drawn). Put it
// on builtin:quad (Create > Sprite does both); the entity's X and Y scale size it. A picture with
// transparency, a flipbook sheet, or no picture at all (a circle or soft dot, for tests and particles).
// Masked sprites sort and depth-test like any mesh; they don't cast shadows (turn Cast Shadow off).
#include "engine:shaders/include/noise.glsl"
#include "engine:shaders/include/flipbook.glsl"

#pragma vertex
#include "engine:shaders/include/billboard.glsl"
uniform int facing = 0;            // @enum(Camera, Upright, Position) How it turns to the camera
uniform float spin = 0.0;          // @range(-6.3,6.3) @label(Rotation) Turn in its plane (radians)
uniform float spinSpeed = 0.0;     // @range(-10,10) @label(Spin Speed) Radians per second
void vertex(inout Vertex v) {
    float a = spin + spinSpeed * time;
    if (facing == 1) faceAxis(v, vec3(0.0, 1.0, 0.0), a);
    else if (facing == 2) facePosition(v, a);
    else faceCamera(v, a);
}
#pragma endvertex

// @group(Picture)
uniform int shape = 0;             // @enum(Picture, Circle, Soft Dot, Square) What's drawn when there's no picture, or always
uniform sampler2D picture;         // @default(white)
uniform vec3 color = vec3(1.0, 1.0, 1.0); // @color
uniform bool multiplyTint = true;  // @label(Use MeshRenderer Tint)
uniform bool useVertexColor = false;
uniform float cutoff = 0.5;        // @range(0,1) @label(Mask Cutoff)

// @group(Flipbook)
uniform int columns = 1;           // @range(1,64)
uniform int rows = 1;              // @range(1,64)
uniform int frames = 0;            // @range(0,1024) @label(Frame Count) How many cells are frames (0: all)
uniform float fps = 0.0;           // @range(0,60) @label(Frames Per Second)
uniform float startFrame = 0.0;    // @range(0,255) @label(First Frame)

// @group(Light)
uniform float lighting = 1.0;      // @range(0,1) 0 unlit (flat color, glows the same everywhere) .. 1 lit like a card
uniform float glow = 0.0;          // @range(0,20) @label(Glow)
uniform float roughness = 0.8;     // @range(0.03,1)

void surface(SurfaceInput i, inout Surface s) {
    vec2 uv = flipbookUV(i.uv, columns, rows, frames, startFrame + fps * i.time);
    vec4 c = vec4(color, 1.0);
    if (shape == 0) {
        vec4 t = texture(picture, uv);
        c *= vec4(toLinear(t.rgb), t.a);
    } else {
        vec2 d = i.uv * 2.0 - 1.0;
        float r = length(d);
        c.a = shape == 1 ? step(r, 1.0) : shape == 2 ? clamp(1.0 - r * r, 0.0, 1.0) : 1.0;
    }
    if (useVertexColor) c *= i.vertexColor;
    if (multiplyTint) c *= i.tint;

    s.alpha = c.a;
    s.alphaClip = max(cutoff, 0.001);
    s.albedo = c.rgb * lighting;
    s.emissive = c.rgb * ((1.0 - lighting) + glow);
    s.roughness = roughness;
    s.metallic = 0.0;
}
