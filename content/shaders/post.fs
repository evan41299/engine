#version 450
// Post-effect template. An effect file (*.post.glsl) defines
//
//     vec3 post(vec2 uv)   // uv: 0..1 across the image; return this pixel's color
//
// and reads the image so far with source(uv). Its uniforms become parameters (same @range,
// @color, @enum, @group annotations as materials), edited in Project Settings > Rendering > Post Processing.
// A line `// @stage(output)` runs the effect after upscaling, at window resolution (for CRT
// masks and scanlines that need real screen pixels); otherwise it runs at render resolution.
// Depth and normals from the prepass: sceneDepth(uv), sceneNormal(uv), sceneWorldPos(uv) (render
// resolution effects only; hasDepth == 0 when the view has no prepass, e.g. wireframe).
#include "include/color.glsl"
#include "include/gbuffer.glsl"

in vec2 fragTexCoord;
out vec4 finalColor;

uniform sampler2D texture0;     // the image so far
uniform vec2 resolution;        // this pass's size in pixels
uniform vec2 renderResolution;  // the 3D render resolution (equal to resolution unless @stage(output))
uniform float time;             // seconds
uniform float exposure;         // World Settings exposure (the tonemapper applies it)
uniform sampler2D bloomTex;     // blurred bright parts (when bloom is on)
uniform float bloomIntensity;   // 0 = no bloom this frame
uniform sampler2D depthNormalTex; // the prepass G-buffer (include/gbuffer.glsl)
uniform int hasDepth;
uniform vec3 cameraPos, cameraForward;
uniform vec3 cameraRight, cameraUp; // scaled by tan(half fov): the frustum at 1 m

vec3 source(vec2 uv) { return texture(texture0, uv).rgb; }
// View depth in metres along the camera's forward; 0 where nothing was drawn (the sky).
float sceneDepth(vec2 uv) { return hasDepth != 0 ? gbufViewDepth(texture(depthNormalTex, uv)) : 0.0; }
vec3 sceneNormal(vec2 uv) { return hasDepth != 0 ? gbufNormal(texture(depthNormalTex, uv)) : vec3(0.0, 1.0, 0.0); }
// The direction through this pixel, scaled so its forward part is 1 (pos = cameraPos + viewRay * depth).
vec3 viewRay(vec2 uv) { return cameraForward + (uv.x * 2.0 - 1.0) * cameraRight + (uv.y * 2.0 - 1.0) * cameraUp; }
vec3 sceneWorldPos(vec2 uv) { return cameraPos + viewRay(uv) * sceneDepth(uv); }
// Integer pixel coordinate of this fragment (bottom-left origin), for dither patterns.
ivec2 pixel() { return ivec2(gl_FragCoord.xy); }

#pragma material

void main() { finalColor = vec4(post(fragTexCoord), 1.0); }
