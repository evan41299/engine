#version 330
// Depth prepass: color writes are masked off; the depth buffer is the output.
out vec4 finalColor;

void main() { finalColor = vec4(0.0); }
