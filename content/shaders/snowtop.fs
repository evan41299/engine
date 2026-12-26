#version 450
// The raised snow's height grid (Weather.cpp, SnowCaps.hpp): seen along the falling snow, each texel keeps the height of
// the first surface on its path (the target's cleared to -1e9: nothing there).
layout(location = 0) in float vHeight;
out vec4 finalColor;
void main() { finalColor = vec4(vHeight, 0.0, 0.0, 1.0); }
