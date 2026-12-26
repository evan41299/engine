#version 450
#include "include/color.glsl"
#include "include/dither.glsl"
layout(location = 0) in vec2 vQuad;
layout(location = 1) in float vFade;
uniform int mode;
uniform vec4 look;      // opacity, ...
uniform vec3 rainColor; // linear: the sky's light through water
uniform vec3 snowColor; // linear: white, lit by the sky and the sun
uniform float exposure;
uniform int hdrOutput;
out vec4 finalColor;
void main() {
    float a;
    if (mode == 2) { // a flake: a solid square of pixels
        float f = look.x * vFade;
        if (f < 0.02) discard;
        vec3 s = hdrOutput != 0 ? snowColor : toSrgb(tonemapAces(snowColor * exposure));
        finalColor = vec4(s, f);
        return;
    }
    if (mode == 3) { // a wind streak: tapered at both ends, dithered (crisp pixels, no blur)
        float f = look.x * vFade * smoothstep(0.0, 0.3, vQuad.y) * smoothstep(1.0, 0.5, vQuad.y);
        if (f <= ditherThreshold(gl_FragCoord.xy)) discard;
        finalColor = vec4(hdrOutput != 0 ? snowColor : toSrgb(tonemapAces(snowColor * exposure)), 1.0);
        return;
    }
    if (mode == 0) a = (1.0 - vQuad.x * vQuad.x) * smoothstep(0.0, 0.25, vQuad.y) * smoothstep(1.0, 0.6, vQuad.y); // a tapered streak
    else a = smoothstep(1.0, 0.6, abs(vQuad.x)) * (1.0 - vQuad.y) * smoothstep(0.0, 0.3, vQuad.y * (1.0 - abs(vQuad.x)) * 4.0); // a little crown
    a *= look.x * vFade;
    if (a < 0.003) discard;

    vec3 c = hdrOutput != 0 ? rainColor : toSrgb(tonemapAces(rainColor * exposure));
    finalColor = vec4(c, a);
}
