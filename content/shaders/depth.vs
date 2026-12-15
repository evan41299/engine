#version 330
// Depth prepass: the same position as lit.vs (invariant, so both compute it bit for bit), pushed a
// hair farther. The lit pass then draws with the usual GL_LESS test and shades only the visible
// surface of each pixel (rlgl offers no glDepthFunc(GL_LEQUAL)).
in vec3 vertexPosition;
uniform mat4 mvp;
invariant gl_Position;

void main() {
    gl_Position = mvp * vec4(vertexPosition, 1.0);
    gl_Position.z += 2e-6 * gl_Position.w; // ~16 steps of a 24-bit depth buffer
}
