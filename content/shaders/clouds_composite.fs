#version 450
// The half-resolution clouds (clouds.fs) over the scene: drawn with blending src + dst * src.a, so the scene
// shows through by the clouds' transmittance and their light adds on top.
#include "include/color.glsl"

uniform sampler2D clouds;   // rgb light (linear), a transmittance
uniform vec2 resolution;    // the scene target's size
uniform float exposure;
uniform int hdrOutput;      // 1: the post chain tonemaps (stay linear)
out vec4 finalColor;

void main() {
    vec4 c = texture(clouds, gl_FragCoord.xy / resolution);
    vec3 light = hdrOutput != 0 ? c.rgb : toSrgb(tonemapAces(c.rgb * exposure));
    finalColor = vec4(light, c.a);
}
