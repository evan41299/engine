// LOD cross-fade: while a mesh switches level, both levels draw for a moment, each keeping a
// complementary half of a per-pixel noise pattern (screen-door dither): no transparency, no sorting,
// every pixel covered exactly once. The depth prepass dithers the same pixels.
#ifdef INSTANCED
flat in float vLodFade;
#define LOD_FADE vLodFade
#else
uniform float lodFade; // 0: every pixel; t > 0: pixels whose noise is under t (fading in); -t: the rest
#define LOD_FADE lodFade
#endif

void lodDither() {
    float f = LOD_FADE;
    if (f == 0.0) return;
    // Interleaved gradient noise: well spread per pixel, the same in every pass.
    float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    if (f > 0.0 ? n >= f : n < -f) discard;
}
