#version 450
// Snow (Weather.cpp; the shared parts: particles.glsl).
//   mode 0: flakes, squares box.z pixels across snapped to the pixel grid (crisp at low render resolutions), each its
//           own size up to look.w either way, drifting down and fluttering (three layers of boxes: near, mid, far)
//   mode 1: wind streaks, lines box.z pixels thin and box.y m long racing along the wind (box.w m/s) a little over the
//           ground, each living a moment (look.y: the share alive), sheltered like the snow
#include "particles.glsl"

void main() {
    uint id = particleId();
    vec2 q = quadCorner();
    vQuad = q;
    vec3 vel = vec3(slant.x, -box.w, slant.y);
    vec3 p, w;
    float alive;
    if (mode == 0) { // a snowflake: drifting down through the repeating box, a few pixels square
        vec3 r = vec3(hash(id), hash(id + 1u), hash(id + 2u));
        p = cameraPos + (fract((r * box.x + vel * time - cameraPos) / box.x) - 0.5) * box.x;
        float ph = hash(id + 5u) * 6.2832;
        p += vec3(sin(time * 1.3 + ph), 0.0, cos(time * 1.1 + ph * 1.7)) * 0.3; // fluttering
        alive = step(hash(id + 3u), rainAt(p)) * openSky(p);
        float d = length(p - cameraPos);
        vFade = (1.0 - smoothstep(box.x * 0.3, box.x * 0.5, d)) * smoothstep(box.x * 0.03, box.x * 0.08, d);
        vec4 clip = viewProj * vec4(p, 1.0);
        vec2 px = (clip.xy / clip.w * 0.5 + 0.5) * resolution;
        float n = max(floor(box.z * (1.0 + (hash(id + 7u) - 0.5) * 1.6 * look.w) + 0.5), 1.0); // its own size
        px = floor(px) + (mod(n, 2.0) > 0.5 ? 0.5 : 0.0); // odd sizes on a pixel's centre, even on its corner
        vQuad = vec2(q.x, q.y * 2.0 - 1.0);
        px += vQuad * n * 0.5;
        vGlow = alive > 0.5 ? lampGlow(p) : vec3(0.0);
        gl_Position = alive > 0.5 && clip.w > 0.0 ? vec4((px / resolution * 2.0 - 1.0) * clip.w, clip.z, clip.w) : vec4(2.0, 2.0, 2.0, 1.0);
        return;
    }
    if (mode == 1) { // a wind streak: a moment's line of blown snow, near the ground, along the wind
        float t = time * 0.7 + hash(id);
        uint cycle = uint(floor(t));
        float life = fract(t);
        vec2 r = vec2(hash(id ^ (cycle * 2654435761u)), hash((id + 1u) ^ (cycle * 2246822519u)));
        vec2 at = cameraPos.xz + rainSlope() * cameraPos.y;
        vec2 q2 = at + (fract((r * box.x - at) / box.x) - 0.5) * box.x;
        float top = shelterTopAt(q2);
        vec2 wdir = length(slant) > 1e-3 ? normalize(slant) : vec2(1.0, 0.0);
        float h = 0.04 + hash(id + 9u) * hash(id + 9u) * 1.4; // mostly low, skimming the ground
        p = vec3(q2.x - rainSlope().x * top, top + h, q2.y - rainSlope().y * top);
        p.xz += wdir * box.w * 1.4 * (life - 0.5) * 1.4;     // racing along over its life (~1.4 s)
        float len = box.y * (0.5 + hash(id + 11u));
        alive = step(-1e8, top) * step(hash(id + 3u), look.y) * openSky(p); // sheltered like the snow: none in a wall's lee or under a roof
        float d = length(p - cameraPos);
        vFade = sin(3.14159 * life) * (1.0 - smoothstep(box.x * 0.3, box.x * 0.5, d)) * smoothstep(0.5, 2.0, d);
        vec4 ca = viewProj * vec4(p, 1.0), cb = viewProj * vec4(p + vec3(wdir.x, 0.0, wdir.y) * len, 1.0);
        vGlow = vec3(0.0);
        if (ca.w <= 0.05 || cb.w <= 0.05 || alive < 0.5) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; }
        vGlow = lampGlow(p);
        vec2 pa = (ca.xy / ca.w * 0.5 + 0.5) * resolution, pb = (cb.xy / cb.w * 0.5 + 0.5) * resolution;
        vec2 along = pb - pa, across = length(along) > 1e-3 ? vec2(-along.y, along.x) / length(along) : vec2(0.0, 1.0);
        vec2 px = mix(pa, pb, q.y) + across * q.x * max(box.z, 1.0) * 0.5;
        vec4 c = mix(ca, cb, q.y);
        gl_Position = vec4((px / resolution * 2.0 - 1.0) * c.w, c.z, c.w);
        return;
    }
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
}
