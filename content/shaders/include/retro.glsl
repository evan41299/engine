// Retro Precision (Project Settings > Rendering > Retro Precision): the wobble of old consoles' integer and fixed-point
// maths, faked. lit.vs and depth.vs place vertices with retroPosition() (the same maths in both, so the depth prepass
// lines up), lit.fs blends in affine texture coordinates.
//   retro.x  vertex snap: vertices land on a grid this many pixels tall (the PS1's integer screen coordinates: the jitter as
//            things move), 0 off
//   retro.y  world snap: world positions rounded to steps this big (m; fixed-point geometry), 0 off
//   retro.z  affine textures: 0 perspective-correct .. 1 interpolated straight across the screen (the PS1's warping floors)
//   retro.w  the view's aspect (width / height): the snap grid's width
#include "frame.glsl"

vec4 retroSnapClip(vec4 c) {
    if (retro.x > 0.0 && c.w > 1e-4) {
        vec2 grid = vec2(retro.x * retro.w, retro.x) * 0.5; // half the grid: clip space runs -1 .. 1
        c.xy = round(c.xy / c.w * grid) / grid * c.w;
    }
    return c;
}

vec3 retroSnapWorld(vec3 w) { return retro.y > 0.0 ? round(w / retro.y) * retro.y : w; }

// clipPosition() with the project's retro precision.
vec4 retroPosition(vec3 p) {
    if (retro.y > 0.0) return retroSnapClip(viewProj * vec4(retroSnapWorld((modelMatrix() * vec4(p, 1.0)).xyz), 1.0));
    return retroSnapClip(clipPosition(p));
}
