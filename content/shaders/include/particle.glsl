// Vertex side of particle materials (a material's `#pragma vertex` section). Each particle of a
// ParticleEmitter (engine/scene/Particles.hpp) is an instance of builtin:quad: its position and size
// in the model matrix, its color and fade in the tint, its rotation and age in instanceExtra().
//
//     #pragma vertex
//     #include "engine:shaders/include/particle.glsl"
//     void vertex(inout Vertex v) { particleVertex(v); }
//     #pragma endvertex
//
// The pixel side reads the age back with particleAge(i) (0 just born .. 1 about to die).
#include "billboard.glsl"

float particleAngle() { return instanceExtra().x; }
float particleAge() { return instanceExtra().y; }

// Faces the camera, turned by the particle's rotation; hands the age to the pixel side (in the
// vertex color's alpha: builtin:quad has no vertex colors of its own).
void particleVertex(inout Vertex v) {
    faceCamera(v, particleAngle());
    v.color = vec4(1.0, 1.0, 1.0, particleAge());
}
