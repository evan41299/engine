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

// What a material's vertex section can change (`#pragma vertex` ... `#pragma endvertex`, with a
// `void vertex(inout Vertex v)`): camera facing (include/billboard.glsl), wind, waves. Positions in
// world space; the object-space ones are what the mesh gave.
struct Vertex {
    vec3 position; // object space (in)
    vec3 normal;   // object space (in)
    vec2 uv;
    vec4 color;
    vec3 worldPos;    // set from the model matrix; change it to move the vertex
    vec3 worldNormal;
};
uniform vec3 viewPos;     // the camera (the same uniforms the fragment side has)
uniform vec3 viewForward;
uniform float time;
uniform mat4 viewProj;    // world -> clip

#pragma vertexhook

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
#ifdef MATERIAL_VERTEX
    Vertex v;
    v.position = vertexPosition;
    v.normal = vertexNormal;
    v.uv = vertexTexCoord;
    v.color = vertexColor;
    v.worldPos = (modelMatrix() * vec4(vertexPosition, 1.0)).xyz;
    v.worldNormal = normalize(normalMatrix() * vertexNormal);
    vertex(v);
    vWorldPos = v.worldPos;
    vNormal = normalize(v.worldNormal);
    vUV = v.uv;
    vColor = v.color;
    gl_Position = viewProj * vec4(v.worldPos, 1.0);
#else
    vWorldPos = (modelMatrix() * vec4(vertexPosition, 1.0)).xyz;
    vNormal = normalize(normalMatrix() * vertexNormal);
    vUV = vertexTexCoord;
    vColor = vertexColor;
    gl_Position = clipPosition(vertexPosition);
#endif
}
