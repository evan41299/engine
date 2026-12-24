#version 450
// Half-resolution global illumination: one GI lookup per 2x2 pixels, from the depth+normal prepass.
// Each output texel takes full-res pixel 2x (its top-left), so the lit shader knows where it came from.
// Out (three targets): gi.glsl's GIL1 (irradiance for the geometric normal + its L1 gradient), intensity
// applied, so the lit pass can use its bumped normal: 0 = (a, by.r), 1 = (bx, by.g), 2 = (bz, by.b). The depth to match it by is
// the G-buffer's, at full-res pixel 2x.
// Positions come from the G-buffer's own view depth, not the depth buffer: its precision is the
// driver's choice (16 bits on some), which with a 1 cm near plane misplaces distant points by meters.
#include "include/gi.glsl"
#include "include/gbuffer.glsl"

uniform sampler2D sceneNormals; // full res G-buffer (include/gbuffer.glsl)
uniform vec2 fullSize;
uniform vec3 viewPos;
uniform vec3 viewForward;
uniform vec3 viewRight;  // camera right * tan(half horizontal fov)
uniform vec3 viewUp;     // camera up * tan(half vertical fov)
uniform vec3 ambientSky;    // linear: the fallback past the probes' reach
uniform vec3 ambientGround;
layout(location = 0) out vec4 out0;
layout(location = 1) out vec4 out1;
layout(location = 2) out vec4 out2;

void main() {
    ivec2 px = ivec2(gl_FragCoord.xy) * 2;
    vec4 g = texelFetch(sceneNormals, px, 0);
    float depth = gbufViewDepth(g);
    if (depth <= 0.0) {
        out0 = out1 = out2 = vec4(0.0);
        return;
    }
    vec2 ndc = (vec2(px) + 0.5) / fullSize * 2.0 - 1.0;
    vec3 pos = viewPos + depth * (viewForward + viewRight * ndc.x + viewUp * ndc.y);
    vec3 n = gbufNormal(g);
    GIL1 fallback = GIL1(mix(ambientGround, ambientSky, n.y * 0.5 + 0.5) * SWAGGI_PI, vec3(0.0), (ambientSky - ambientGround) * (0.5 * SWAGGI_PI), vec3(0.0));
    GIL1 e = giIrradianceL1(pos, n, fallback);
    out0 = vec4(e.a, e.by.r);
    out1 = vec4(e.bx, e.by.g);
    out2 = vec4(e.bz, e.by.b);
}
