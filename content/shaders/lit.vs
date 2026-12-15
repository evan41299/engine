#version 330
// Lit vertex template. raylib fills the vertex* attributes and mvp/matModel/matNormal.
in vec3 vertexPosition;
in vec2 vertexTexCoord;
in vec3 vertexNormal;
in vec4 vertexColor;

uniform mat4 mvp;
uniform mat4 matModel;
uniform mat4 matNormal;

out vec3 vWorldPos;
out vec3 vLocalPos;
out vec3 vNormal;
out vec3 vLocalNormal;
out vec2 vUV;
out vec4 vColor;
invariant gl_Position; // matches depth.vs exactly (the depth prepass)

void main() {
    vLocalPos = vertexPosition;
    vLocalNormal = vertexNormal;
    vWorldPos = (matModel * vec4(vertexPosition, 1.0)).xyz;
    vNormal = normalize((matNormal * vec4(vertexNormal, 0.0)).xyz);
    vUV = vertexTexCoord;
    vColor = vertexColor;
    gl_Position = mvp * vec4(vertexPosition, 1.0);
}
