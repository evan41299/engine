// The depth+normal prepass's G-buffer (RGBA16F): rg = world normal, octahedral (the same encoding as
// SwaGI's G-buffer, so its GTAO shaders read ours unchanged), b = roughness (negative: metal; for
// screen-space reflections), a = view depth (0 = nothing).
vec2 gbufEncodeNormal(vec3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    vec2 e = n.xy;
    if (n.z < 0.0) e = (1.0 - abs(e.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return e * 0.5 + 0.5;
}

vec3 gbufNormal(vec4 g) {
    vec2 f = g.rg * 2.0 - 1.0;
    vec3 n = vec3(f, 1.0 - abs(f.x) - abs(f.y));
    if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

float gbufViewDepth(vec4 g) { return g.a; }
float gbufEncodeSurface(float roughness, float metallic) { float r = clamp(roughness, 0.01, 1.0); return metallic >= 0.5 ? -r : r; }
float gbufRoughness(vec4 g) { return abs(g.b); }
float gbufMetallic(vec4 g) { return g.b < 0.0 ? 1.0 : 0.0; }
