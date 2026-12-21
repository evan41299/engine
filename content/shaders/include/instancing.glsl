// Vertex side of the INSTANCED variants (engine/render/Instancing.hpp): the engine compiles every
// material, the depth prepass and the shadow pass a second time with INSTANCED defined and draws
// identical meshes with one call. Per instance: the model matrix, the tint and the LOD fade; `mvp`
// is then the view-projection only. Without INSTANCED it's raylib's per-draw uniforms.
#ifdef INSTANCED
layout(location = 10) in mat4 instanceModel;
layout(location = 14) in vec4 instanceTint;
layout(location = 15) in vec4 instanceData; // x: LOD fade, y: LOD level
flat out vec4 vTint;
flat out float vLodFade;
flat out float vLodLevel; // for the LOD Coloration view
mat4 modelMatrix() { return instanceModel; }
// The inverse-transpose up to a positive scale (normals are normalized anyway): the cofactor matrix, three
// cross products instead of inverse() per vertex (cheaper, and inverse() stalls some Intel GL compilers).
mat3 normalMatrix() {
    mat3 m = mat3(instanceModel);
    mat3 c = mat3(cross(m[1], m[2]), cross(m[2], m[0]), cross(m[0], m[1]));
    return dot(m[0], c[0]) < 0.0 ? -c : c; // mirrored (negative scale): keep normals facing out
}
vec4 clipPosition(vec3 p) { return mvp * (instanceModel * vec4(p, 1.0)); }
void passInstance() { vTint = instanceTint; vLodFade = instanceData.x; vLodLevel = instanceData.y; }
vec2 instanceExtra() { return instanceData.zw; } // free per-instance values (particles: rotation, age)
#else
mat4 modelMatrix() { return matModel; }
mat3 normalMatrix() { return mat3(matNormal); }
vec4 clipPosition(vec3 p) { return mvp * vec4(p, 1.0); }
void passInstance() {}
vec2 instanceExtra() { return vec2(0.0); }
#endif
