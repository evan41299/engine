// The snow's trail map (Weather.cpp): around the camera, 512 x 512 texels pinned to the world (wrapping as it scrolls),
// each the lowest bottom of anything that pressed into the snow there (a body's collider; 1e9: nothing). The raised
// snow sinks to it (the Snow material's vertex section), and the painted snow thins where it's trampled. Usable in
// vertex and fragment code alike. snowSide: y its texel size (m, 0: none), zw the world texel of its corner.
#include "engine:shaders/include/frame.glsl"

uniform sampler2D trailMap;
const int kTrailRes = 512;

float trailCeiling(vec3 p) {
    float texel = snowSide.y;
    if (texel <= 0.0) return 1e9;
    ivec2 t = ivec2(floor(p.xz / texel)), o = ivec2(snowSide.zw);
    if (any(lessThan(t, o)) || any(greaterThanEqual(t, o + ivec2(kTrailRes)))) return 1e9;
    ivec2 w = t - ivec2(kTrailRes) * ivec2(floor(vec2(t) / float(kTrailRes))); // t mod 512, negatives too
    return texelFetch(trailMap, w, 0).r;
}
// 1 where something pressed in at (or just above) p's height: the snow there is trampled.
float trailPressed(vec3 p) { return trailCeiling(p) < p.y + 0.25 ? 1.0 : 0.0; }
