// Coverage masks drawn from a quad's uv (0..1), for sprites and particles: 1 inside, 0 outside.
// softness 0 = hard edge .. 1 = fades over the whole radius.

float circleMask(vec2 uv, float softness) {
    float r = length(uv * 2.0 - 1.0);
    return 1.0 - smoothstep(1.0 - max(softness, fwidth(r)), 1.0, r);
}
// Brightest in the middle, gone at the edge: the classic particle puff.
float softDotMask(vec2 uv) {
    vec2 d = uv * 2.0 - 1.0;
    float t = clamp(1.0 - dot(d, d), 0.0, 1.0);
    return t * t;
}
float ringMask(vec2 uv, float softness) {
    float r = length(uv * 2.0 - 1.0), w = 0.18 + 0.3 * softness;
    return 1.0 - smoothstep(w * (1.0 - softness), w + fwidth(r), abs(r - 0.75));
}
float squareMask(vec2 uv, float softness) {
    vec2 d = abs(uv * 2.0 - 1.0);
    float r = max(d.x, d.y);
    return 1.0 - smoothstep(1.0 - max(softness, fwidth(r)), 1.0, r);
}
// A four-pointed glint (sparkles, stars).
float starMask(vec2 uv, float softness) {
    vec2 d = abs(uv * 2.0 - 1.0);
    float arms = max(1.0 - d.x * 8.0 * (1.0 - 0.6 * softness) - d.y, 1.0 - d.y * 8.0 * (1.0 - 0.6 * softness) - d.x);
    return clamp(arms, 0.0, 1.0) * clamp(1.0 - length(d), 0.0, 1.0) * 2.0;
}

// The shape menu particle and sprite materials share: @enum(Picture, Soft Dot, Circle, Ring, Square, Star).
// 0 (Picture) is the material's own texture: this returns 1.
float shapeMask(int shape, vec2 uv, float softness) {
    if (shape == 1) return softDotMask(uv);
    if (shape == 2) return circleMask(uv, softness);
    if (shape == 3) return ringMask(uv, softness);
    if (shape == 4) return squareMask(uv, softness);
    if (shape == 5) return min(starMask(uv, softness), 1.0);
    return 1.0;
}
