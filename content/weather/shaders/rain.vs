#version 450
// Rain (Weather.cpp; the shared parts: particles.glsl). Three layers of boxes at different sizes are its levels of
// detail: dense fine streaks close, sparse long ones far.
//   mode 0: drops, tapered streaks falling along the wind
//   mode 1: splashes on the ground (the shelter map's top surface), each living a moment
#include "particles.glsl"

void main() {
    uint id = particleId();
    vec2 q = quadCorner();
    vQuad = q;
    vec3 vel = vec3(slant.x, -box.w, slant.y);
    vec3 p, w;
    float alive;
    if (mode == 0) { // a drop: a streak along its fall
        vec3 r = vec3(hash(id), hash(id + 1u), hash(id + 2u));
        p = cameraPos + (fract((r * box.x + vel * time - cameraPos) / box.x) - 0.5) * box.x; // the repeating box around the camera
        vec3 dir = normalize(vel);
        alive = step(hash(id + 3u), rainAt(p)) * openSky(p);
        vec3 side = normalize(cross(dir, cameraPos - p)) * box.z;
        w = p + side * q.x - dir * box.y * q.y;
        float d = length(p - cameraPos);
        vFade = (1.0 - smoothstep(box.x * 0.3, box.x * 0.5, d)) * smoothstep(box.x * 0.06, box.x * 0.18, d); // each layer only past its own near distance, hide the box's edges, and drops in your face
    } else {
        // A splash: every 1/rate seconds a new spot (per instance), a moment's life on the surface there.
        float rate = 2.5, t = time * rate + hash(id);
        uint cycle = uint(floor(t));
        float life = fract(t);
        vec2 r = vec2(hash(id ^ (cycle * 2654435761u)), hash((id + 1u) ^ (cycle * 2246822519u)));
        // Pinned to the world like the drops (the box repeats around the camera; it doesn't carry them along).
        // A spot in the shelter map's space (where rain paths land), the splash where that path hits the first surface.
        vec2 at = cameraPos.xz + rainSlope() * cameraPos.y;
        vec2 q2 = at + (fract((r * box.x - at) / box.x) - 0.5) * box.x;
        float top = shelterTopAt(q2);
        p = vec3(q2.x - rainSlope().x * top, top, q2.y - rainSlope().y * top);
        alive = step(-1e8, top) * step(hash(id + 3u), rainAt(p)) * step(life, 0.35);
        float size = box.z * (0.3 + life * 2.0);
        vec3 toCam = normalize(cameraPos - p), side = normalize(cross(vec3(0, 1, 0), toCam));
        w = p + vec3(0.0, 0.01, 0.0) + side * q.x * size + vec3(0, 1, 0) * q.y * size * 0.7;
        vFade = (1.0 - life / 0.35) * (1.0 - smoothstep(box.x * 0.3, box.x * 0.5, length(p.xz - cameraPos.xz)));
    }
    vGlow = alive > 0.5 ? lampGlow(p) : vec3(0.0);
    gl_Position = alive > 0.5 ? viewProj * vec4(w, 1.0) : vec4(2.0, 2.0, 2.0, 1.0); // dead: off screen
}
