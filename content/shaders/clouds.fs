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
out vec4 finalColor;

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
    float limit = layer.w;
    float z = texture(sceneDepth, uv).r;
    if (z < 0.9999) {
        vec4 wp = invViewProj * vec4(uv * 2.0 - 1.0, z * 2.0 - 1.0, 1.0);
        limit = min(limit, length(wp.xyz / wp.w - ro));
    }
    float mu = dot(rd, sunDir);
    vec3 phases = vec3(mix(hg(mu, 0.8), hg(mu, -0.3), 0.3), mix(hg(mu, 0.4), hg(mu, -0.15), 0.3), 1.0 / (4.0 * PI));
    March m = March(vec3(0.0), 1.0, 0.0, 0.0);

    // The banks' box and the layer: nearer stretch first, the other after it (each with its own step size).
    vec2 sl = layerSpan(ro, rd);
    sl = vec2(max(sl.x, 0.0), min(sl.y, limit));
    vec2 sb = bankCount > 0 ? box(ro, rd, banksMin, banksMax) : vec2(1.0, 0.0);
    sb = vec2(max(sb.x, 0.0), min(sb.y, limit));
    float thickness = layer.y - layer.x;
    bool layerFirst = sl.x < sb.x;
    for (int k = 0; k < 2; ++k) {
        bool isLayer = (k == 0) == layerFirst;
        vec2 s = isLayer ? sl : sb;
        if (s.y <= s.x) continue;
        float span = s.y - s.x;
        int n = isLayer ? int(mix(float(steps), float(steps) * 2.0, clamp(span / thickness / 8.0, 0.0, 1.0))) // grazing rays: more
                        : int(clamp(span / 25.0, 8.0, float(steps)));                                            // banks: ~25 m apart
        marchSpan(m, ro, rd, s.x, s.y, n, phases, isLayer ? thickness * 0.6 : 400.0);
    }
    // Distant clouds sink into the haze.
    float dist = m.depthWeight > 0.0 ? m.depthSum / m.depthWeight : max(sl.x, 0.0);
    float fade = exp(-max(dist - layer.w * 0.4, 0.0) / (layer.w * 0.25));
    vec4 result = vec4(m.light * fade, mix(1.0, m.T, fade));

    // Temporal: blend with last frame's result where these clouds were (their coverage-weighted depth; the
    // layer's entry when there are none), unless that's off screen.
    if (historyValid != 0) {
        float d = m.depthWeight > 0.0 ? dist : (sl.y > sl.x ? max(sl.x, 1.0) : 1e5);
        vec4 prev = prevViewProj * vec4(ro + rd * d, 1.0);
        vec2 puv = prev.xy / prev.w * 0.5 + 0.5;
        if (prev.w > 0.0 && all(greaterThanEqual(puv, vec2(0.0))) && all(lessThanEqual(puv, vec2(1.0))))
            result = mix(result, texture(history, puv), 0.88);
    }
    finalColor = result;
}
