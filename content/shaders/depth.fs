#version 450
// Depth (+ normal) prepass. With a G-buffer bound (include/gbuffer.glsl) the color is the world
// normal and the view depth, which half-resolution GI and contact shadows read; without one, color
// writes are masked off.
in vec3 vNormal;
in float vDepth;
out vec4 finalColor;
uniform vec2 surface; // the material's roughness, metallic (gbufEncodeSurface)

#include "include/gbuffer.glsl"
#include "include/lod.glsl"

void main() {
    lodDither();
    vec3 n = normalize(gl_FrontFacing ? vNormal : -vNormal);
    finalColor = vec4(gbufEncodeNormal(n), gbufEncodeSurface(surface.x, surface.y), vDepth);
}
