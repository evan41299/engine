// Cascaded shadow maps for the directional light. The renderer fills these each frame;
// shadowCount == 0 means unshadowed (Illumination "None", light under the horizon, ...).
uniform sampler2D shadowMap;     // depth atlas: one square tile per cascade
uniform int shadowCount;
uniform mat4 shadowMatrix[5];    // world -> cascade clip space (depth bias baked in); [shadowCount] = far map
uniform vec4 shadowAtlas[5];     // tile offset.xy, size.zw within the atlas (0..1)
uniform vec4 shadowSplits;       // view depth where each cascade ends
uniform vec4 shadowTexels;       // world size of one texel, per cascade
uniform vec4 shadowParams;       // x cascade blend, y normal bias (texels), z filter radius (texels), w strength
uniform vec3 viewForward;        // camera forward, for view depth
uniform vec4 shadowFar;          // far map: x on, y fade-out start, z texel size, w fade-out end (view depth)

float shadowTexel(int c) { return c < shadowCount ? shadowTexels[c] : shadowFar.z; }

// Lit fraction (0..1) from one cascade: a box filter of (2r+1)^2 texels with bilinear-weighted
// edges, so even radius 0 gives smooth (not stair-stepped) edges.
float shadowCascade(int c, vec3 worldPos, vec3 normal) {
    vec3 p = worldPos + normal * (shadowParams.y * shadowTexel(c));
    vec3 uvz = (shadowMatrix[c] * vec4(p, 1.0)).xyz * 0.5 + 0.5; // orthographic: w == 1
    if (uvz.z >= 1.0 || any(lessThan(uvz.xy, vec2(0.0))) || any(greaterThan(uvz.xy, vec2(1.0)))) return 1.0;

    vec4 tile = shadowAtlas[c];
    vec2 size = vec2(textureSize(shadowMap, 0)), texel = 1.0 / size;
    vec2 lo = tile.xy + 0.5 * texel, hi = tile.xy + tile.zw - 0.5 * texel; // taps stay in this tile
    vec2 st = (tile.xy + uvz.xy * tile.zw) * size - 0.5;
    vec2 base = floor(st), f = st - base;
    int r = int(shadowParams.z);
    float lit = 0.0;
    for (int y = -r; y <= r + 1; ++y) {
        float wy = y == -r ? 1.0 - f.y : (y == r + 1 ? f.y : 1.0);
        for (int x = -r; x <= r + 1; ++x) {
            float wx = x == -r ? 1.0 - f.x : (x == r + 1 ? f.x : 1.0);
            vec2 uv = clamp((base + vec2(float(x), float(y)) + 0.5) * texel, lo, hi);
            lit += wx * wy * step(uvz.z, texture(shadowMap, uv).r);
        }
    }
    float w = float(2 * r + 1);
    return lit / (w * w);
}

// Far shadows (cached, Static meshes): past the cascades, fading out towards the edge of the map.
float farShadow(vec3 worldPos, vec3 normal, float depth) {
    if (shadowFar.x == 0.0 || depth >= shadowFar.w) return 1.0;
    return mix(shadowCascade(shadowCount, worldPos, normal), 1.0, smoothstep(shadowFar.y, shadowFar.w, depth));
}

// Which map shadowFactor reads here: 0.. the cascades, shadowCount the far map, -1 none (Shadow Cascades view).
int shadowCascadeIndex(vec3 worldPos) {
    if (shadowCount == 0) return -1;
    float depth = dot(worldPos - viewPos, viewForward);
    int c = 0;
    while (c < shadowCount && depth >= shadowSplits[c]) ++c;
    if (c < shadowCount) return c;
    return shadowFar.x != 0.0 && depth < shadowFar.w ? shadowCount : -1;
}

// How much of the directional light reaches this point: 1 = fully lit.
float shadowFactor(vec3 worldPos, vec3 normal) {
    if (shadowCount == 0) return 1.0;
    float depth = dot(worldPos - viewPos, viewForward);
    int c = 0;
    while (c < shadowCount && depth >= shadowSplits[c]) ++c;
    if (c == shadowCount) return mix(1.0, farShadow(worldPos, normal, depth), shadowParams.w);

    float lit = shadowCascade(c, worldPos, normal);
    // Cross-fade into the next cascade over the end of this one (the last into the far map, or lit).
    float start = c == 0 ? 0.0 : shadowSplits[c - 1];
    float t = (depth - start) / (shadowSplits[c] - start);
    float blend = shadowParams.x, edge = 1.0 - blend;
    if (blend > 0.0 && t > edge) {
        float next = c + 1 < shadowCount ? shadowCascade(c + 1, worldPos, normal) : farShadow(worldPos, normal, depth);
        lit = mix(lit, next, (t - edge) / blend);
    }
    return mix(1.0, lit, shadowParams.w);
}
