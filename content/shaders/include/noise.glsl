// Procedural building blocks. All are deterministic, tile-free and cheap enough for WebGL2.

float hash13(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}

vec3 hash33(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.xxy + p.yxx) * p.zyx);
}

// Smooth value noise in [0, 1].
float valueNoise(vec3 p) {
    vec3 i = floor(p), f = fract(p);
    vec3 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(hash13(i), hash13(i + vec3(1, 0, 0)), u.x),
                   mix(hash13(i + vec3(0, 1, 0)), hash13(i + vec3(1, 1, 0)), u.x), u.y),
               mix(mix(hash13(i + vec3(0, 0, 1)), hash13(i + vec3(1, 0, 1)), u.x),
                   mix(hash13(i + vec3(0, 1, 1)), hash13(i + vec3(1, 1, 1)), u.x), u.y), u.z);
}

// Fractal noise in [0, 1]: octaves of value noise, each twice as fine and half as strong.
float fbm(vec3 p, int octaves) {
    float sum = 0.0, amp = 0.5, norm = 0.0;
    for (int o = 0; o < 8; ++o) {
        if (o >= octaves) break;
        sum += amp * valueNoise(p);
        norm += amp;
        p = p * 2.02 + vec3(17.0, 3.0, 11.0);
        amp *= 0.5;
    }
    return sum / max(norm, 1e-4);
}

// Cellular (Worley) noise: x = distance to nearest cell point, y = to second nearest.
vec2 cells(vec3 p) {
    vec3 i = floor(p), f = fract(p);
    vec2 d = vec2(8.0);
    for (int z = -1; z <= 1; ++z)
    for (int y = -1; y <= 1; ++y)
    for (int x = -1; x <= 1; ++x) {
        vec3 g = vec3(float(x), float(y), float(z));
        vec3 r = g + hash33(i + g) - f;
        float dd = dot(r, r);
        if (dd < d.x) d = vec2(dd, d.x);
        else if (dd < d.y) d.y = dd;
    }
    return sqrt(d);
}

// Texture sampled from three axes and blended by the normal: no UVs or seams needed.
vec4 triplanar(sampler2D tex, vec3 p, vec3 n, float sharpness) {
    vec3 w = pow(abs(n), vec3(sharpness));
    w /= max(w.x + w.y + w.z, 1e-4);
    return texture(tex, p.zy) * w.x + texture(tex, p.xz) * w.y + texture(tex, p.xy) * w.z;
}
