#version 450
// Sky: a cube around the camera; each corner's position is the view direction.
in vec3 vertexPosition;
uniform mat4 mvp;
out vec3 vDir;

void main() {
    vDir = vertexPosition;
    gl_Position = mvp * vec4(vertexPosition, 1.0);
}
