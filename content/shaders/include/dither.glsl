// Screen-door transparency ("masked dither", like Unreal's DitherTemporalAA without the TAA): a pixel
// is either drawn solid or not at all, by comparing its alpha to an 8x8 ordered (Bayer) threshold. No
// blending, no sorting, depth written: many overlapping see-through things stay cheap and correct.
//
//     s.alpha = ditherAlpha(alpha);   // 1 or 0
//     s.alphaClip = 0.5;

float ditherThreshold(vec2 fragCoord) {
    const float bayer[64] = float[64](
         0.0, 32.0,  8.0, 40.0,  2.0, 34.0, 10.0, 42.0,
        48.0, 16.0, 56.0, 24.0, 50.0, 18.0, 58.0, 26.0,
        12.0, 44.0,  4.0, 36.0, 14.0, 46.0,  6.0, 38.0,
        60.0, 28.0, 52.0, 20.0, 62.0, 30.0, 54.0, 22.0,
         3.0, 35.0, 11.0, 43.0,  1.0, 33.0,  9.0, 41.0,
        51.0, 19.0, 59.0, 27.0, 49.0, 17.0, 57.0, 25.0,
        15.0, 47.0,  7.0, 39.0, 13.0, 45.0,  5.0, 37.0,
        63.0, 31.0, 55.0, 23.0, 61.0, 29.0, 53.0, 21.0);
    ivec2 p = ivec2(mod(fragCoord, 8.0));
    return (bayer[p.y * 8 + p.x] + 0.5) / 64.0;
}

// 1 where this pixel is drawn for `alpha`, 0 where it's left out. `offset` shifts the pattern (give
// overlapping layers different ones so they don't hide behind each other's holes).
float ditherAlpha(float alpha, float offset) {
    return alpha > fract(ditherThreshold(gl_FragCoord.xy) + offset) ? 1.0 : 0.0;
}
float ditherAlpha(float alpha) { return ditherAlpha(alpha, 0.0); }
