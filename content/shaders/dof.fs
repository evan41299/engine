#version 330
// Depth of field (PostChain): the camera's thin-lens blur (scene/CameraLens.hpp), from the prepass
// G-buffer's view depth. Three cheap passes, the blur itself at half resolution:
//   0  prefilter: full res -> half res, colour + signed circle of confusion (in alpha)
//   1  gather: a golden-angle spiral of taps, each counting where its own blur reaches this pixel
//      (scatter-as-gather), so in-focus things stay sharp and near ones bleed over what's behind
//   2  composite: full res sharp image blended with the half res blur by how blurry each pixel is
#include "include/gbuffer.glsl"

in vec2 fragTexCoord;
out vec4 finalColor;

uniform sampler2D texture0;  // 0, 2: the scene (HDR); 1: the prefiltered half res image
uniform sampler2D gbuffer;   // view depth in alpha (0: nothing drawn: the sky, focused at infinity)
uniform sampler2D blurTex;   // 2: the gathered blur
uniform vec2 texel;          // 1 / texture0's size
uniform int mode;
uniform vec4 dof;            // focus distance (m; <= 0: autofocus), coc scale, max blur (half res px), spiral step
uniform float height;        // full render height in pixels

const float GOLDEN_ANGLE = 2.39996323;

float focusDistance() {
    if (dof.x > 0.0) return dof.x;
    float d = gbufViewDepth(texture(gbuffer, vec2(0.5))); // autofocus: what's in the middle
    return d > 0.0 ? d : 1e5;
}

// Signed blur radius in half res pixels: < 0 in front of the focus, > 0 behind.
float coc(vec2 uv, float s) {
    float d = gbufViewDepth(texture(gbuffer, uv));
    d = d > 0.0 ? d : 1e5;
    return clamp(dof.y * (d - s) / d * height * 0.5, -dof.z, dof.z);
}

// The blur radius travels in alpha as 0..1 so an 8-bit target holds it too.
float pack(float c) { return 0.5 + 0.5 * c / dof.z; }
float unpack(float a) { return (a * 2.0 - 1.0) * dof.z; }

void main() {
    vec2 uv = fragTexCoord;
    float s = focusDistance();
    if (mode == 0) {
        // 4 full res taps; weighted against bright outliers (they'd turn into blotches); the nearest
        // blur wins so near edges spread.
        vec2 h = texel * 0.5;
        vec2 o[4] = vec2[](vec2(-h.x, -h.y), vec2(h.x, -h.y), vec2(-h.x, h.y), vec2(h.x, h.y));
        vec3 sum = vec3(0.0);
        float w = 0.0, near = 0.0, far = 0.0;
        for (int k = 0; k < 4; ++k) {
            vec3 c = min(texture(texture0, uv + o[k]).rgb, vec3(64.0));
            float wk = 1.0 / (1.0 + max(c.r, max(c.g, c.b)));
            sum += c * wk, w += wk;
            float r = coc(uv + o[k], s);
            near = min(near, r), far += max(r, 0.0) * 0.25;
        }
        finalColor = vec4(sum / w, pack(near < -0.5 ? near : far));
    } else if (mode == 1) {
        vec4 center = texture(texture0, uv);
        float cc = unpack(center.a), size = abs(cc);
        vec3 color = center.rgb;
        float total = 1.0, spread = size;
        float r = sqrt(dof.w);
        float ang = 0.0;
        for (int i = 0; i < 96; ++i) {
            if (r > dof.z) break;
            vec4 t = texture(texture0, uv + vec2(cos(ang), sin(ang)) * texel * r);
            float tc = unpack(t.a), ts = abs(tc);
            if (tc > cc) ts = min(ts, size * 2.0); // behind this pixel: it can't blur over something in front
            float m = smoothstep(r - 0.5, r + 0.5, ts);
            color += mix(color / total, t.rgb, m);
            total += 1.0;
            if (tc < 0.0) spread = max(spread, m * ts); // a near blur reaching here
            r += dof.w / r;
            ang += GOLDEN_ANGLE;
        }
        finalColor = vec4(color / total, spread / dof.z);
    } else {
        vec3 sharp = texture(texture0, uv).rgb;
        vec4 blur = texture(blurTex, uv);
        float amount = max(abs(coc(uv, s)), blur.a * dof.z); // half res pixels
        finalColor = vec4(mix(sharp, blur.rgb, smoothstep(0.35, 1.25, amount)), 1.0);
    }
}
