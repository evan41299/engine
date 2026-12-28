#version 450
// The interaction map (InteractionMap.cpp, include/interaction.glsl): one quad over a stretch of it, in world texels
// (rect), drawn where those texels sit in the wrapping map (shift: the multiple of res taken off).
uniform vec4 rect;   // world texels: x0, z0, x1, z1
uniform vec2 shift;  // texels taken off to land in the map
uniform float res;   // the map's texels a side
uniform float texel; // m a texel
layout(location = 0) out vec2 vWorld; // world xz of this spot (a texel's centre)
void main() {
    const vec2 corners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(1, 1), vec2(0, 0), vec2(1, 1), vec2(0, 1));
    vec2 t = mix(rect.xy, rect.zw, corners[gl_VertexIndex]);
    vWorld = t * texel;
    gl_Position = vec4((t - shift) / res * 2.0 - 1.0, 0.0, 1.0);
}
