#version 450
// The clouds' shadow on the ground: one texel per patch of a square around the camera, each the transmittance
// of a ray from the shadow plane towards the sun through the layer and the banks (no lighting, a few cheap steps).
// The lit shader looks it up where the sun's ray through a pixel crosses the plane (include/lighting.glsl).
#include "include/clouds.glsl"

uniform vec4 area;    // world xz of the map's corner, its size, the plane's height
uniform vec3 sunDir;  // towards the sun
uniform vec2 resolution;
out vec4 finalColor;

void main() {
    vec2 uv = gl_FragCoord.xy / resolution;
    vec3 ro = vec3(area.x + uv.x * area.z, area.w, area.y + uv.y * area.z);
    float od = 0.0, h;
    for (int k = 0; k <= MAX_LAYERS; ++k) {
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
    finalColor = vec4(vec3(exp(-od * shape.y * kExtinction)), 1.0);
}
