#version 450
// Snow (snow.vs): flakes as solid squares of pixels, wind streaks dithered (crisp pixels, no blur), white in the sky's
// and the sun's light, plus lamplight near lamps.
#include "engine:shaders/include/color.glsl"
#include "engine:shaders/include/dither.glsl"
layout(location = 0) in vec2 vQuad;
layout(location = 1) in float vFade;
layout(location = 2) in vec3 vGlow; // lamplight on it
uniform int mode;
uniform vec4 look;      // opacity, ...
uniform vec3 snowColor; // linear: white, lit by the sky and the sun
uniform float exposure;
uniform int hdrOutput;
out vec4 finalColor;
void main() {
    vec3 lit = snowColor + vGlow;
    vec3 c = hdrOutput != 0 ? lit : toSrgb(tonemapAces(lit * exposure));
    if (mode == 0) { // a flake: a solid square of pixels
        float f = look.x * vFade;
        if (f < 0.02) discard;
        finalColor = vec4(c, f);
        return;
    }
    float f = look.x * vFade * smoothstep(0.0, 0.3, vQuad.y) * smoothstep(1.0, 0.5, vQuad.y); // a wind streak, tapered
    if (f <= ditherThreshold(gl_FragCoord.xy)) discard;
    finalColor = vec4(c, 1.0);
}
