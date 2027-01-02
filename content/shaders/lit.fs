#version 450
// Lit fragment template: builds the SurfaceInput, lets the material fill a Surface, then lights,
// fogs and tonemaps it (or leaves tonemapping to the post chain). Errors in a material are reported against the material's own file.
#include "include/surface.glsl"
#include "include/lighting.glsl"
#include "include/lod.glsl"
#include "include/debugview.glsl"

in vec3 vWorldPos;
in vec3 vLocalPos;
in vec3 vNormal;
in vec3 vLocalNormal;
in vec3 vObjectPos;
flat in vec3 vObjectUp;
in vec3 vPatternPos;
in vec3 vPatternNormal;
in vec2 vUV;
in vec4 vColor;
noperspective in vec2 vUVAffine;

#ifdef INSTANCED
flat in vec4 vTint; // per instance
#define colDiffuse vTint
#else
uniform vec4 colDiffuse; // MeshRenderer tint (sRGB)
#endif
out vec4 finalColor;

#pragma material

void main() {
    // The LOD dither's discard waits until the end: bump normals (dFdx) and texture mips need this pixel's 2x2
    // neighbours alive, or the kept half of the dither shades black (NaN) on most GPUs (llvmpipe keeps them running).
    bool lodGone = lodDithered();
    SurfaceInput i;
    i.worldPos = vWorldPos;
    i.localPos = vLocalPos;
    i.normal = normalize(gl_FrontFacing ? vNormal : -vNormal);
    i.localNormal = normalize(vLocalNormal);
    i.patternPos = vPatternPos;
    i.patternNormal = normalize(gl_FrontFacing ? vPatternNormal : -vPatternNormal);
    i.objectPos = vObjectPos;
    i.objectUp = vObjectUp;
    i.viewDir = normalize(viewPos - vWorldPos);
    i.uv = retro.z > 0.0 ? mix(vUV, vUVAffine, retro.z) : vUV; // Retro Precision: affine (warping) textures
    i.vertexColor = vColor;
    i.tint = vec4(toLinear(colDiffuse.rgb), colDiffuse.a);
    i.time = time;

    Surface s = defaultSurface(i);
    surface(i, s);
#ifdef WEATHER
    applyWeather(s, i); // the material includes engine:weather/shaders/weather.glsl
#endif
    if (lodGone || s.alpha < s.alphaClip) discard;
    if (viewMode != 0) { // a debug view (the editor's View Mode menu)
        finalColor = vec4(debugView(s, i), s.alpha);
        return;
    }

    vec3 color = s.unlit ? s.emissive : shade(s, i);
    color = applyFog(color, length(viewPos - vWorldPos));
    finalColor = vec4(toOutput(color), s.alpha);
}
