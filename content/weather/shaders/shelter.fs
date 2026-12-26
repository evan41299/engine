#version 450
layout(location = 0) in float vHeight;
out vec4 finalColor;
void main() { finalColor = vec4(vHeight + 10000.0, 0.0, 0.0, 1.0); } // offset: cleared to 0 means "nothing over this spot"
