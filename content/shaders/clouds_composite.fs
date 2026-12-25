#version 450
// The half-resolution clouds (clouds.fs) over the scene: drawn with blending src + dst * src.a, so the scene
// shows through by the clouds' transmittance and their light adds on top.
#include "include/color.glsl"

uniform sampler2D clouds;   // rgb light (linear), a transmittance
uniform vec2 resolution;    // the scene target's size
uniform float exposure;
uniform int hdrOutput;      // 1: the post chain tonemaps (stay linear)
out vec4 finalColor;

// Bilinear by hand: texels marked "behind geometry" (alpha < 0) count as no cloud (no light, transmittance 1),
// so they don't smear a mix of cloud and nothing across an object's silhouette.
vec4 cloudSample(vec2 uv) {
    vec2 size = vec2(textureSize(clouds, 0)), p = uv * size - 0.5, f = fract(p);
    ivec2 base = ivec2(floor(p));
    vec4 sum = vec4(0.0);
    for (int k = 0; k < 4; ++k) {
        ivec2 o = ivec2(k & 1, k >> 1);
        vec4 c = texelFetch(clouds, clamp(base + o, ivec2(0), ivec2(size) - 1), 0);
        if (c.a < 0.0) c = vec4(0.0, 0.0, 0.0, 1.0);
        sum += c * (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
    }
    return sum;
}

void main() {
    vec4 c = cloudSample(gl_FragCoord.xy / resolution);
    vec3 light = hdrOutput != 0 ? c.rgb : toSrgb(tonemapAces(c.rgb * exposure));
    finalColor = vec4(light, c.a);
}
