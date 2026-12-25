#version 450
// Screen-space reflections and light shafts (PostChain), on the HDR image before depth of field and
// bloom, from the depth + normal prepass (include/gbuffer.glsl: roughness and metal in b).
//   0  reflections: march each smooth pixel's reflected ray through the depth buffer (half or full res)
//   1  shafts mask (half res): the bright sky (nothing drawn, or past skyDistance) near the sun
//   2  shafts blur (half res, twice): gather toward the sun, each sample fading
//   3  composite (full res): the image, reflections mixed in, shafts added
#include "include/gbuffer.glsl"

in vec2 fragTexCoord;
out vec4 finalColor;

uniform sampler2D texture0;   // 0, 1, 3: the scene (HDR); 2: the mask / last blur
uniform sampler2D gbuffer;
uniform sampler2D reflectTex; // 3: rgb reflection, a weight
uniform sampler2D shaftTex;   // 3: the shafts
uniform vec2 texel;           // 1 / texture0's size
uniform int mode;
uniform mat4 viewProj;
uniform vec3 cameraPos, cameraForward, cameraRight, cameraUp; // right / up scaled by tan(half fov)
uniform vec4 ssr;             // intensity, max roughness, max distance, thickness
uniform int ssrSteps;
uniform vec4 shaft;           // intensity, length, threshold, decay
uniform vec4 sun;             // screen uv, visibility, this blur pass's step scale
uniform float skyDistance;
uniform int ssrOn, shaftsOn;
uniform sampler2D clouds;     // 1: the volumetric clouds (a = transmittance, < 0 behind geometry)
uniform int cloudsOn;

vec3 viewRay(vec2 uv) { return cameraForward + (uv.x * 2.0 - 1.0) * cameraRight + (uv.y * 2.0 - 1.0) * cameraUp; }
float depthAt(vec2 uv) { return gbufViewDepth(texture(gbuffer, uv)); }
// Interleaved gradient noise: a different start along each ray per pixel, so steps don't band.
float ign(vec2 p) { return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715)))); }

vec4 reflection(vec2 uv) {
    vec4 g = texture(gbuffer, uv);
    float d = gbufViewDepth(g), rough = gbufRoughness(g);
    if (d <= 0.0 || rough > ssr.y) return vec4(0.0);
    vec3 n = gbufNormal(g), p = cameraPos + viewRay(uv) * d;
    vec3 v = normalize(p - cameraPos), r = reflect(v, n);
    float facing = smoothstep(-0.5, 0.1, dot(r, cameraForward)); // rays back at the camera leave the screen
    if (facing <= 0.0) return vec4(0.0);
    vec3 start = p + n * (0.01 + d * 0.002);
    float jitter = ign(gl_FragCoord.xy), prev = 0.0, prevBehind = -1.0, hit = -1.0;
    vec2 hitUV = vec2(0.0);
    for (int i = 1; i <= 128; ++i) {
        if (i > ssrSteps) break;
        float f = (float(i) - jitter) / float(ssrSteps);
        float t = ssr.z * f * f; // denser near the surface
        vec4 c = viewProj * vec4(start + r * t, 1.0);
        if (c.w <= 0.0) break;
        vec2 q = c.xy / c.w * 0.5 + 0.5;
        if (any(lessThan(q, vec2(0.0))) || any(greaterThan(q, vec2(1.0)))) break;
        if (length((q - uv) / texel) < 2.5) continue; // still on its own pixels: no self-hits from depth rounding
        float scene = depthAt(q), behind = c.w - scene - 0.003 * c.w;
        // A hit: behind the depth buffer by less than a surface's thickness, or just crossed it (in
        // front at the last step: far steps can jump a thin surface's whole depth).
        float reach = ssr.w + (prevBehind < 0.0 ? (t - prev) * abs(dot(r, cameraForward)) : 0.0);
        if (scene > 0.0 && behind > 0.0 && behind < reach) {
            float lo = prev, hi = t; // refine between the last step in front and this one
            for (int k = 0; k < 5; ++k) {
                float m = 0.5 * (lo + hi);
                vec4 cm = viewProj * vec4(start + r * m, 1.0);
                vec2 qm = cm.xy / cm.w * 0.5 + 0.5;
                if (cm.w - depthAt(qm) > 0.0) hi = m, q = qm; else lo = m;
            }
            hit = hi, hitUV = q;
            break;
        }
        prev = t, prevBehind = scene > 0.0 ? behind : -1.0;
    }
    if (hit < 0.0) return vec4(0.0);
    vec2 edge = smoothstep(vec2(0.0), vec2(0.08), hitUV) * smoothstep(vec2(0.0), vec2(0.08), 1.0 - hitUV);
    float cosv = clamp(dot(-v, n), 0.0, 1.0);
    float f0 = mix(0.04, 0.75, gbufMetallic(g));
    float fresnel = f0 + (1.0 - f0) * pow(1.0 - cosv, 5.0);
    float gloss = 1.0 - rough / ssr.y;
    float w = fresnel * gloss * gloss * edge.x * edge.y * facing * (1.0 - hit / ssr.z) * ssr.x;
    return vec4(texture(texture0, hitUV).rgb, clamp(w, 0.0, 1.0));
}

void main() {
    vec2 uv = fragTexCoord;
    if (mode == 0) {
        finalColor = reflection(uv);
    } else if (mode == 1) {
        float d = depthAt(uv);
        vec3 c = (d <= 0.0 || d > skyDistance) ? max(min(texture(texture0, uv).rgb, vec3(32.0)) - shaft.z, 0.0) : vec3(0.0);
        vec2 to = (uv - sun.xy) * vec2(texel.y / texel.x, 1.0); // aspect-correct distance to the sun
        c *= pow(max(1.0 - length(to) / 0.9, 0.0), 2.0);
        if (cloudsOn != 0) c *= clamp(texture(clouds, uv).a, 0.0, 1.0); // shafts come through the gaps, not from sunlit cloud tops
        finalColor = vec4(c, 1.0);
    } else if (mode == 2) {
        const int N = 24;
        vec2 delta = (uv - sun.xy) * shaft.y * sun.w / float(N);
        vec3 sum = vec3(0.0);
        float w = 1.0, total = 0.0;
        vec2 q = uv;
        for (int i = 0; i < N; ++i) {
            sum += texture(texture0, q).rgb * w;
            total += w;
            w *= shaft.w;
            q -= delta;
        }
        finalColor = vec4(sum / total, 1.0);
    } else {
        vec3 c = texture(texture0, uv).rgb;
        if (ssrOn != 0) {
            vec4 r = texture(reflectTex, uv);
            c = mix(c, r.rgb, r.a);
        }
        if (shaftsOn != 0) c += texture(shaftTex, uv).rgb * shaft.x * sun.z;
        finalColor = vec4(c, 1.0);
    }
}
