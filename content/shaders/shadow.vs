#version 330
// Shadow-map depth pass: only positions matter. raylib fills mvp with the cascade's light view (times
// the model matrix, which the INSTANCED variant takes per instance: include/instancing.glsl).
in vec3 vertexPosition;
uniform mat4 mvp;
uniform mat4 matModel;
uniform mat4 matNormal;
#include "include/instancing.glsl"

void main() {
    passInstance();
    gl_Position = clipPosition(vertexPosition);
}
