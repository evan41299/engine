// The weather's particles, shared by rain.vs and snow.vs (Weather.cpp): no buffers and no simulation. Each instance
// is a particle at a fixed place in a world-space box that repeats around the camera and falls forever; the camera
// moves through it (real parallax). Particles show only where it's raining or snowing (the cloud rain mask, or the
// world's amount) and where nothing is over them (the shelter map). How many there are and how big each layer of
// boxes is: engine/src/render/weather/Particles.hpp.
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


// Where this instance's quad corner is: x across -1..1, y along 0..1.
vec2 quadCorner() {
    const vec2 corners[6] = vec2[](vec2(-1, 0), vec2(1, 0), vec2(1, 1), vec2(-1, 0), vec2(1, 1), vec2(-1, 1));
    return corners[gl_VertexIndex];
}
uint particleId() { return uint(gl_InstanceIndex) * 4u + uint(look.z) * 7919u; }
float distanceFade(vec3 p, float nearStart, float nearEnd) { // hide the box's far edges, and particles in your face
    float d = length(p - cameraPos);
    return (1.0 - smoothstep(box.x * 0.3, box.x * 0.5, d)) * smoothstep(box.x * nearStart, box.x * nearEnd, d);
}
