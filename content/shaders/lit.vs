#version 330
// Lit vertex template. raylib fills the vertex* attributes and mvp/matModel/matNormal (per instance
// in the INSTANCED variant: include/instancing.glsl).
in vec3 vertexPosition;
in vec2 vertexTexCoord;
in vec3 vertexNormal;
in vec4 vertexColor;

uniform mat4 mvp;
uniform mat4 matModel;
uniform mat4 matNormal;

#include "include/instancing.glsl"

out vec3 vWorldPos;
out vec3 vLocalPos;
out vec3 vNormal;
out vec3 vLocalNormal;
out vec2 vUV;
out vec4 vColor;

void main() {
    passInstance();
    vLocalPos = vertexPosition;
    vLocalNormal = vertexNormal;
    vWorldPos = (modelMatrix() * vec4(vertexPosition, 1.0)).xyz;
    vNormal = normalize(normalMatrix() * vertexNormal);
    vUV = vertexTexCoord;
    vColor = vertexColor;
    gl_Position = clipPosition(vertexPosition);
}
