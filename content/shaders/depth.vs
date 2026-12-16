#version 330
// Depth (+ normal) prepass: the same position as lit.vs (the same expression), pushed a hair farther.
// The lit pass then draws with the usual GL_LESS test and shades only the visible surface of each
// pixel (rlgl offers no glDepthFunc(GL_LEQUAL)). The push (~16 steps of a 24-bit depth buffer) is far
// more than the last-bit differences two shaders may compute the same position with, so no
// `invariant` is needed: Intel's Windows GL driver hangs compiling it (a frozen editor on launch).
in vec3 vertexPosition;
in vec3 vertexNormal;
uniform mat4 mvp;
uniform mat4 matNormal;
out vec3 vNormal;
out float vDepth; // view depth (clip w): the G-buffer keeps it, so nothing depends on the depth buffer's precision

void main() {
    vNormal = (matNormal * vec4(vertexNormal, 0.0)).xyz;
    gl_Position = mvp * vec4(vertexPosition, 1.0);
    vDepth = gl_Position.w;
    gl_Position.z += 2e-6 * gl_Position.w; // ~16 steps of a 24-bit depth buffer
}
