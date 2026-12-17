#version 330
// Post-effect template. An effect file (*.post.glsl) defines
//
//     vec3 post(vec2 uv)   // uv: 0..1 across the image; return this pixel's color
//
// and reads the image so far with source(uv). Its uniforms become parameters (same @range,
// @color, @enum, @group annotations as materials), edited in Project Settings > Rendering > Post Processing.
// A line `// @stage(output)` runs the effect after upscaling, at window resolution (for CRT
// masks and scanlines that need real screen pixels); otherwise it runs at render resolution.
#include "include/color.glsl"

in vec2 fragTexCoord;
out vec4 finalColor;

uniform sampler2D texture0;     // the image so far
uniform vec2 resolution;        // this pass's size in pixels
uniform vec2 renderResolution;  // the 3D render resolution (equal to resolution unless @stage(output))
uniform float time;             // seconds
uniform float exposure;         // World Settings exposure (the tonemapper applies it)
uniform sampler2D bloomTex;     // blurred bright parts (when bloom is on)
uniform float bloomIntensity;   // 0 = no bloom this frame

vec3 source(vec2 uv) { return texture(texture0, uv).rgb; }
// Integer pixel coordinate of this fragment (bottom-left origin), for dither patterns.
ivec2 pixel() { return ivec2(gl_FragCoord.xy); }

#pragma material

void main() { finalColor = vec4(post(fragTexCoord), 1.0); }
