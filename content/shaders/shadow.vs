#version 330
// Shadow-map depth pass: only positions matter. raylib fills mvp with the cascade's light view.
in vec3 vertexPosition;
uniform mat4 mvp;

void main() { gl_Position = mvp * vec4(vertexPosition, 1.0); }
