#version 450
// The shelter map (Weather.cpp): seen from straight above, each texel keeps the height of the highest surface.
in vec3 vertexPosition;
uniform mat4 mvp;
uniform mat4 matModel;
layout(location = 0) out float vHeight;
void main() {
    vHeight = (matModel * vec4(vertexPosition, 1.0)).y;
    gl_Position = mvp * vec4(vertexPosition, 1.0);
}
