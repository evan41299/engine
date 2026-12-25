#version 450
// The half-resolution clouds (clouds.fs) over the scene: drawn with blending src + dst * src.a, so the scene
// shows through by the clouds' transmittance and their light adds on top.
#include "include/color.glsl"
#include "include/skyfog.glsl"

uniform sampler2D clouds;   // rgb light (linear), a transmittance
uniform sampler2D sceneDepth; // full resolution (1 = nothing drawn): which side of a silhouette this pixel is on
uniform vec2 resolution;    // the scene target's size
uniform float exposure;
uniform int hdrOutput;      // 1: the post chain tonemaps (stay linear)
uniform mat4 invViewProj;   // for each pixel's direction
uniform vec3 cameraPos;
uniform vec3 fogColor;      // linear (World Settings > Fog)
uniform float fogDensity, fogHeight;
out vec4 finalColor;

const vec4 kClear = vec4(0.0, 0.0, 0.0, 1.0); // no cloud: no light, the scene seen through whole

// Bilinear by hand, from the texels on this pixel's side of a silhouette only: half-res texels marked "geometry in
// front of the clouds" (alpha < 0) and cloudy ones are never mixed, or the sky beside an object would get a rim of
// clear sky (a light outline against dark cloud) and the object a fringe of cloud.
vec4 cloudSample(vec2 uv, bool sky) {
    vec2 size = vec2(textureSize(clouds, 0)), p = uv * size - 0.5, f = fract(p);
    ivec2 base = ivec2(floor(p));
    vec4 cloudy = vec4(0.0);
    float wCloudy = 0.0, wBlocked = 0.0;
    for (int k = 0; k < 4; ++k) {
        ivec2 o = ivec2(k & 1, k >> 1);
        vec4 c = texelFetch(clouds, clamp(base + o, ivec2(0), ivec2(size) - 1), 0);
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        if (c.a < 0.0) wBlocked += w;
        else cloudy += c * w, wCloudy += w;
    }
    if (sky) return wCloudy > 0.0 ? cloudy / wCloudy : kClear;          // the sky: only what clouds there are
    if (wBlocked > 0.0) return kClear;                                 // an object's edge: it's in front of them
    return cloudy / max(wCloudy, 1e-6);                                // something far behind the clouds
}

void main() {
    vec2 uv = gl_FragCoord.xy / resolution;
    vec4 c = cloudSample(uv, texelFetch(sceneDepth, ivec2(gl_FragCoord.xy), 0).r >= 0.9999);
    // Fogged like the sky behind (already fogged): mix(light + T sky, fog, f) = (1-f) light + f fog (1-T) + T fogged sky.
    vec4 far = invViewProj * vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    float f = skyFogAmount(normalize(far.xyz / far.w - cameraPos), fogDensity, fogHeight);
    c.rgb = (1.0 - f) * c.rgb + f * fogColor * (1.0 - c.a);
    vec3 light = hdrOutput != 0 ? c.rgb : toSrgb(tonemapAces(c.rgb * exposure));
    finalColor = vec4(light, c.a);
}
