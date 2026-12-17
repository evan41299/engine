// What SwaGI's GTAO shaders (swaggi_gtao.fs, swaggi_ao_blur.fs) read the G-buffer through, in place of
// their swaggi_gbuf_common.glsl: same names, our G-buffer (gbuffer.glsl: octahedral normal in rg like
// theirs, but view depth as a float in a instead of 16 bits packed in ba). Needs their aoMaxDepth.
vec3 octDecode(vec2 f) {
    f = f * 2.0 - 1.0;
    vec3 n = vec3(f.xy, 1.0 - abs(f.x) - abs(f.y));
    if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

float gbufDepth(vec4 g) { return (g.a > 1e-4 && g.a < aoMaxDepth) ? g.a : 0.0; }
