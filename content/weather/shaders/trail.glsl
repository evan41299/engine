// The snow's tracks: the interaction map's snow channel (engine:shaders/include/interaction.glsl; InteractionMap.cpp):
// per spot, the lowest bottom of anything that pressed into the snow there (a body's collider; 1e9: nothing). The
// raised snow sinks to it (the Snow material's vertex section), and the painted snow is packed and thins where it's
// trampled. Usable in vertex and fragment code alike.
#include "engine:shaders/include/interaction.glsl"

float trailCeiling(vec3 p) { return interactionSnowCeiling(p); }
// 1 where something pressed in at (or just above) p's height: the snow there is trampled.
float trailPressed(vec3 p) { return trailCeiling(p) < p.y + 0.25 ? 1.0 : 0.0; }

// How trampled p is, 0..1, blending over World Settings > Weather > Trampled Edge: the share of nine spots around it
// (the middle and a ring, turned a little per pixel so the steps don't line up) that were pressed. Smooth; trampled()
// dithers it.
float trailPressedSoft(vec3 p, vec2 pixel) {
    float r = trample.w;
    if (!interactionSnowOn()) return 0.0;
    if (r <= interactionArea.x) return trailPressed(p);
    float a = fract(sin(dot(pixel, vec2(12.9898, 78.233))) * 43758.5453) * 0.785;
    float sum = trailPressed(p);
    for (int k = 0; k < 8; ++k) {
        float t = a + float(k) * 0.785398;
        sum += trailPressed(p + vec3(cos(t), 0.0, sin(t)) * (r * 0.5));
    }
    return smoothstep(0.0, 1.0, sum / 9.0);
}
