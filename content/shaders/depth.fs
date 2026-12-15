#version 330
// Depth (+ normal) prepass. With a G-buffer bound (RGBA16F) the color is the world normal and the
// view depth, which half-resolution GI reads; without one, color writes are masked off.
in vec3 vNormal;
in float vDepth;
out vec4 finalColor;

void main() {
    vec3 n = normalize(gl_FrontFacing ? vNormal : -vNormal);
    finalColor = vec4(n * 0.5 + 0.5, vDepth);
}
