#version 450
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
#include "include/frame.glsl" // viewPos, viewForward, time, viewProj: the camera the fragment side has too
#include "include/retro.glsl" // retroPosition: Retro Precision's snapping

#pragma vertexhook

out vec3 vWorldPos;
out vec3 vLocalPos;
out vec3 vNormal;
out vec3 vLocalNormal;
out vec3 vObjectPos;     // object space in metres (the model's scale applied, not its rotation or position)
flat out vec3 vObjectUp; // world up, in object space
out vec3 vPatternPos;    // where world-space patterns are read: vWorldPos, except a broken thing's pieces keep their place in the whole
out vec3 vPatternNormal;
out vec2 vUV;
out vec4 vColor;
noperspective out vec2 vUVAffine; // vUV straight across the screen (Retro Precision: affine textures)

void main() {
    passInstance();
    vLocalPos = vertexPosition;
    vLocalNormal = vertexNormal;
    {
        mat4 m = modelMatrix();
        vec3 scale = max(vec3(length(m[0].xyz), length(m[1].xyz), length(m[2].xyz)), vec3(1e-6));
        vObjectPos = vertexPosition * scale;
        vObjectUp = normalize(transpose(mat3(m[0].xyz / scale.x, m[1].xyz / scale.y, m[2].xyz / scale.z)) * vec3(0.0, 1.0, 0.0));
    }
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
    gl_Position = retroSnapClip(viewProj * vec4(retroSnapWorld(v.worldPos), 1.0));
#else
    vWorldPos = (modelMatrix() * vec4(vertexPosition, 1.0)).xyz;
    vNormal = normalize(normalMatrix() * vertexNormal);
    vUV = vertexTexCoord;
    vColor = vertexColor;
    gl_Position = retroPosition(vertexPosition);
#endif
    vUVAffine = vUV;
#ifdef PIECES // the piece as it was in the whole (matModel: the whole when it broke): its pattern goes along with it
    vPatternPos = (matModel * vec4(vertexPosition, 1.0)).xyz;
    vPatternNormal = normalize(transpose(inverse(mat3(matModel))) * vertexNormal);
#else
    vPatternPos = vWorldPos, vPatternNormal = vNormal;
#endif
}
