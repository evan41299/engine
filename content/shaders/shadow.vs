#version 450
// Shadow-map depth pass: only positions matter. raylib fills mvp with the cascade's light view (times
// the model matrix, which the INSTANCED variant takes per instance: include/instancing.glsl).
// A material with a vertex section (`#pragma vertex`: snow sinking into tracks, wind, waves) is drawn with
// its own variant of this (MaterialLibrary::bindDepth), so its shadow moves with it.
in vec3 vertexPosition;
uniform mat4 mvp;
uniform mat4 matModel;
uniform mat4 matNormal;
#include "include/instancing.glsl"

#ifdef MATERIAL_DEPTH
in vec2 vertexTexCoord;
in vec3 vertexNormal;
in vec4 vertexColor;
struct Vertex { // as lit.vs's
    vec3 position;
    vec3 normal;
    vec2 uv;
    vec4 color;
    vec3 worldPos;
    vec3 worldNormal;
};
#include "include/frame.glsl"
#endif

#pragma vertexhook

void main() {
    passInstance();
#ifdef MATERIAL_VERTEX
    // Its vertex section moves the vertex in world space; the cascade's matrix is mvp (with the model): the move taken
    // back into object space (affine models), so mvp still applies.
    mat4 m = modelMatrix();
    Vertex v;
    v.position = vertexPosition;
    v.normal = vertexNormal;
    v.uv = vertexTexCoord;
    v.color = vertexColor;
    v.worldPos = (m * vec4(vertexPosition, 1.0)).xyz;
    v.worldNormal = normalize(normalMatrix() * vertexNormal);
    vec3 before = v.worldPos;
    vertex(v);
    mat3 a = mat3(m), c = mat3(cross(a[1], a[2]), cross(a[2], a[0]), cross(a[0], a[1])); // inverse = transpose(c) / det
    gl_Position = clipPosition(vertexPosition + transpose(c) * (v.worldPos - before) / dot(a[0], c[0]));
#else
    gl_Position = clipPosition(vertexPosition);
#endif
}
