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
#elif defined(PIECES)
// A broken thing's pieces in one mesh (Destruction's fracture assets): each vertex names its piece (boneIds.x) and
// each piece has its own move this frame, in the frame's piece-matrix texture (engine/render/Pieces.hpp: four texels a
// matrix, a column each) from this draw's pieceBase. The same in lit.vs, depth.vs and shadow.vs: one draw for all of a
// broken thing's pieces, in every pass.
// Skinned meshes (engine/anim) are the same with four weighted bones a vertex: pieceBase has bit 30 set, and the
// matrices are the skeleton's palette (rest -> now, model space).
in vec4 vertexBoneIds;
in vec4 vertexBoneWeights;
layout(binding = 19) uniform sampler2D pieceMatrices;
uniform int pieceBase;
mat4 pieceAt(int i) {
    ivec2 p = ivec2((i & 255) * 4, i >> 8);
    return mat4(texelFetch(pieceMatrices, p, 0), texelFetch(pieceMatrices, p + ivec2(1, 0), 0), texelFetch(pieceMatrices, p + ivec2(2, 0), 0),
                texelFetch(pieceMatrices, p + ivec2(3, 0), 0));
}
mat4 pieceMatrix() {
    int base = pieceBase & 0x3FFFFFFF;
    if ((pieceBase & 0x40000000) == 0) return pieceAt(base + int(vertexBoneIds.x + 0.5));
    ivec4 b = ivec4(vertexBoneIds + 0.5) + base;
    vec4 w = vertexBoneWeights / max(dot(vertexBoneWeights, vec4(1.0)), 1e-5); // exporters don't always sum to 1
    return pieceAt(b.x) * w.x + pieceAt(b.y) * w.y + pieceAt(b.z) * w.z + pieceAt(b.w) * w.w;
}
// matModel: where the whole stood when it broke; patterns stay where they were on it (lit.vs: vPatternPos).
mat4 modelMatrix() { return matModel * pieceMatrix(); }
mat3 normalMatrix() {
    mat3 m = mat3(modelMatrix());
    mat3 c = mat3(cross(m[1], m[2]), cross(m[2], m[0]), cross(m[0], m[1]));
    return dot(m[0], c[0]) < 0.0 ? -c : c;
}
vec4 clipPosition(vec3 p) { return mvp * (pieceMatrix() * vec4(p, 1.0)); }
void passInstance() {}
vec2 instanceExtra() { return vec2(0.0); }
#else
mat4 modelMatrix() { return matModel; }
mat3 normalMatrix() { return mat3(matNormal); }
vec4 clipPosition(vec3 p) { return mvp * vec4(p, 1.0); }
void passInstance() {}
vec2 instanceExtra() { return vec2(0.0); }
#endif
