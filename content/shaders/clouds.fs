#version 450
// Volumetric clouds, after Unreal's Volumetric Cloud and Horizon Zero Dawn's (Schneider 2015, Hillaire 2016):
// a layer between two altitudes over a curved planet, its density from tiling 3D noise shaped by a coverage
// (weather) map and a height profile, lit by the sun (a short march towards it, with an approximation of
// multiple scattering) and the sky's ambient. Optimized for a game frame:
//  - half resolution, a per-pixel jittered start that changes every frame, blended with last frame's result
//    reprojected to where the clouds were (so a few dozen steps look like hundreds);
//  - cheap density (no detail noise) to skip empty air at double steps, detail only inside clouds;
//  - the march stops at the scene's depth, at full opacity, and past the fade-out distance.
// Output: rgb in-scattered light (linear), a transmittance; composited by clouds_composite.fs.
#include "include/color.glsl"

uniform sampler3D shapeNoise;  // RGBA: perlin-worley, then worley fbm at 1x / 2x / 4x frequency (tiles)
uniform sampler3D detailNoise; // RGB: worley fbm at 3 frequencies (tiles)
uniform sampler2D sceneDepth;  // the scene's depth buffer (1 = nothing drawn)
uniform sampler2D history;     // last frame's output
uniform sampler2D weatherMap;  // r coverage, g cloud type, b density, over weatherRect
uniform mat4 invViewProj;      // clip -> world, this frame
uniform mat4 prevViewProj;     // world -> clip, last frame (reprojection)
uniform vec3 cameraPos;
uniform vec2 resolution;       // this pass's size in pixels
uniform vec4 layer;            // bottom altitude, top altitude, planet radius, fade-out distance (m)
uniform vec4 shape;            // coverage 0..1, density (extinction scale), shape tile size (m), detail tile size (m)
uniform vec4 look;             // detail erosion 0..1, cloud type 0 flat .. 1 towering, ambient scale, powder 0..1
uniform vec4 wind;             // xyz drift (m/s), time (s)
uniform vec4 weatherRect;      // world xz of the map's corner, its size (0: no map)
uniform vec3 sunDir;           // towards the sun
uniform vec3 sunColor;         // linear, intensity baked in
uniform vec3 ambientTop, ambientBottom; // linear sky light at the layer's top and bottom
uniform int steps;             // primary samples across the layer
uniform int lightSteps;        // samples towards the sun
uniform int frameIndex;        // jitter pattern
uniform int historyValid;      // 0: first frame or resized
out vec4 finalColor;

const float kExtinction = 0.025; // per metre at density 1 (real cumulus ~0.02..0.1; less reads better at game scale)

float remap(float v, float a, float b, float c, float d) { return c + (v - a) / max(b - a, 1e-5) * (d - c); }

// Ray vs sphere centred at c: distances to entry/exit (exit < 0: missed or behind).
vec2 sphere(vec3 ro, vec3 rd, vec3 c, float r) {
    vec3 o = ro - c;
    float b = dot(o, rd), q = dot(o, o) - r * r, h = b * b - q;
    if (h < 0.0) return vec2(-1.0);
    h = sqrt(h);
    return vec2(-b - h, -b + h);
}

vec3 planetCentre() { return vec3(cameraPos.x, -layer.z, cameraPos.z); } // under the camera: the layer curves away from it
float heightIn(vec3 p) { return (length(p - planetCentre()) - layer.z - layer.x) / (layer.y - layer.x); } // 0 bottom .. 1 top

// Coverage, type and density here: the settings, broken up by large-scale noise, or the weather map's where it reaches.
vec3 weather(vec3 p) {
    float n = texture(shapeNoise, vec3(p.xz / (shape.z * 6.0), 0.37)).g; // a slow worley field: clumps and gaps
    vec3 w = vec3(clamp(remap(n, 1.0 - shape.x * 1.35, 1.0, 0.0, 1.0) + shape.x * 0.25, 0.0, 1.0) * step(0.001, shape.x), look.y, 1.0);
    if (weatherRect.z > 0.0) {
        vec2 uv = (p.xz - weatherRect.xy) / weatherRect.zw;
        if (all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)))) {
            vec4 m = texture(weatherMap, uv);
            w = vec3(max(w.x, m.r), mix(w.y, m.g, m.r), mix(1.0, m.b * 2.0, m.r));
        }
    }
    return w;
}

// Rounded bottoms, tops that thin out: flat stratus (type 0) to towering cumulus (type 1).
float heightProfile(float h, float type) {
    float top = mix(0.3, 1.0, type);
    return smoothstep(0.0, 0.08, h) * (1.0 - smoothstep(top * mix(0.35, 0.65, type), top, h));
}

float density(vec3 p, float h, bool detail) {
    if (h < 0.0 || h > 1.0) return 0.0;
    vec3 w = weather(p);
    if (w.x <= 0.0) return 0.0;
    vec3 q = p + wind.xyz * wind.w + vec3(h * h * 600.0, 0.0, 0.0) * sign(wind.x); // wind, tops leaning downwind
    vec4 n = textureLod(shapeNoise, q / shape.z, 0.0);
    float fbm = dot(n.gba, vec3(0.625, 0.25, 0.125));
    float base = remap(n.r, fbm - 1.0, 1.0, 0.0, 1.0) * heightProfile(h, w.y);
    float d = clamp(remap(base, 1.0 - w.x, 1.0, 0.0, 1.0), 0.0, 1.0) * w.x;
    if (detail && d > 0.0 && look.x > 0.0) {
        vec3 dn = textureLod(detailNoise, q / shape.w, 0.0).rgb;
        float dfbm = dot(dn, vec3(0.625, 0.25, 0.125));
        float erode = mix(dfbm, 1.0 - dfbm, clamp(h * 6.0, 0.0, 1.0)) * look.x; // wispy at the bottom, billowing above
        d = clamp(remap(d, erode * 0.8, 1.0, 0.0, 1.0), 0.0, 1.0);
    }
    return d * w.z;
}

float hg(float c, float g) {
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(1.0 + g2 - 2.0 * g * c, 1.5));
}

// Optical depth towards the sun: a few samples, further apart as they go (the far ones only darken a little).
float sunDepth(vec3 p) {
    float od = 0.0, t = 0.0, len = (layer.y - layer.x) * 0.6 / float(lightSteps * lightSteps);
    for (int i = 0; i < lightSteps; ++i) {
        float dt = len * float(2 * i + 1); // t grows quadratically
        t += dt;
        vec3 s = p + sunDir * (t - dt * 0.5);
        float h = heightIn(s);
        if (h > 1.0) break;
        od += density(s, h, i < 2) * dt;
    }
    return od * shape.y * kExtinction;
}

// Interleaved gradient noise (Jimenez): a different, well-spread offset per pixel and frame.
float jitter() {
    vec2 px = gl_FragCoord.xy + float(frameIndex % 16) * vec2(47.0, 17.0);
    return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
}

void main() {
    vec2 uv = gl_FragCoord.xy / resolution;
    vec4 far = invViewProj * vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    vec3 rd = normalize(far.xyz / far.w - cameraPos), ro = cameraPos;

    // How far the scene lets us see: its depth, unless nothing was drawn there.
    float sceneDist = 1e9;
    float z = texture(sceneDepth, uv).r;
    if (z < 0.9999) {
        vec4 wp = invViewProj * vec4(uv * 2.0 - 1.0, z * 2.0 - 1.0, 1.0);
        sceneDist = length(wp.xyz / wp.w - ro);
    }

    // The part of the ray inside the layer (between the two shells; the nearer stretch if it crosses twice).
    vec3 c = planetCentre();
    vec2 inner = sphere(ro, rd, c, layer.z + layer.x), outer = sphere(ro, rd, c, layer.z + layer.y);
    float camH = length(ro - c) - layer.z;
    float t0, t1;
    if (camH < layer.x) { t0 = inner.y; t1 = outer.y; }                                      // below: up through it
    else if (camH > layer.y) { t0 = outer.x; t1 = inner.x > 0.0 ? inner.x : outer.y; }        // above: down into it
    else { t0 = 0.0; t1 = inner.x > 0.0 ? inner.x : outer.y; }                                // inside
    t1 = min(t1, min(sceneDist, layer.w));
    vec3 light = vec3(0.0);
    float T = 1.0, depthSum = 0.0, depthWeight = 0.0;
    if (t0 >= 0.0 && t1 > t0) {
        float span = t1 - t0;
        int n = int(mix(float(steps), float(steps) * 2.0, clamp(span / (layer.y - layer.x) / 8.0, 0.0, 1.0))); // grazing rays: more
        float dt = span / float(n), t = t0 + dt * jitter();
        float mu = dot(rd, sunDir);
        // Two lobes (a bright forward one, a little back-scatter) and three octaves of multiple scattering:
        // each softer, dimmer and seeing less of the extinction (Hillaire 2016 / Wrenninge).
        vec3 phases = vec3(mix(hg(mu, 0.8), hg(mu, -0.3), 0.3), mix(hg(mu, 0.4), hg(mu, -0.15), 0.3), 1.0 / (4.0 * PI));
        for (int i = 0; i < n * 2 && t < t1; ++i) {
            vec3 p = ro + rd * t;
            float h = heightIn(p);
            if (density(p, h, false) <= 0.0) { t += dt * 2.0; continue; } // empty air: bigger strides
            float d = density(p, h, true);
            if (d > 0.0) {
                float sigma = d * shape.y * kExtinction;
                float od = sunDepth(p);
                vec3 sun = sunColor * (phases.x * exp(-od) + 0.6 * phases.y * exp(-od * 0.3) + 0.45 * phases.z * exp(-od * 0.1));
                float powder = mix(1.0, 1.0 - exp(-sigma * 120.0), look.w); // dark edges facing the sun (Schneider)
                vec3 amb = mix(ambientBottom, ambientTop, sqrt(h)) * look.z * 1.3; // the whole sky dome lights them
                vec3 lum = (sun * powder + amb) * sigma; // scattering = extinction (no absorption in water droplets)
                float tr = exp(-sigma * dt);
                light += T * (lum - lum * tr) / max(sigma, 1e-6); // integrated over the step (energy conserving)
                depthSum += t * T * (1.0 - tr), depthWeight += T * (1.0 - tr);
                T *= tr;
                if (T < 0.01) { T = 0.0; break; }
            }
            t += dt;
        }
        // Distant clouds sink into the haze.
        float dist = depthWeight > 0.0 ? depthSum / depthWeight : t0;
        float fade = exp(-max(dist - layer.w * 0.4, 0.0) / (layer.w * 0.25));
        light *= fade;
        T = mix(1.0, T, fade);
    }

    // Temporal: blend with last frame's result where these clouds were (the coverage-weighted depth; the
    // layer's entry when there are none), unless that's off screen.
    vec4 result = vec4(light, T);
    if (historyValid != 0) {
        float dist = depthWeight > 0.0 ? depthSum / depthWeight : (t0 >= 0.0 ? max(t0, 1.0) : 1e5);
        vec4 prev = prevViewProj * vec4(ro + rd * dist, 1.0);
        vec2 puv = prev.xy / prev.w * 0.5 + 0.5;
        if (prev.w > 0.0 && all(greaterThanEqual(puv, vec2(0.0))) && all(lessThanEqual(puv, vec2(1.0)))) {
            vec4 h = texture(history, puv);
            result = mix(result, h, 0.88);
        }
    }
    finalColor = result;
}
