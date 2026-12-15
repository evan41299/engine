#version 330
// Bloom: dual-filter (Kawase) blur on a half-resolution mip chain. Few taps per pass and every
// pass smaller than the last, so it costs little even at high resolutions.
in vec2 fragTexCoord;
out vec4 finalColor;

uniform sampler2D texture0;
uniform vec2 texel;       // 1 / source size
uniform int mode;         // 0 = threshold + downsample, 1 = downsample, 2 = upsample
uniform vec4 threshold;   // x threshold, y threshold - knee, z 2 * knee, w 0.25 / knee

vec3 tap(vec2 uv) { return texture(texture0, uv).rgb; }

vec3 prefilter(vec3 c) {
    c = min(c, vec3(64.0)); // tame single blown-out pixels (fireflies)
    float bright = max(c.r, max(c.g, c.b));
    float soft = clamp(bright - threshold.y, 0.0, threshold.z);
    soft = soft * soft * threshold.w;
    return c * max(soft, bright - threshold.x) / max(bright, 1e-4);
}

void main() {
    vec2 uv = fragTexCoord, h = texel * 0.5;
    vec3 c;
    if (mode == 2) {
        c = tap(uv + vec2(-h.x * 2.0, 0.0)) + tap(uv + vec2(h.x * 2.0, 0.0)) + tap(uv + vec2(0.0, -h.y * 2.0)) + tap(uv + vec2(0.0, h.y * 2.0));
        c += 2.0 * (tap(uv + vec2(-h.x, h.y)) + tap(uv + vec2(h.x, h.y)) + tap(uv + vec2(h.x, -h.y)) + tap(uv + vec2(-h.x, -h.y)));
        c /= 12.0;
    } else {
        c = tap(uv) * 4.0 + tap(uv - h) + tap(uv + h) + tap(uv + vec2(h.x, -h.y)) + tap(uv + vec2(-h.x, h.y));
        c /= 8.0;
        if (mode == 0) c = prefilter(c);
    }
    finalColor = vec4(c, 1.0);
}
