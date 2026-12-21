// Vertex side of particle materials (a material's `#pragma vertex` section). Each particle of a
// ParticleEmitter (engine/scene/Particles.hpp) is an instance of builtin:quad: its position and size
// in the model matrix, its color and fade in the tint, its rotation and age in instanceExtra().
//
//     #pragma vertex
//     #include "engine:shaders/include/particle.glsl"
//     void vertex(inout Vertex v) { particleVertex(v); }
//     #pragma endvertex
//
// The pixel side reads the age back from i.vertexColor.a (0 just born .. 1 about to die), and a
// per-particle random 0..1 from i.vertexColor.r (e.g. to offset a dither pattern).
#include "billboard.glsl"

float particleAngle() { return instanceExtra().x; }
float particleAge() { return instanceExtra().y; }

// Faces the camera, turned by the particle's rotation; hands the age (alpha) and a per-particle
// random (red: from its random starting angle) to the pixel side in the vertex color (builtin:quad
// has no vertex colors of its own).
void particleVertex(inout Vertex v) {
    faceCamera(v, particleAngle());
    v.color = vec4(fract(particleAngle() * 0.1591549), 1.0, 1.0, particleAge());
}
