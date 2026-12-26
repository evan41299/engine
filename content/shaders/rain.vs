#version 450
// Rain around the camera (Weather.cpp): no buffers and no simulation. Each instance is a drop at a fixed place in a
// world-space box of rain that repeats and falls forever; the camera moves through it (real parallax), drops only
// show where it's raining (the cloud rain mask, or the world's rain) and where nothing is over them (the shelter map).
// Three of these at different box sizes are the LOD layers: dense fine streaks close, sparse long ones far.
// mode 0: streaks; mode 1: splashes on the ground (the shelter map's top surface), each living a moment;
// mode 2: snowflakes, squares box.z pixels across snapped to the pixel grid (crisp at low render resolutions), each
// its own size up to look.w either way; mode 3: wind streaks, lines box.z pixels thin and box.y m long blowing along the
// wind (box.w m/s) a little over the ground, each living a moment (look.y: the share alive).
uniform mat4 viewProj;
uniform vec3 cameraPos;
uniform float time;
uniform int mode;
uniform vec4 box;          // size (m), streak length (m), streak width (m), fall speed (m/s)
uniform vec4 look;         // opacity, world rain 0..1, seed, -
uniform vec2 slant;        // m/s sideways
uniform sampler2D shelterMap;
uniform vec4 shelterArea;  // xz corner, size (0: none)
uniform vec2 shelterSlope; // sideways drift per metre fallen the shelter map was drawn along (Weather.cpp)
uniform sampler2D rainMask;
uniform vec4 rainMaskArea; // xz corner, size (0: rain everywhere at look.y)
uniform vec2 resolution;   // the target's pixels (snowflakes are sized and snapped in them)
layout(location = 0) out vec2 vQuad;  // x across -1..1, y along 0 (head) .. 1 (tail)
layout(location = 1) out float vFade;
layout(location = 2) out vec3 vGlow; // lamplight on it (linear)
uniform int lampCount;               // the lamps nearest the camera (Weather.cpp): flakes and drops light up near them
uniform vec4 lampPos[8];             // position, range
uniform vec4 lampColor[8];           // linear color (intensity in), cos of a spot's outer half-angle (-1: all round)
uniform vec4 lampDir[8];             // a spot's direction, cos of its inner half-angle

vec3 lampGlow(vec3 p) { // as a surface facing each lamp would be lit (same falloff and cone), brighter looking toward it
    vec3 sum = vec3(0.0), view = normalize(p - cameraPos);
    for (int k = 0; k < lampCount; ++k) {
        vec3 to = lampPos[k].xyz - p;
        float d2 = dot(to, to), range = lampPos[k].w;
        if (d2 >= range * range) continue;
        float d = sqrt(d2);
        float atten = (1.0 - d / range) / max(d2, 0.09);
        if (lampColor[k].w > -1.0) {
            float c = dot(-to / max(d, 1e-4), lampDir[k].xyz);
            float e = clamp((c - lampColor[k].w) / max(lampDir[k].w - lampColor[k].w, 1e-4), 0.0, 1.0);
            atten *= e * e;
        }
        float forward = max(dot(view, to / max(d, 1e-4)), 0.0); // flakes light up most against the lamp: forward scattering
        sum += lampColor[k].rgb * atten * (1.0 + 4.0 * forward * forward * forward * forward);
    }
    return sum;
}

float hash(uint x) {
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return float(x & 0xFFFFFFu) / 16777215.0;
}

float rainAt(vec3 p) {
    if (rainMaskArea.z <= 0.0) return look.y;
    vec2 uv = (p.xz - rainMaskArea.xy) / rainMaskArea.z;
    return all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0))) ? texture(rainMask, uv).g : 0.0;
}

// The shelter map is drawn along the rain (Weather.cpp): a point's texel is where its rain path lands, x + slope y.
vec2 rainSlope() { return shelterSlope; }
float shelterTopAt(vec2 q) { // the first surface the rain on the path through q (projected) hits (very low: none)
    if (shelterArea.z <= 0.0) return -1e9;
    vec2 uv = (q - shelterArea.xy) / shelterArea.z;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return -1e9;
    float v = texture(shelterMap, uv).r;
    return v > 0.0 ? v - 10000.0 : -1e9;
}
float shelterTop(vec3 p) { return shelterTopAt(p.xz + rainSlope() * p.y); }

// Whether rain reaches p: nothing on its path above p (with wind that path slants, so a wall upwind keeps it off).
float openSky(vec3 p) { return step(shelterTop(p), p.y + 0.02); }

void main() {
    uint id = uint(gl_InstanceIndex) * 4u + uint(look.z) * 7919u;
    const vec2 corners[6] = vec2[](vec2(-1, 0), vec2(1, 0), vec2(1, 1), vec2(-1, 0), vec2(1, 1), vec2(-1, 1));
    vec2 q = corners[gl_VertexIndex];
    vQuad = q;
    vec3 vel = vec3(slant.x, -box.w, slant.y);
    vec3 p, w;
    float alive;
    if (mode == 2) { // a snowflake: drifting down through the repeating box, a few pixels square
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
    if (mode == 3) { // a wind streak: a moment's line of blown snow, near the ground, along the wind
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
    if (mode == 0) {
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
