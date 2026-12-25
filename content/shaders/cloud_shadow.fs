#version 450
// The clouds' shadow on the ground: one texel per patch of a square around the camera, each the transmittance
// of a ray from the shadow plane towards the sun through the layer and the banks (no lighting, a few cheap steps).
// The lit shader looks it up where the sun's ray through a pixel crosses the plane (include/lighting.glsl).
#include "include/clouds.glsl"

uniform vec4 area;    // world xz of the map's corner, its size, the plane's height
uniform vec3 sunDir;  // towards the sun
uniform vec2 resolution;
uniform int shadowsOn;   // 0: only the rain mask (the sun is down, or cloud shadows are off)
uniform int rainOn;      // 1: g = how hard it rains here (World Settings > Weather)
uniform int rainEverywhere; // the world's rain doesn't wait for clouds
out vec4 finalColor;

void main() {
    vec2 uv = gl_FragCoord.xy / resolution;
    vec3 ro = vec3(area.x + uv.x * area.z, area.w, area.y + uv.y * area.z);
    float od = 0.0, h;
    for (int k = 0; k <= MAX_LAYERS && shadowsOn != 0; ++k) {
        vec2 s;
        if (k < MAX_LAYERS) {
            if (k >= layerCount) continue;
            s = layerSpan(ro, sunDir, k);
            s.y = min(s.y, s.x + (layerShape[k].y - layerShape[k].x) * 3.0); // slanting sun: enough of it
        } else {
            if (bankCount == 0) continue;
            s = box(ro, sunDir, banksMin, banksMax);
        }
        s.x = max(s.x, 0.0);
        if (s.y <= s.x) continue;
        const int n = 12;
        float dt = (s.y - s.x) / float(n);
        for (int i = 0; i < n; ++i) od += cloudDensity(ro + sunDir * (s.x + (float(i) + 0.5) * dt), false, h) * dt;
    }
    float rain = rainOn != 0 ? max(rainAt(vec3(ro.x, ro.y - 100.0, ro.z)), rainEverywhere != 0 ? rainWorld : 0.0) : 0.0;
    finalColor = vec4(exp(-od * shape.y * kExtinction), rain, 0.0, 1.0);
}
