#version 450
// Volumetric clouds, after Unreal's Volumetric Cloud and Horizon Zero Dawn's (Schneider 2015, Hillaire 2016): the
// sky layer and the cloud banks (include/clouds.glsl), lit by the sun (a short march towards it, with an
// approximation of multiple scattering) and the sky's ambient. Optimized for a game frame:
//  - half resolution, a per-pixel jittered start that changes every frame, blended with last frame's result
//    reprojected to where the clouds were (so a few dozen steps look like hundreds);
//  - cheap density (no detail noise) to skip empty air at double steps, detail only inside clouds;
//  - only the stretches of the ray inside the layer or the banks' boxes are marched, stopping at the scene's
//    depth, at full opacity, and past the fade-out distance.
// Output: rgb in-scattered light (linear), a transmittance; composited by clouds_composite.fs.
#include "include/clouds.glsl"

uniform sampler2D sceneDepth;  // the scene's depth buffer (1 = nothing drawn)
uniform sampler2D history;     // last frame's output
uniform mat4 invViewProj;      // clip -> world, this frame
uniform mat4 prevViewProj;     // world -> clip, last frame (reprojection)
uniform vec2 resolution;       // this pass's size in pixels
uniform vec3 sunDir;           // towards the sun
uniform vec3 sunColor;         // linear, intensity baked in
uniform vec3 ambientTop, ambientBottom; // linear sky light at a cloud's top and bottom
uniform int steps;             // primary samples across the layer
uniform int lightSteps;        // samples towards the sun
uniform int frameIndex;        // jitter pattern
uniform int historyValid;      // 0: first frame or resized
uniform float rainShafts;      // how visible the rain under the clouds is (World Settings > Weather > Rain Shafts; 0 off)
out vec4 finalColor;

// Bilinear over the half-resolution cloud texels, by hand: texels marked "behind geometry" (alpha < 0) don't
// blend in; all of them marked: alpha -1.
vec4 cloudSample(sampler2D t, vec2 uv) {
    vec2 size = vec2(textureSize(t, 0)), p = uv * size - 0.5, f = fract(p);
    ivec2 base = ivec2(floor(p));
    vec4 sum = vec4(0.0);
    float wsum = 0.0;
    for (int k = 0; k < 4; ++k) {
        ivec2 o = ivec2(k & 1, k >> 1);
        vec4 c = texelFetch(t, clamp(base + o, ivec2(0), ivec2(size) - 1), 0);
        float w = (o.x == 1 ? f.x : 1.0 - f.x) * (o.y == 1 ? f.y : 1.0 - f.y);
        if (c.a >= 0.0) sum += c * w, wsum += w;
    }
    return wsum > 1e-4 ? sum / wsum : vec4(0.0, 0.0, 0.0, -1.0);
}

float hg(float c, float g) {
    float g2 = g * g;
    return (1.0 - g2) / (4.0 * PI * pow(1.0 + g2 - 2.0 * g * c, 1.5));
}

// Optical depth towards the sun: a few samples, further apart as they go (the far ones only darken a little).
float sunDepth(vec3 p, float reach) {
    float od = 0.0, t = 0.0, len = reach / float(lightSteps * lightSteps), h;
    for (int i = 0; i < lightSteps; ++i) {
        float dt = len * float(2 * i + 1); // t grows quadratically
        t += dt;
        od += cloudDensity(p + sunDir * (t - dt * 0.5), i < 2, h) * dt;
    }
    return od * shape.y * kExtinction;
}

// Interleaved gradient noise (Jimenez): a different, well-spread offset per pixel and frame.
float jitter() {
    vec2 px = gl_FragCoord.xy + float(frameIndex % 16) * vec2(47.0, 17.0);
    return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
}

struct March {
    vec3 light;
    float T, depthSum, depthWeight;
};

// Rain under the clouds, as a thin grey medium with falling streaks in it: curtains under distant storms.
void marchRainSpan(inout March m, vec3 ro, vec3 rd, float t0, float t1, int n) {
    if (t1 <= t0) return;
    float dt = (t1 - t0) / float(n), t = t0 + dt * jitter();
    for (int i = 0; i < n; ++i, t += dt) {
        vec3 p = ro + rd * t;
        float r = rainAt(p), h;
        if (r <= 0.0) continue;
        if (bankCount > 0 && bankDensity(p, false, h) > 0.0) break; // into the cloud it falls from: hidden from here on
        // Curtains: tall streaks (stretched noise, drifting down) and slower patches of heavier rain.
        float streaks = textureLod(detailNoise, vec3(p.x * 0.0015, p.y * 0.00012 + wind.w * 0.02, p.z * 0.0015), 0.0).r;
        float patches = textureLod(shapeNoise, vec3(p.xz * 0.00008, 0.53), 0.0).g;
        streaks = smoothstep(0.2, 0.9, streaks) * (0.4 + 1.2 * patches);
        float sigma = r * rainShafts * 0.0003 * streaks;
        vec3 lum = (ambientBottom * 0.45 + sunColor * 0.01) * sigma; // in the storm's shade: greyer than the sky behind
        float tr = exp(-sigma * dt);
        m.light += m.T * (lum - lum * tr) / max(sigma, 1e-9);
        m.T *= tr;
    }
}

// Only where rain can be: through the CloudBanks' box (below them), and under the lowest layer with the world's rain.
void marchRain(inout March m, vec3 ro, vec3 rd, float limit) {
    float far = min(limit, 30000.0);
    if (bankCount > 0) {
        vec2 b = box(ro, rd, vec3(banksMin.x, -1e4, banksMin.z), banksMax);
        marchRainSpan(m, ro, rd, max(b.x, 0.0), min(b.y, far), 16);
    }
    if (rainWorld > 0.0 && layerCount > 0) {
        float base = layerShape[0].x;
        for (int i = 1; i < layerCount; ++i) base = min(base, layerShape[i].x);
        float up = rd.y > 1e-4 ? (base - altitude(ro)) / rd.y : far; // flat enough near the camera
        marchRainSpan(m, ro, rd, 0.0, min(far, max(up, 0.0)), 12);
    }
}

// One stretch of the ray, [t0, t1], in n steps.
void marchSpan(inout March m, vec3 ro, vec3 rd, float t0, float t1, int n, vec3 phases, float reach) {
    float dt = (t1 - t0) / float(n), t = t0 + dt * jitter(), h;
    for (int i = 0; i < n * 2 && t < t1 && m.T > 0.0; ++i) {
        vec3 p = ro + rd * t;
        if (cloudDensity(p, false, h) <= 0.0) { t += dt * 2.0; continue; } // empty air: bigger strides
        float d = cloudDensity(p, true, h);
        if (d > 0.0) {
            float sigma = d * shape.y * kExtinction;
            float od = sunDepth(p, reach);
            // Two lobes (a bright forward one, a little back-scatter) and three octaves of multiple scattering:
            // each softer, dimmer and seeing less of the extinction (Hillaire 2016 / Wrenninge).
            vec3 sun = sunColor * (phases.x * exp(-od) + 0.6 * phases.y * exp(-od * 0.3) + 0.45 * phases.z * exp(-od * 0.1));
            float powder = mix(1.0, 1.0 - exp(-sigma * 120.0), look.w); // dark edges facing the sun (Schneider)
            vec3 amb = mix(ambientBottom, ambientTop, sqrt(h)) * look.z * 1.3; // the whole sky dome lights them
            vec3 lum = (sun * powder + amb) * sigma; // scattering = extinction (no absorption in water droplets)
            float tr = exp(-sigma * dt);
            m.light += m.T * (lum - lum * tr) / max(sigma, 1e-6); // integrated over the step (energy conserving)
            m.depthSum += t * m.T * (1.0 - tr), m.depthWeight += m.T * (1.0 - tr);
            m.T *= tr;
            if (m.T < 0.01) m.T = 0.0;
        }
        t += dt;
    }
}

void main() {
    vec2 uv = gl_FragCoord.xy / resolution;
    vec4 far = invViewProj * vec4(uv * 2.0 - 1.0, 1.0, 1.0);
    vec3 rd = normalize(far.xyz / far.w - cameraPos), ro = cameraPos;

    // How far the scene lets us see: its depth, unless nothing was drawn there.
    float limit = sky.y;
    float z = texture(sceneDepth, uv).r;
    if (z < 0.9999) {
        vec4 wp = invViewProj * vec4(uv * 2.0 - 1.0, z * 2.0 - 1.0, 1.0);
        limit = min(limit, length(wp.xyz / wp.w - ro));
    }
    float mu = dot(rd, sunDir);
    vec3 phases = vec3(mix(hg(mu, 0.8), hg(mu, -0.3), 0.3), mix(hg(mu, 0.4), hg(mu, -0.15), 0.3), 1.0 / (4.0 * PI));
    March m = March(vec3(0.0), 1.0, 0.0, 0.0);

    // The stretches to march: each layer's and the banks' box, nearest first, none marched twice where they overlap.
    vec2 span[MAX_LAYERS + 1];
    int kind[MAX_LAYERS + 1]; // layer index, or MAX_LAYERS for the banks
    int count = 0;
    float firstLayer = 1e9;
    for (int i = 0; i <= MAX_LAYERS; ++i) {
        vec2 sp = i < MAX_LAYERS ? (i < layerCount ? layerSpan(ro, rd, i) : vec2(1.0, 0.0))
                                 : (bankCount > 0 ? box(ro, rd, banksMin, banksMax) : vec2(1.0, 0.0));
        sp = vec2(max(sp.x, 0.0), min(sp.y, limit));
        if (sp.y <= sp.x) continue;
        if (i < MAX_LAYERS) firstLayer = min(firstLayer, sp.x);
        int j = count++;
        for (; j > 0 && span[j - 1].x > sp.x; --j) span[j] = span[j - 1], kind[j] = kind[j - 1]; // insertion: by entry
        span[j] = sp, kind[j] = i;
    }
    if (rainShafts > 0.0) marchRain(m, ro, rd, limit); // nearer than the clouds it falls from
    float done = 0.0;
    for (int k = 0; k < count && m.T > 0.0; ++k) {
        vec2 sp = vec2(max(span[k].x, done), span[k].y);
        if (sp.y <= sp.x) continue;
        done = sp.y;
        float len = sp.y - sp.x;
        int n;
        float reach;
        if (kind[k] < MAX_LAYERS) {
            float thickness = layerShape[kind[k]].y - layerShape[kind[k]].x;
            n = int(mix(float(steps), float(steps) * 2.0, clamp(len / thickness / 8.0, 0.0, 1.0)) * clamp(thickness / 2500.0, 0.35, 1.0)); // thin layers: fewer
            reach = thickness * 0.6;
        } else {
            n = int(clamp(len / 25.0, 8.0, float(steps))); // banks: ~25 m apart
            reach = 400.0;
        }
        marchSpan(m, ro, rd, sp.x, sp.y, max(n, 6), phases, reach);
    }
    // Distant clouds sink into the haze.
    float dist = m.depthWeight > 0.0 ? m.depthSum / m.depthWeight : (count > 0 ? span[0].x : 0.0);
    float fade = exp(-max(dist - sky.y * 0.4, 0.0) / (sky.y * 0.25));
    vec4 result = vec4(m.light * fade, mix(1.0, m.T, fade));

    // Geometry in front of every cloud on this ray: marked (alpha -1, "no cloud here"), never blended with history,
    // so nothing trails behind objects moving across the sky, and later frames won't take it as cloud data.
    bool occluded = z < 0.9999 && m.depthWeight <= 0.0;
    if (occluded) result = vec4(0.0, 0.0, 0.0, -1.0);

    // Temporal: blend with last frame's result where these clouds were (their coverage-weighted depth; the
    // layer's entry when there are none), unless that's off screen or was behind geometry then (disocclusion).
    if (historyValid != 0 && !occluded) {
        float d = m.depthWeight > 0.0 ? dist : (firstLayer < 1e8 ? max(firstLayer, 1.0) : 1e5);
        vec4 prev = prevViewProj * vec4(ro + rd * d, 1.0);
        vec2 puv = prev.xy / prev.w * 0.5 + 0.5;
        if (prev.w > 0.0 && all(greaterThanEqual(puv, vec2(0.0))) && all(lessThanEqual(puv, vec2(1.0)))) {
            vec4 h = cloudSample(history, puv);
            if (h.a >= 0.0) {
                // Clamp the history's transmittance near this frame's (a loose box: the jitter is noisy) so a
                // change it missed fades in fast instead of smearing.
                h.a = clamp(h.a, result.a - 0.35, result.a + 0.35);
                result = mix(result, h, 0.88);
            }
        }
    }
    finalColor = result;
}
